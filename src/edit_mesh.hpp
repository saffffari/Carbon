#pragma once
#include "materials.hpp"
#include "mesh.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace photon {

// The CAD-side source of truth: a WELDED triangle mesh with logical topology on
// top — logical faces (what a user means by "face": one side of a box, the
// barrel of a cylinder), unique edges classified as feature/smooth, and solid
// ids (connected components / imported B-rep solids). The render Mesh (soup
// with crease-aware normals) is DERIVED from this via to_render_mesh(); all
// edits mutate EditMesh and re-derive.
//
// Logical faces come from region-growing across smooth edges (dihedral below
// the crease angle). For STEP imports the tessellator assigns exact B-rep face
// ids instead and rebuild_topology() respects them (seed_face_ids).
struct EditMesh {
    static constexpr uint32_t kNone = 0xffffffffu;

    // --- geometry -----------------------------------------------------------
    std::vector<glm::vec3> pos;      // welded vertex positions
    std::vector<glm::uvec3> tris;    // triangles (indices into pos)
    // Material per tri: a preset id (materials.hpp; 0 = DEFAULT) or, from
    // kMaterialCount up, an entry of imported_materials. ALWAYS sized ==
    // tris.size(); every topology op keeps it in sync. Assigned only through
    // the per-face/per-solid helpers so a logical face stays uniform
    // (to_render_mesh shares corners within a face).
    std::vector<uint8_t> tri_material;

    // Read-only materials the source file brought (an OBJ's MTL): id
    // kMaterialCount + i is entry i. One table per document; empty unless the
    // source carried materials. Copies of the mesh carry it, append() merges
    // tables, and applying a preset replaces an imported id like any other.
    std::vector<ImportedMaterial> imported_materials;

    // PERSISTENT object identity: tri -> object id. Seeded from the B-rep
    // solid structure for STEP (one CAD solid = one object even when the
    // tessellation has unwelded seams) or from connectivity on first build
    // for mesh imports — then maintained through every edit, so objects
    // never re-derive (and never fracture) after a topology rebuild.
    std::vector<uint32_t> tri_solid;

    // --- topology (derived by rebuild_topology) ------------------------------
    std::vector<uint32_t> tri_face;  // tri -> logical face id
    struct Face {
        std::vector<uint32_t> tris;  // member triangles
        glm::vec3 normal{0.0f};      // area-weighted average (unit)
        glm::vec3 center{0.0f};      // area-weighted centroid
        uint32_t solid = 0;          // owning solid (connected component)
        bool planar = false;         // true if all member tris are coplanar-ish
        // The seed id this face was grouped by (an exact B-rep face index from
        // a STEP or exact-model tessellation); kNone for region-grown faces.
        uint32_t seed = kNone;
    };
    std::vector<Face> faces;

    struct Edge {
        uint32_t v0 = 0, v1 = 0;     // v0 < v1
        uint32_t t0 = kNone, t1 = kNone; // adjacent triangles (t1 == kNone: boundary)
        bool feature = false;        // boundary OR between two different logical faces
    };
    std::vector<Edge> edges;
    uint32_t solid_count = 0;

    glm::vec3 bmin{0.0f}, bmax{0.0f};

    // --- build / derive ------------------------------------------------------
    // Weld a render-mesh soup (STL/OBJ/PLY) into shared vertices, drop
    // degenerates, then rebuild topology. weld_eps is RELATIVE to the bbox
    // diagonal (1e-6 is a good default). tri_face_seeds (optional, one id per
    // INPUT triangle — the STEP tessellator's exact B-rep face ids) replaces
    // crease-angle region growing. When solid seeds are present, weld_eps is
    // relative to each solid's own bbox so small parts in a large assembly do
    // not collapse; ordinary unseeded imports retain the complete-mesh bbox.
    // A soup's per-triangle materials and imported table (OBJ + MTL) ride
    // through the weld in lockstep with the surviving triangles.
    // Merge another welded mesh in as NEW objects: fresh stable solid ids
    // starting at this mesh's solid_count; its imported materials merge into
    // this table (adopt_materials). Rebuilds topology.
    void append(const EditMesh& other);

    static EditMesh from_mesh(const Mesh& soup, float rel_weld_eps = 1e-6f,
                              float crease_deg = 30.0f,
                              const std::vector<uint32_t>* tri_face_seeds = nullptr,
                              const std::vector<uint32_t>* tri_solid_seeds = nullptr);

    // Recompute faces/edges/solids/bounds from pos+tris. If seed_face_ids is
    // non-null (size == tris.size(), from a STEP tessellation) logical faces
    // follow it verbatim; otherwise faces grow across smooth edges.
    void rebuild_topology(float crease_deg = 30.0f,
                          const std::vector<uint32_t>* seed_face_ids = nullptr,
                          const std::vector<uint32_t>* seed_solid_ids = nullptr);

    // Derive the drawable soup: verts duplicated per (vertex, face) with
    // normals smoothed WITHIN a logical face and hard across faces.
    // out_tri_src maps render tri -> EditMesh tri; out_vert_src maps render
    // vert -> EditMesh vert (for edit flags / picking).
    // solid_hidden (optional, indexed by solid id): excluded from the output.
    Mesh to_render_mesh(std::vector<uint32_t>* out_tri_src = nullptr,
                        std::vector<uint32_t>* out_vert_src = nullptr,
                        const std::vector<uint8_t>* solid_hidden = nullptr) const;

    // Unique feature-edge line list (2 verts per line; w = moving flag from the
    // optional per-EditMesh-vert flag array) for the wireframe/edge renderer.
    std::vector<glm::vec4> feature_edge_lines(const std::vector<uint8_t>* moving = nullptr,
                                              const std::vector<uint8_t>* solid_hidden = nullptr) const;

    // --- queries -------------------------------------------------------------
    struct RayHit {
        uint32_t tri = kNone;
        float t = 0.0f;
        glm::vec3 point{0.0f};
    };
    // Closest triangle along the ray (brute force; CAD meshes are small).
    // `skip_solid` (index = solid id, non-zero = ignore) lets a ray pass
    // through bodies that are hidden or outside the active component.
    bool raycast(const glm::vec3& ro, const glm::vec3& rd, RayHit* out,
                 const std::vector<uint8_t>* skip_solid = nullptr) const;

    // Vertices on at least one feature edge (falls back to ALL verts on a
    // fully smooth mesh) — the grabbable/snappable "corners".
    std::vector<uint32_t> feature_verts() const;

    bool empty() const { return pos.empty() || tris.empty(); }
    glm::vec3 center() const { return 0.5f * (bmin + bmax); }
    float radius() const { return 0.5f * glm::length(bmax - bmin); }
    glm::vec3 tri_normal(uint32_t t) const;
    float tri_area(uint32_t t) const;

    // Vertices used by a face / a solid / an edge (unique, ascending).
    std::vector<uint32_t> face_verts(uint32_t face) const;
    std::vector<uint32_t> solid_verts(uint32_t solid) const;

    // --- edits (geometry only; caller re-derives render data) ----------------
    void transform_verts(const std::vector<uint32_t>& verts, const glm::mat4& M);
    void recompute_bounds();

    // Assign a material preset (materials.hpp index) to whole faces / solids.
    // Face/solid granularity only — per-tri assignment would split render
    // corners mid-face.
    void set_material_faces(const std::vector<uint32_t>& face_ids, uint8_t m);
    void set_material_solids(const std::vector<uint32_t>& solid_ids, uint8_t m);

    // Imported material lookups (unknown ids read as DEFAULT).
    const char* material_name(uint8_t id) const {
        return photon::material_name(imported_materials, id);
    }
    glm::vec3 material_albedo_srgb(uint8_t id) const {
        return photon::material_albedo_srgb(imported_materials, id);
    }
    // Merge another document's imported table into this one (identical
    // entries are shared). Returns the id remap for that document's
    // tri_material values; presets map to themselves.
    std::array<uint8_t, 256> adopt_materials(const std::vector<ImportedMaterial>& other);

    // PushPull topology prep: split the face's boundary verts away from its
    // neighbors and stitch zero-height side walls. Returns the verts that move
    // (the face's verts, now uniquely owned). Preview translates them along the
    // face normal; confirm bakes + rebuild_topology, cancel restores a backup.
    std::vector<uint32_t> pushpull_prepare(uint32_t face);

    // Duplicate whole solids (Copy). Returns the NEW verts (move targets).
    // Caller rebuilds topology after the accompanying transform is baked.
    std::vector<uint32_t> duplicate_solids(const std::vector<uint32_t>& solids);

    // Delete all triangles of the given faces / solids, dropping orphan verts.
    void delete_faces(const std::vector<uint32_t>& face_ids);
    void delete_solids(const std::vector<uint32_t>& solid_ids);
};

// Flat little-endian form of an imported material table, shared by the
// recovery slot and .carpart snapshots. decode validates every length and
// value and returns false (leaving *out untouched) on anything malformed.
std::string encode_imported_materials(const std::vector<ImportedMaterial>& table);
bool decode_imported_materials(const char* data, size_t size,
                               std::vector<ImportedMaterial>* out);

} // namespace photon
