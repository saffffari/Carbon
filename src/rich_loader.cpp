#include "rich_loader.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <vector>

namespace photon {

static std::string ext_of(const std::string& path) {
    auto dot = path.find_last_of('.');
    std::string ext = (dot == std::string::npos) ? "" : path.substr(dot + 1);
    for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
    return ext;
}

bool file_is_rich(const std::string& path) {
    std::string e = ext_of(path);
    return e == "fbx" || e == "3dm";
}

} // namespace photon

// ============================== FBX (ufbx) ===================================
#include <ufbx.h>

namespace photon {

bool fbx_supported() { return true; }

static bool load_fbx(const std::string& path, EditMesh* out, std::string* err) {
    ufbx_load_opts opts = {};
    opts.generate_missing_normals = true;
    // 6photon is Z-up right-handed (CAD). ufbx retargets whatever the file
    // was authored in — Maya Y-up, Max Z-up — so parts land upright.
    opts.target_axes = ufbx_axes_right_handed_z_up;
    opts.target_unit_meters = 0.0; // keep the file's native units
    ufbx_error error;
    ufbx_scene* scene = ufbx_load_file(path.c_str(), &opts, &error);
    if (!scene) {
        if (err) *err = std::string("FBX: ") + error.description.data;
        return false;
    }

    Mesh soup;
    std::vector<uint32_t> tri_sid;
    uint32_t sid = 0;
    std::vector<uint32_t> tri_indices;
    for (size_t ni = 0; ni < scene->nodes.count; ++ni) {
        ufbx_node* node = scene->nodes.data[ni];
        ufbx_mesh* mesh = node->mesh;
        if (!mesh || mesh->num_faces == 0) continue;
        const ufbx_matrix& g2w = node->geometry_to_world;

        for (size_t fi = 0; fi < mesh->num_faces; ++fi) {
            ufbx_face face = mesh->faces.data[fi];
            tri_indices.resize((size_t)(face.num_indices - 2) * 3);
            uint32_t ntri = ufbx_triangulate_face(tri_indices.data(), tri_indices.size(),
                                                  mesh, face);
            for (uint32_t t = 0; t < ntri; ++t) {
                uint32_t base = (uint32_t)soup.verts.size();
                for (int k = 0; k < 3; ++k) {
                    uint32_t ix = tri_indices[(size_t)t * 3 + k];
                    ufbx_vec3 p = ufbx_get_vertex_vec3(&mesh->vertex_position, ix);
                    p = ufbx_transform_position(&g2w, p);
                    soup.verts.push_back({glm::vec3((float)p.x, (float)p.y, (float)p.z),
                                          glm::vec3(0.0f),
                                          {200, 200, 205, 255}});
                }
                soup.indices.push_back(base);
                soup.indices.push_back(base + 1);
                soup.indices.push_back(base + 2);
                tri_sid.push_back(sid);
            }
        }
        ++sid; // one 6photon object per FBX node instance
    }
    ufbx_free_scene(scene);

    if (soup.verts.empty()) {
        if (err) *err = "FBX: no mesh geometry in file";
        return false;
    }
    glm::vec3 lo{1e30f}, hi{-1e30f};
    for (const auto& v : soup.verts) {
        lo = glm::min(lo, v.pos);
        hi = glm::max(hi, v.pos);
    }
    soup.bmin = lo;
    soup.bmax = hi;

    *out = EditMesh::from_mesh(soup, 1e-5f, 30.0f, nullptr, &tri_sid);
    if (out->empty()) {
        if (err) *err = "FBX: welding produced an empty mesh";
        return false;
    }
    std::printf("[6photon] FBX: %u objects -> %zu tris\n", sid, out->tris.size());
    return true;
}

} // namespace photon

// ============================ Rhino .3dm (openNURBS) ========================
#ifdef SIXP_HAS_OPENNURBS

#include <opennurbs_public.h>

namespace photon {

bool rhino3dm_supported() { return true; }

static bool load_3dm(const std::string& path, EditMesh* out, std::string* err) {
    ONX_Model model;
    if (!model.Read(path.c_str())) {
        if (err) *err = "3DM: read failed";
        return false;
    }

    Mesh soup;
    std::vector<uint32_t> tri_sid;
    uint32_t sid = 0;

    auto append_mesh = [&](const ON_Mesh* m, uint32_t id) {
        if (!m) return;
        const int fc = m->FaceCount();
        for (int f = 0; f < fc; ++f) {
            const ON_MeshFace& mf = m->m_F[f];
            // Quads split into two tris; triangles have vi[2]==vi[3].
            int idx[2][3] = {{mf.vi[0], mf.vi[1], mf.vi[2]}, {mf.vi[0], mf.vi[2], mf.vi[3]}};
            int ntri = mf.IsTriangle() ? 1 : 2;
            for (int t = 0; t < ntri; ++t) {
                uint32_t base = (uint32_t)soup.verts.size();
                for (int k = 0; k < 3; ++k) {
                    ON_3fPoint p = m->m_V[idx[t][k]];
                    soup.verts.push_back(
                        {glm::vec3(p.x, p.y, p.z), glm::vec3(0.0f), {200, 200, 205, 255}});
                }
                soup.indices.push_back(base);
                soup.indices.push_back(base + 1);
                soup.indices.push_back(base + 2);
                tri_sid.push_back(id);
            }
        }
    };

    ONX_ModelComponentIterator it(model, ON_ModelComponent::Type::ModelGeometry);
    for (const ON_ModelComponent* c = it.FirstComponent(); c; c = it.NextComponent()) {
        const ON_ModelGeometryComponent* g = ON_ModelGeometryComponent::Cast(c);
        if (!g) continue;
        const ON_Geometry* geo = g->Geometry(nullptr);
        if (!geo) continue;
        bool used = false;
        if (const ON_Mesh* m = ON_Mesh::Cast(geo)) {
            append_mesh(m, sid);
            used = true;
        } else if (const ON_Brep* brep = ON_Brep::Cast(geo)) {
            // NURBS solids ship with their render meshes when saved from
            // Rhino; openNURBS cannot tessellate, so meshless breps warn.
            ON_SimpleArray<const ON_Mesh*> meshes;
            int n = brep->GetMesh(ON::render_mesh, meshes);
            if (n == 0) n = brep->GetMesh(ON::any_mesh, meshes);
            for (int i = 0; i < meshes.Count(); ++i) append_mesh(meshes[i], sid);
            used = meshes.Count() > 0;
            if (!used)
                std::fprintf(stderr,
                             "[6photon] 3DM: a brep has no saved render mesh (re-save "
                             "from Rhino with render meshes)\n");
        } else if (const ON_Extrusion* ex = ON_Extrusion::Cast(geo)) {
            if (const ON_Mesh* m = ex->m_mesh_cache.Mesh(ON::render_mesh)) {
                append_mesh(m, sid);
                used = true;
            }
        }
        if (used) ++sid;
    }

    if (soup.verts.empty()) {
        if (err) *err = "3DM: no meshed geometry (breps need saved render meshes)";
        return false;
    }
    glm::vec3 lo{1e30f}, hi{-1e30f};
    for (const auto& v : soup.verts) {
        lo = glm::min(lo, v.pos);
        hi = glm::max(hi, v.pos);
    }
    soup.bmin = lo;
    soup.bmax = hi;

    *out = EditMesh::from_mesh(soup, 1e-5f, 30.0f, nullptr, &tri_sid);
    if (out->empty()) {
        if (err) *err = "3DM: welding produced an empty mesh";
        return false;
    }
    std::printf("[6photon] 3DM: %u objects -> %zu tris\n", sid, out->tris.size());
    return true;
}

} // namespace photon

#else
namespace photon {
bool rhino3dm_supported() { return false; }
static bool load_3dm(const std::string&, EditMesh*, std::string* err) {
    if (err) *err = "6photon was built without openNURBS (.3dm support)";
    return false;
}
} // namespace photon
#endif

namespace photon {

bool load_rich(const std::string& path, EditMesh* out, std::string* err) {
    std::string e = ext_of(path);
    if (e == "fbx") return load_fbx(path, out, err);
    if (e == "3dm") return load_3dm(path, out, err);
    if (err) *err = "unsupported rich format ." + e;
    return false;
}

} // namespace photon
