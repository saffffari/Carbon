#include "blender_export.hpp"

#include "materials.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace photon {
namespace {

constexpr std::string_view kMeshMagic{"CBMESH1\0", 8};
constexpr double kInstanceTolerance = 1e-5; // source units (currently mm)
static_assert(sizeof(glm::vec3) == 12 && sizeof(glm::uvec3) == 12,
              "CBMESH1 stores packed three-scalar GLM vectors");

struct GeometryPayload {
    std::string id;
    std::string file;
    std::string canonical_key;
    std::vector<glm::vec3> vertices;
    std::vector<glm::uvec3> triangles;
    std::vector<uint8_t> materials;
    std::vector<uint32_t> tri_faces;
    std::vector<uint8_t> face_planar;
    bool closed_manifold = false;
    double min_edge = 0.0;
    bool bevel_enabled = false;
    double bevel_width = 0.0;
};

struct InstancePayload {
    uint32_t solid = 0;
    size_t geometry = 0;
    glm::dvec3 translation{0.0};
    BlenderEntityMetadata meta;
    bool visible = true;
};

void set_error(std::string* err, const std::string& value) {
    if (err) *err = value;
}

std::string json_escape(std::string_view value) {
    std::ostringstream out;
    for (const unsigned char c : value) {
        switch (c) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\b': out << "\\b"; break;
            case '\f': out << "\\f"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (c < 0x20)
                    out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                        << (int)c << std::dec << std::setfill(' ');
                else
                    out << (char)c;
        }
    }
    return out.str();
}

template <typename T>
void append_bytes(std::string* dst, const T& value) {
    dst->append(reinterpret_cast<const char*>(&value), sizeof(T));
}

uint64_t fnv1a(std::string_view bytes) {
    uint64_t hash = 1469598103934665603ull;
    for (const unsigned char c : bytes) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    return hash;
}

std::string hex64(uint64_t value) {
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << value;
    return out.str();
}

bool validate_source(const EditMesh& em, std::string* err) {
    if (em.empty()) {
        set_error(err, "nothing to export");
        return false;
    }
    if (em.tri_material.size() != em.tris.size() ||
        em.tri_solid.size() != em.tris.size() ||
        em.tri_face.size() != em.tris.size()) {
        set_error(err, "mesh bookkeeping arrays are incomplete");
        return false;
    }
    for (size_t i = 0; i < em.pos.size(); ++i) {
        const glm::vec3& p = em.pos[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            set_error(err, "mesh contains a non-finite vertex");
            return false;
        }
    }
    for (size_t t = 0; t < em.tris.size(); ++t) {
        const glm::uvec3 tri = em.tris[t];
        if (tri.x >= em.pos.size() || tri.y >= em.pos.size() || tri.z >= em.pos.size()) {
            set_error(err, "mesh contains an out-of-range triangle index");
            return false;
        }
        if (em.tri_material[t] >= kMaterialCount + em.imported_materials.size()) {
            set_error(err, "mesh contains an unknown material preset");
            return false;
        }
        if (em.tri_face[t] >= em.faces.size()) {
            set_error(err, "mesh contains an out-of-range logical face id");
            return false;
        }
    }
    return true;
}

GeometryPayload build_geometry(const EditMesh& em, uint32_t solid,
                               glm::dvec3* translation, std::string* err) {
    GeometryPayload out;
    std::vector<uint32_t> source_tris;
    std::vector<uint32_t> source_vertices;
    std::vector<uint8_t> used(em.pos.size(), 0);
    for (uint32_t t = 0; t < (uint32_t)em.tris.size(); ++t) {
        if (em.tri_solid[t] != solid) continue;
        source_tris.push_back(t);
        const glm::uvec3 tri = em.tris[t];
        for (const uint32_t v : {tri.x, tri.y, tri.z}) {
            if (!used[v]) {
                used[v] = 1;
                source_vertices.push_back(v);
            }
        }
    }
    std::sort(source_vertices.begin(), source_vertices.end());
    if (source_tris.empty() || source_vertices.empty()) {
        set_error(err, "solid has no triangles");
        return {};
    }

    glm::dvec3 bmin(std::numeric_limits<double>::max());
    glm::dvec3 bmax(-std::numeric_limits<double>::max());
    for (const uint32_t v : source_vertices) {
        const glm::dvec3 p(em.pos[v]);
        bmin = glm::min(bmin, p);
        bmax = glm::max(bmax, p);
    }
    *translation = 0.5 * (bmin + bmax);

    std::vector<uint32_t> local_of(em.pos.size(), EditMesh::kNone);
    out.vertices.reserve(source_vertices.size());
    for (const uint32_t v : source_vertices) {
        local_of[v] = (uint32_t)out.vertices.size();
        out.vertices.push_back(glm::vec3(glm::dvec3(em.pos[v]) - *translation));
    }

    std::unordered_map<uint32_t, uint32_t> local_face;
    out.triangles.reserve(source_tris.size());
    out.materials.reserve(source_tris.size());
    out.tri_faces.reserve(source_tris.size());
    for (const uint32_t t : source_tris) {
        const glm::uvec3 tri = em.tris[t];
        out.triangles.push_back({local_of[tri.x], local_of[tri.y], local_of[tri.z]});
        out.materials.push_back(em.tri_material[t]);
        auto [it, inserted] = local_face.emplace(em.tri_face[t], (uint32_t)local_face.size());
        if (inserted) out.face_planar.push_back(em.faces[em.tri_face[t]].planar ? 1 : 0);
        out.tri_faces.push_back(it->second);
    }

    // A translation-invariant, tolerance-quantized key lets exact copies share
    // one Blender Mesh datablock without pretending arbitrary rotated or
    // independently tessellated bodies are instances.
    std::string key;
    const uint32_t nv = (uint32_t)out.vertices.size();
    const uint32_t nt = (uint32_t)out.triangles.size();
    const uint32_t nf = (uint32_t)out.face_planar.size();
    key.reserve((size_t)nv * 24 + (size_t)nt * 20 + nf);
    append_bytes(&key, nv);
    append_bytes(&key, nt);
    append_bytes(&key, nf);
    for (const glm::vec3& p : out.vertices) {
        const int64_t x = std::llround((double)p.x / kInstanceTolerance);
        const int64_t y = std::llround((double)p.y / kInstanceTolerance);
        const int64_t z = std::llround((double)p.z / kInstanceTolerance);
        append_bytes(&key, x);
        append_bytes(&key, y);
        append_bytes(&key, z);
    }
    for (size_t t = 0; t < out.triangles.size(); ++t) {
        append_bytes(&key, out.triangles[t].x);
        append_bytes(&key, out.triangles[t].y);
        append_bytes(&key, out.triangles[t].z);
        append_bytes(&key, out.materials[t]);
        append_bytes(&key, out.tri_faces[t]);
    }
    key.append(reinterpret_cast<const char*>(out.face_planar.data()), out.face_planar.size());
    out.canonical_key = std::move(key);

    struct EdgeUse { uint32_t count = 0; int orientation = 0; };
    std::map<std::pair<uint32_t, uint32_t>, EdgeUse> edges;
    for (const glm::uvec3 tri : out.triangles) {
        const uint32_t vs[3] = {tri.x, tri.y, tri.z};
        for (int e = 0; e < 3; ++e) {
            const uint32_t a = vs[e], b = vs[(e + 1) % 3];
            const auto key_edge = std::minmax(a, b);
            EdgeUse& use = edges[key_edge];
            ++use.count;
            use.orientation += a < b ? 1 : -1;
        }
    }
    out.closed_manifold = !edges.empty();
    out.min_edge = std::numeric_limits<double>::max();
    for (const auto& [edge, use] : edges) {
        out.closed_manifold &= use.count == 2 && use.orientation == 0;
        out.min_edge = std::min(out.min_edge,
                                (double)glm::length(out.vertices[edge.first] -
                                                    out.vertices[edge.second]));
    }
    if (!std::isfinite(out.min_edge)) out.min_edge = 0.0;
    // Conservative render-only finishing: never bevel an open body, and never
    // use more than 5% of its shortest tessellated edge (capped at 0.25 mm).
    out.bevel_width = std::min(0.25, out.min_edge * 0.05);
    out.bevel_enabled = out.closed_manifold && out.bevel_width >= 0.01;
    return out;
}

bool write_mesh_file(const std::filesystem::path& path, const GeometryPayload& mesh,
                     std::string* err) {
    if constexpr (std::endian::native != std::endian::little) {
        set_error(err, "Blender mesh writer currently requires a little-endian host");
        return false;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        set_error(err, "cannot open mesh payload for writing: " + path.string());
        return false;
    }
    const uint32_t nv = (uint32_t)mesh.vertices.size();
    const uint32_t nt = (uint32_t)mesh.triangles.size();
    const uint32_t nf = (uint32_t)mesh.face_planar.size();
    out.write(kMeshMagic.data(), (std::streamsize)kMeshMagic.size());
    out.write(reinterpret_cast<const char*>(&nv), sizeof(nv));
    out.write(reinterpret_cast<const char*>(&nt), sizeof(nt));
    out.write(reinterpret_cast<const char*>(&nf), sizeof(nf));
    out.write(reinterpret_cast<const char*>(mesh.vertices.data()),
              (std::streamsize)mesh.vertices.size() * sizeof(glm::vec3));
    out.write(reinterpret_cast<const char*>(mesh.triangles.data()),
              (std::streamsize)mesh.triangles.size() * sizeof(glm::uvec3));
    out.write(reinterpret_cast<const char*>(mesh.materials.data()),
              (std::streamsize)mesh.materials.size());
    out.write(reinterpret_cast<const char*>(mesh.tri_faces.data()),
              (std::streamsize)mesh.tri_faces.size() * sizeof(uint32_t));
    out.write(reinterpret_cast<const char*>(mesh.face_planar.data()),
              (std::streamsize)mesh.face_planar.size());
    out.flush();
    if (!out) {
        set_error(err, "mesh payload write failed: " + path.string());
        return false;
    }
    return true;
}

const char* importer_script() {
    return R"PY(# Carbon -> Blender package importer
# Generated by Carbon. Run with Blender's Scripting workspace or:
#   blender --python import_carbon.py
#
# The importer preserves Carbon's evaluated triangles. It does not claim to
# create a subdivision control cage or automatically retopologize CAD meshes.

import json
import math
import struct
from pathlib import Path

import bpy
from mathutils import Vector

ROOT = Path(__file__).resolve().parent
MANIFEST = json.loads((ROOT / "scene.json").read_text(encoding="utf-8"))
if MANIFEST.get("schema") != "2photon.carbon-blender/v1":
    raise RuntimeError("Unsupported Carbon Blender package schema")

METERS_PER_UNIT = float(MANIFEST["units"]["meters_per_unit"])


def read_cmesh(relative_path):
    raw = (ROOT / relative_path).read_bytes()
    if len(raw) < 20 or raw[:8] != b"CBMESH1\0":
        raise RuntimeError(f"Bad Carbon mesh payload: {relative_path}")
    nv, nt, nf = struct.unpack_from("<III", raw, 8)
    expected = 20 + nv * 12 + nt * 12 + nt + nt * 4 + nf
    if len(raw) != expected:
        raise RuntimeError(f"Truncated Carbon mesh payload: {relative_path}")
    at = 20
    xyz = struct.unpack_from(f"<{nv * 3}f", raw, at)
    at += nv * 12
    idx = struct.unpack_from(f"<{nt * 3}I", raw, at)
    at += nt * 12
    materials = raw[at:at + nt]
    at += nt
    tri_faces = struct.unpack_from(f"<{nt}I", raw, at)
    at += nt * 4
    face_planar = raw[at:at + nf]
    verts = [tuple(x * METERS_PER_UNIT for x in xyz[i:i + 3])
             for i in range(0, len(xyz), 3)]
    tris = [idx[i:i + 3] for i in range(0, len(idx), 3)]
    return verts, tris, materials, tri_faces, face_planar


def socket(node, name):
    return node.inputs.get(name)


def carbon_material(spec):
    name = "CARBON | " + spec["name"]
    # Always allocate a new datablock. Re-importing a package must not reset a
    # material the artist already changed on an earlier imported collection.
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    mat.diffuse_color = (*spec["base_color_srgb"], 1.0)
    mat["carbon_preset_id"] = spec["id"]
    mat["carbon_imperfection_provenance"] = MANIFEST["imperfections"]["provenance"]
    nodes = mat.node_tree.nodes
    links = mat.node_tree.links
    nodes.clear()
    output = nodes.new("ShaderNodeOutputMaterial")
    bsdf = nodes.new("ShaderNodeBsdfPrincipled")
    output.location = (620, 0)
    bsdf.location = (330, 0)
    socket(bsdf, "Base Color").default_value = (*spec["base_color_srgb"], 1.0)
    socket(bsdf, "Metallic").default_value = spec["metallic"]
    socket(bsdf, "Roughness").default_value = spec["roughness"]
    links.new(bsdf.outputs["BSDF"], output.inputs["Surface"])

    # Procedural micro-variation: portable, deterministic, and deliberately
    # does not redistribute Carbon's separately licensed imperfection maps.
    weight = float(spec["imperfection"])
    if weight > 0.0:
        tex = nodes.new("ShaderNodeTexNoise")
        tex.location = (-520, -30)
        tex.inputs["Scale"].default_value = 180.0
        tex.inputs["Detail"].default_value = 3.0
        tex.inputs["Roughness"].default_value = 0.62
        bump = nodes.new("ShaderNodeBump")
        bump.location = (80, -90)
        bump.inputs["Strength"].default_value = 0.045 * weight
        bump.inputs["Distance"].default_value = 0.00004
        links.new(tex.outputs["Fac"], bump.inputs["Height"])
        links.new(bump.outputs["Normal"], socket(bsdf, "Normal"))

        rough = nodes.new("ShaderNodeValToRGB")
        rough.location = (-180, -260)
        lo = max(0.02, spec["roughness"] - 0.045 * weight)
        hi = min(1.0, spec["roughness"] + 0.045 * weight)
        rough.color_ramp.elements[0].color = (lo, lo, lo, 1.0)
        rough.color_ramp.elements[1].color = (hi, hi, hi, 1.0)
        links.new(tex.outputs["Fac"], rough.inputs["Fac"])
        links.new(rough.outputs["Color"], socket(bsdf, "Roughness"))
    return mat


def mark_logical_face_shading(mesh, tri_faces, face_planar):
    for i, poly in enumerate(mesh.polygons):
        face = tri_faces[i]
        poly.use_smooth = face < len(face_planar) and not bool(face_planar[face])
    edge_faces = {}
    for i, poly in enumerate(mesh.polygons):
        vs = poly.vertices
        for edge in ((vs[0], vs[1]), (vs[1], vs[2]), (vs[2], vs[0])):
            key = tuple(sorted(edge))
            edge_faces.setdefault(key, set()).add(tri_faces[i])
    for edge in mesh.edges:
        logical = edge_faces.get(tuple(sorted(edge.vertices)), set())
        edge.use_edge_sharp = len(logical) != 1


def ensure_child(parent, name, cache):
    key = (parent.name, name)
    if key in cache:
        return cache[key]
    child = bpy.data.collections.new(name)
    parent.children.link(child)
    cache[key] = child
    return child


def point_at(obj, target):
    obj.rotation_euler = (Vector(target) - obj.location).to_track_quat("-Z", "Y").to_euler()


materials = [carbon_material(spec) for spec in MANIFEST["materials"]]
geometry_specs = {g["id"]: g for g in MANIFEST["geometries"]}
geometry_cache = {}

package_name = MANIFEST.get("name", "CARBON")
scene = bpy.data.scenes.new("CARBON | " + package_name)
for window in bpy.context.window_manager.windows:
    window.scene = scene
root_collection = bpy.data.collections.new("CARBON | " + package_name)
scene.collection.children.link(root_collection)
collection_cache = {}
imported_objects = []

for instance in MANIFEST["instances"]:
    gid = instance["geometry"]
    if gid not in geometry_cache:
        spec = geometry_specs[gid]
        verts, tris, mids, tri_faces, face_planar = read_cmesh(spec["file"])
        mesh = bpy.data.meshes.new("CARBON_MESH | " + gid)
        mesh.from_pydata(verts, [], tris)
        mesh.update(calc_edges=True)
        for mat in materials:
            mesh.materials.append(mat)
        for i, poly in enumerate(mesh.polygons):
            poly.material_index = min(int(mids[i]), len(materials) - 1)
        mark_logical_face_shading(mesh, tri_faces, face_planar)
        mesh["carbon_topology_policy"] = MANIFEST["topology_policy"]["base_mesh"]
        geometry_cache[gid] = mesh

    meta = instance["metadata"]
    supplier = meta.get("supplier") or "CARBON"
    supplier_label = "ITEM24" if "item" in supplier.lower() else supplier.upper()
    supplier_collection = ensure_child(root_collection, supplier_label, collection_cache)
    kind_collection = ensure_child(supplier_collection,
                                   (meta.get("kind") or "BODY").upper(),
                                   collection_cache)
    obj = bpy.data.objects.new(instance["name"], geometry_cache[gid])
    kind_collection.objects.link(obj)
    imported_objects.append(obj)
    obj.location = [x * METERS_PER_UNIT for x in instance["translation"]]
    obj.hide_viewport = not instance["visible"]
    obj.hide_render = not instance["visible"]
    obj["carbon_solid_id"] = instance["solid_id"]
    obj["carbon_geometry_id"] = gid
    obj["carbon_entity_id"] = meta.get("entity_id", 0)
    obj["carbon_kind"] = meta.get("kind", "body")
    obj["carbon_supplier"] = meta.get("supplier", "")
    obj["carbon_catalog_key"] = meta.get("catalog_key", "")
    obj["carbon_article_no"] = meta.get("article_no", "")
    obj["carbon_article_verified"] = meta.get("article_verified", False)
    obj["carbon_source_path"] = meta.get("source_path", "")
    obj["carbon_subdivision_policy"] = "disabled: evaluated triangles are not a SubD cage"

    finish = geometry_specs[gid]["render_finish"]
    if finish["bevel_enabled"]:
        bevel = obj.modifiers.new("CARBON_RENDER_BEVEL", "BEVEL")
        bevel.width = finish["bevel_width_source_units"] * METERS_PER_UNIT
        bevel.segments = finish["bevel_segments"]
        bevel.limit_method = "ANGLE"
        bevel.angle_limit = math.radians(finish["bevel_angle_degrees"])
        try:
            bevel.harden_normals = True
        except Exception:
            pass
        try:
            weighted = obj.modifiers.new("CARBON_WEIGHTED_NORMALS", "WEIGHTED_NORMAL")
            weighted.keep_sharp = True
        except Exception:
            pass


# A neutral three-point studio is generated in a separate collection. It is a
# rendering starting point, not an attempt to convert future functional lights.
setup = ensure_child(root_collection, "RENDER SETUP", collection_cache)
bounds = MANIFEST["bounds_meters"]
bmin, bmax = Vector(bounds["min"]), Vector(bounds["max"])
# Fit the studio to visible imports. Hidden assembly parts stay available in
# the Outliner but do not push the initial camera away from the working model.
visible_objects = [obj for obj in imported_objects if not obj.hide_render]
visible_corners = [obj.matrix_world @ Vector(corner)
                   for obj in visible_objects for corner in obj.bound_box]
if visible_corners:
    bmin = Vector(tuple(min(p[i] for p in visible_corners) for i in range(3)))
    bmax = Vector(tuple(max(p[i] for p in visible_corners) for i in range(3)))
center = (bmin + bmax) * 0.5
extent = max((bmax - bmin).length, 0.01)

world = bpy.data.worlds.new("CARBON WORLD")
scene.world = world
world.use_nodes = True
background = world.node_tree.nodes.get("Background")
if background:
    background.inputs["Color"].default_value = (0.035, 0.035, 0.035, 1.0)
    background.inputs["Strength"].default_value = 0.3

# Area-light power scales with scene area because light distance and emitter
# size scale with model extent. A fixed 1000 W rig blows out millimeter parts.
studio_power = max(0.02, min(5000.0, 100.0 * extent * extent))
for name, direction, energy_factor, size, color in (
    ("CARBON KEY", Vector((1.4, -1.6, 1.5)), 1.0, 0.65, (1.0, 0.91, 0.82)),
    ("CARBON FILL", Vector((-1.6, -0.5, 0.8)), 0.55, 0.85, (0.78, 0.87, 1.0)),
    ("CARBON RIM", Vector((0.2, 1.5, 1.3)), 0.8, 0.5, (1.0, 1.0, 1.0)),
):
    data = bpy.data.lights.new(name, "AREA")
    data.energy = studio_power * energy_factor
    data.shape = "DISK"
    data.size = max(extent * size, 0.005)
    data.color = color
    obj = bpy.data.objects.new(name, data)
    setup.objects.link(obj)
    obj.location = center + direction.normalized() * extent * 2.5
    point_at(obj, center)

camera_data = bpy.data.cameras.new("CARBON CAMERA")
camera = bpy.data.objects.new("CARBON CAMERA", camera_data)
setup.objects.link(camera)
camera.location = center + Vector((1.35, -1.55, 1.05)).normalized() * extent * 3.0
camera_data.lens = 55.0
camera_data.clip_start = max(extent / 10000.0, 0.00001)
camera_data.clip_end = max(extent * 100.0, 100.0)
point_at(camera, center)
bpy.context.scene.camera = camera

try:
    scene.render.engine = "CYCLES"
    scene.cycles.samples = 128
    scene.cycles.use_denoising = True
except Exception as exc:
    print("Carbon: Cycles setup unavailable:", exc)
try:
    scene.view_settings.look = "AgX - Medium High Contrast"
except Exception:
    pass
scene.unit_settings.system = "METRIC"
scene.unit_settings.scale_length = 1.0
scene.unit_settings.length_unit = "MILLIMETERS"

print(f"Carbon: imported {len(MANIFEST['instances'])} objects / "
      f"{len(MANIFEST['geometries'])} shared meshes from {ROOT}")
print("Carbon: base topology is preserved triangles; SubD is intentionally disabled.")
)PY";
}

BlenderEntityMetadata metadata_for(
    uint32_t solid, const std::unordered_map<uint32_t, BlenderEntityMetadata>& metadata) {
    const auto it = metadata.find(solid);
    if (it != metadata.end()) return it->second;
    BlenderEntityMetadata value;
    value.solid_id = solid;
    value.name = "SOLID " + std::to_string(solid + 1);
    return value;
}

bool write_manifest(const std::filesystem::path& path, const EditMesh& em,
                    const BlenderExportOptions& options,
                    const std::vector<GeometryPayload>& geometries,
                    const std::vector<InstancePayload>& instances, std::string* err) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        set_error(err, "cannot open manifest for writing: " + path.string());
        return false;
    }
    out << std::setprecision(9);
    std::string name = std::filesystem::path(options.source_path).stem().string();
    if (name.empty()) name = "UNTITLED";
    const glm::dvec3 bmin = glm::dvec3(em.bmin) * options.meters_per_unit;
    const glm::dvec3 bmax = glm::dvec3(em.bmax) * options.meters_per_unit;

    out << "{\n"
        << "  \"schema\": \"2photon.carbon-blender/v1\",\n"
        << "  \"name\": \"" << json_escape(name) << "\",\n"
        << "  \"source_path\": \"" << json_escape(options.source_path) << "\",\n"
        << "  \"units\": {\"source\": \"millimeter\", \"blender\": \"meter\", "
           "\"meters_per_unit\": " << options.meters_per_unit << "},\n"
        << "  \"bounds_meters\": {\"min\": [" << bmin.x << ", " << bmin.y << ", "
        << bmin.z << "], \"max\": [" << bmax.x << ", " << bmax.y << ", " << bmax.z
        << "]},\n"
        << "  \"topology_policy\": {\n"
        << "    \"base_mesh\": \"evaluated Carbon triangles preserved verbatim\",\n"
        << "    \"quads\": \"not inferred; no honest generic CAD-to-SubD quad reconstruction exists\",\n"
        << "    \"subdivision\": \"disabled unless a future component supplies a validated control cage\",\n"
        << "    \"logical_faces\": \"used for smooth/flat shading and sharp boundaries\",\n"
        << "    \"translated_instance_tolerance_source_units\": " << kInstanceTolerance << "\n"
        << "  },\n"
        << "  \"imperfections\": {\n"
        << "    \"mode\": \"procedural_blender_nodes\",\n"
        << "    \"provenance\": \"generated procedural noise; no separately licensed Carbon texture maps embedded\"\n"
        << "  },\n"
        << "  \"materials\": [\n";
    // Presets, then the document's imported materials at their own ids, so a
    // triangle's material id is its index in this list.
    const size_t imported = std::min(em.imported_materials.size(), (size_t)kImportedMaterialMax);
    const size_t listed = kMaterialCount + imported;
    for (int i = 0; i < kMaterialCount; ++i) {
        const MaterialPreset& m = kMaterials[i];
        out << "    {\"id\": " << i << ", \"name\": \"" << json_escape(m.name)
            << "\", \"base_color_srgb\": [" << m.albedo.r << ", " << m.albedo.g
            << ", " << m.albedo.b << "], \"metallic\": " << m.metallic
            << ", \"roughness\": " << m.roughness << ", \"imperfection\": "
            << m.imperfection << "}" << ((size_t)i + 1 == listed ? "\n" : ",\n");
    }
    for (size_t k = 0; k < imported; ++k) {
        const ImportedMaterial& m = em.imported_materials[k];
        const size_t id = kMaterialCount + k;
        const glm::vec3 srgb = material_albedo_srgb(em.imported_materials, (int)id);
        out << "    {\"id\": " << id << ", \"name\": \"" << json_escape(m.name)
            << "\", \"base_color_srgb\": [" << srgb.r << ", " << srgb.g << ", " << srgb.b
            << "], \"metallic\": " << m.metallic << ", \"roughness\": " << m.roughness
            << ", \"imperfection\": " << kMaterials[0].imperfection
            << ", \"imported\": true, \"texture\": \"" << json_escape(m.texture)
            << "\", \"texture_flattened\": "
            << (m.texture_state == ImportedTexture::Flattened ? "true" : "false") << "}"
            << (id + 1 == listed ? "\n" : ",\n");
    }
    out << "  ],\n  \"geometries\": [\n";
    for (size_t i = 0; i < geometries.size(); ++i) {
        const GeometryPayload& g = geometries[i];
        out << "    {\"id\": \"" << g.id << "\", \"file\": \"" << g.file
            << "\", \"vertices\": " << g.vertices.size() << ", \"triangles\": "
            << g.triangles.size() << ", \"logical_faces\": " << g.face_planar.size()
            << ", \"closed_2_manifold\": " << (g.closed_manifold ? "true" : "false")
            << ", \"render_finish\": {\"mode\": \"derived_non_destructive\", "
               "\"bevel_enabled\": " << (g.bevel_enabled ? "true" : "false")
            << ", \"bevel_width_source_units\": " << g.bevel_width
            << ", \"bevel_segments\": 3, \"bevel_angle_degrees\": 30, "
               "\"weighted_normals\": " << (g.bevel_enabled ? "true" : "false")
            << ", \"subdivision\": false}}" << (i + 1 == geometries.size() ? "\n" : ",\n");
    }
    out << "  ],\n  \"instances\": [\n";
    for (size_t i = 0; i < instances.size(); ++i) {
        const InstancePayload& instance = instances[i];
        const BlenderEntityMetadata& m = instance.meta;
        const std::string object_name = m.name.empty()
                                            ? "SOLID " + std::to_string(instance.solid + 1)
                                            : m.name;
        out << "    {\"solid_id\": " << instance.solid << ", \"name\": \""
            << json_escape(object_name) << "\", \"geometry\": \""
            << geometries[instance.geometry].id << "\", \"translation\": ["
            << instance.translation.x << ", " << instance.translation.y << ", "
            << instance.translation.z << "], \"visible\": "
            << (instance.visible ? "true" : "false") << ", \"metadata\": {"
            << "\"entity_id\": " << m.entity_id << ", \"kind\": \""
            << json_escape(m.kind.empty() ? "body" : m.kind) << "\", \"supplier\": \""
            << json_escape(m.supplier) << "\", \"catalog_key\": \""
            << json_escape(m.catalog_key) << "\", \"article_no\": \""
            << json_escape(m.article_no) << "\", \"article_verified\": "
            << (m.article_verified ? "true" : "false") << ", \"source_path\": \""
            << json_escape(m.source_path) << "\"}}"
            << (i + 1 == instances.size() ? "\n" : ",\n");
    }
    out << "  ]\n}\n";
    out.flush();
    if (!out) {
        set_error(err, "manifest write failed: " + path.string());
        return false;
    }
    return true;
}

} // namespace

bool save_blender_package(const std::string& directory, const EditMesh& mesh,
                          const BlenderExportOptions& options,
                          BlenderExportStats* stats, std::string* err) {
    if (err) err->clear();
    if (stats) *stats = BlenderExportStats{};
    if (directory.empty()) {
        set_error(err, "Blender package path is empty");
        return false;
    }
    if (!std::isfinite(options.meters_per_unit) || options.meters_per_unit <= 0.0) {
        set_error(err, "meters_per_unit must be finite and positive");
        return false;
    }
    if (!validate_source(mesh, err)) return false;

    const std::filesystem::path package(directory);
    std::error_code ec;
    if (std::filesystem::exists(package, ec) || ec) {
        set_error(err, ec ? "cannot inspect Blender package path: " + ec.message()
                          : "Blender package path already exists: " + package.string());
        return false;
    }
    if (!std::filesystem::create_directories(package / "meshes", ec) || ec) {
        set_error(err, "cannot create Blender package: " + ec.message());
        return false;
    }
    auto fail = [&](const std::string& why) {
        std::error_code cleanup_error;
        std::filesystem::remove_all(package, cleanup_error); // only this newly-created package
        set_error(err, why);
        return false;
    };

    std::unordered_map<uint32_t, BlenderEntityMetadata> metadata;
    for (const BlenderEntityMetadata& item : options.entities) metadata[item.solid_id] = item;

    std::vector<uint32_t> solids = mesh.tri_solid;
    std::sort(solids.begin(), solids.end());
    solids.erase(std::unique(solids.begin(), solids.end()), solids.end());

    std::vector<GeometryPayload> geometries;
    std::vector<InstancePayload> instances;
    std::map<std::string, size_t> geometry_by_key;
    for (const uint32_t solid : solids) {
        glm::dvec3 translation(0.0);
        std::string build_error;
        GeometryPayload candidate = build_geometry(mesh, solid, &translation, &build_error);
        if (candidate.triangles.empty()) return fail(build_error);
        auto [it, inserted] = geometry_by_key.emplace(candidate.canonical_key, geometries.size());
        size_t geometry_index = it->second;
        if (inserted) {
            const uint64_t hash = fnv1a(candidate.canonical_key);
            candidate.id = "geom-" + std::to_string(geometries.size() + 1) + "-" + hex64(hash);
            candidate.file = "meshes/" + candidate.id + ".cmesh";
            geometry_index = geometries.size();
            geometries.push_back(std::move(candidate));
        }
        InstancePayload instance;
        instance.solid = solid;
        instance.geometry = geometry_index;
        instance.translation = translation;
        instance.meta = metadata_for(solid, metadata);
        instance.visible = solid >= options.hidden_solids.size() || !options.hidden_solids[solid];
        instances.push_back(std::move(instance));
    }

    for (const GeometryPayload& geometry : geometries) {
        std::string write_error;
        if (!write_mesh_file(package / geometry.file, geometry, &write_error))
            return fail(write_error);
    }
    std::string write_error;
    if (!write_manifest(package / "scene.json", mesh, options, geometries, instances,
                        &write_error))
        return fail(write_error);
    {
        std::ofstream script(package / "import_carbon.py", std::ios::trunc);
        if (!script) return fail("cannot write Blender importer script");
        script << importer_script();
        script.flush();
        if (!script) return fail("Blender importer script write failed");
    }

    if (stats) {
        stats->instance_count = (uint32_t)instances.size();
        stats->unique_geometry_count = (uint32_t)geometries.size();
        for (const GeometryPayload& g : geometries) {
            stats->vertex_count += g.vertices.size();
            stats->triangle_count += g.triangles.size();
        }
    }
    return true;
}

} // namespace photon
