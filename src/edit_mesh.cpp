#include "edit_mesh.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace photon {

namespace {

// Quantized-position key for welding. Collisions across cells are resolved by
// the exact-match check in the bucket walk, so the hash only needs to be fast.
struct CellKey {
    uint32_t owner;
    int64_t x, y, z;
    bool operator==(const CellKey& o) const {
        return owner == o.owner && x == o.x && y == o.y && z == o.z;
    }
};
struct CellHash {
    size_t operator()(const CellKey& k) const {
        return (size_t)((uint64_t)k.x * 73856093ull ^ (uint64_t)k.y * 19349663ull ^
                        (uint64_t)k.z * 83492791ull ^
                        (uint64_t)k.owner * 2654435761ull);
    }
};

struct EdgeKey {
    uint32_t a, b; // a < b
    bool operator==(const EdgeKey& o) const { return a == o.a && b == o.b; }
};
struct EdgeHash {
    size_t operator()(const EdgeKey& k) const {
        return ((size_t)k.a << 32) | k.b;
    }
};

// A position index is an editable degree of freedom, so it may belong to only
// one persistent object. Import welding can encounter coincident vertices from
// separate STEP solids (mating faces are the common case); sharing those
// indices makes an object transform deform its neighbor. Split such indices
// before deriving any adjacency, faces, or render data.
bool split_cross_solid_vertices(std::vector<glm::vec3>& pos,
                                std::vector<glm::uvec3>& tris,
                                const std::vector<uint32_t>& tri_solid) {
    if (tri_solid.size() != tris.size() || pos.empty()) return false;

    const size_t original_pos_count = pos.size();
    std::vector<uint32_t> owner(original_pos_count, EditMesh::kNone);
    std::unordered_map<uint64_t, uint32_t> split;
    split.reserve(original_pos_count / 8 + 1);

    for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
        const uint32_t solid = tri_solid[t];
        if (solid == EditMesh::kNone) continue;
        for (int corner = 0; corner < 3; ++corner) {
            uint32_t& v = tris[t][corner];
            if (v >= original_pos_count) continue;
            if (owner[v] == EditMesh::kNone) {
                owner[v] = solid;
                continue;
            }
            if (owner[v] == solid) continue;

            const uint64_t key = ((uint64_t)v << 32) | solid;
            auto [it, inserted] = split.emplace(key, (uint32_t)pos.size());
            if (inserted) pos.push_back(pos[v]);
            v = it->second;
        }
    }
    return !split.empty();
}

} // namespace

glm::vec3 EditMesh::tri_normal(uint32_t t) const {
    const glm::uvec3& tr = tris[t];
    glm::vec3 n = glm::cross(pos[tr.y] - pos[tr.x], pos[tr.z] - pos[tr.x]);
    float len = glm::length(n);
    return (len > 1e-20f) ? n / len : glm::vec3(0.0f, 1.0f, 0.0f);
}

float EditMesh::tri_area(uint32_t t) const {
    const glm::uvec3& tr = tris[t];
    return 0.5f * glm::length(glm::cross(pos[tr.y] - pos[tr.x], pos[tr.z] - pos[tr.x]));
}

EditMesh EditMesh::from_mesh(const Mesh& soup, float rel_weld_eps, float crease_deg,
                             const std::vector<uint32_t>* tri_face_seeds,
                             const std::vector<uint32_t>* tri_solid_seeds) {
    EditMesh em;
    if (soup.empty()) return em;

    const size_t input_tri_count = soup.indices.size() / 3;
    const bool seeded = tri_face_seeds && tri_face_seeds->size() == input_tri_count;
    const bool sseeded = tri_solid_seeds && tri_solid_seeds->size() == input_tri_count;

    struct WeldSpace {
        glm::vec3 origin{0.0f};
        float eps = 0.0f;
        float inv_cell = 0.0f;
    };
    const float diag = glm::length(soup.bmax - soup.bmin);
    const float global_eps = std::max(diag, 1e-6f) * rel_weld_eps;
    const WeldSpace global_space{
        glm::vec3(0.0f), global_eps, 1.0f / std::max(global_eps, 1e-30f)};

    // A STEP assembly may place sub-millimetre hardware beside metre-scale
    // structure. Scaling every object's tolerance from the complete assembly
    // silently collapses narrow features on the small parts. Seeded imports
    // therefore derive one weld space per persistent solid. Ordinary
    // unseeded mesh imports deliberately retain their historical global-bbox
    // tolerance and encounter order.
    struct SolidWeldBounds {
        glm::vec3 bmin{std::numeric_limits<float>::max()};
        glm::vec3 bmax{std::numeric_limits<float>::lowest()};
        WeldSpace space;
    };
    std::unordered_map<uint32_t, SolidWeldBounds> solid_spaces;
    if (sseeded) {
        solid_spaces.reserve(std::min(input_tri_count, (size_t)4096));
        uint32_t active_owner = kNone;
        SolidWeldBounds* active_bounds = nullptr;
        for (size_t t = 0; t < input_tri_count; ++t) {
            const uint32_t owner = (*tri_solid_seeds)[t];
            // Importers emit at least one complete face at a time, so most
            // adjacent triangles share an owner. Avoid hashing that owner for
            // every triangle while retaining arbitrary seed ordering.
            if (active_bounds == nullptr || owner != active_owner) {
                active_owner = owner;
                active_bounds = &solid_spaces[owner];
            }
            for (size_t corner = 0; corner < 3; ++corner) {
                const glm::vec3& p = soup.verts[soup.indices[t * 3 + corner]].pos;
                active_bounds->bmin = glm::min(active_bounds->bmin, p);
                active_bounds->bmax = glm::max(active_bounds->bmax, p);
            }
        }
        for (auto& [owner, bounds] : solid_spaces) {
            (void)owner;
            const float solid_diag = glm::length(bounds.bmax - bounds.bmin);
            const float solid_eps = std::max(solid_diag, 1e-6f) * rel_weld_eps;
            bounds.space = {bounds.bmin, solid_eps,
                            1.0f / std::max(solid_eps, 1e-30f)};
        }
    }

    std::unordered_map<CellKey, std::vector<uint32_t>, CellHash> grid;
    grid.reserve(soup.verts.size());
    // Position ids are editable degrees of freedom. When an importer supplies
    // object ownership, weld only inside that object's namespace: two mating
    // STEP parts may be exactly (or nearly) coincident without being the same
    // editable vertex. The owner array parallels em.pos and keeps a single
    // spatial grid fast while making candidate acceptance object-local.
    std::vector<uint32_t> pos_owner;
    pos_owner.reserve(soup.verts.size());
    auto weld = [&](const glm::vec3& p, uint32_t owner, const WeldSpace& space) {
        const glm::vec3 q = p - space.origin;
        // Probe every cell the epsilon-ball around p can touch (<= 3 per axis).
        const int64_t lo[3] = {
            (int64_t)std::floor((q.x - space.eps) * space.inv_cell),
            (int64_t)std::floor((q.y - space.eps) * space.inv_cell),
            (int64_t)std::floor((q.z - space.eps) * space.inv_cell)};
        const int64_t hi[3] = {
            (int64_t)std::floor((q.x + space.eps) * space.inv_cell),
            (int64_t)std::floor((q.y + space.eps) * space.inv_cell),
            (int64_t)std::floor((q.z + space.eps) * space.inv_cell)};
        uint32_t found = kNone;
        for (int64_t cx = lo[0]; cx <= hi[0] && found == kNone; ++cx)
            for (int64_t cy = lo[1]; cy <= hi[1] && found == kNone; ++cy)
                for (int64_t cz = lo[2]; cz <= hi[2] && found == kNone; ++cz) {
                    auto it = grid.find({owner, cx, cy, cz});
                    if (it == grid.end()) continue;
                    for (uint32_t cand : it->second)
                        if (pos_owner[cand] == owner &&
                            glm::length(em.pos[cand] - p) <= space.eps) {
                            found = cand;
                            break;
                        }
                }
        if (found == kNone) {
            found = (uint32_t)em.pos.size();
            em.pos.push_back(p);
            pos_owner.push_back(owner);
            grid[{owner, (int64_t)std::floor(q.x * space.inv_cell),
                  (int64_t)std::floor(q.y * space.inv_cell),
                  (int64_t)std::floor(q.z * space.inv_cell)}]
                .push_back(found);
        }
        return found;
    };

    // Preserve the legacy soup-vertex encounter order for ordinary mesh
    // imports. Epsilon welding is intentionally greedy/non-transitive, so
    // changing this order can erase a narrow feature even when ownership is
    // not available. Seeded CAD imports must instead weld per triangle corner
    // because a single soup index may be referenced by more than one solid.
    std::vector<uint32_t> remap;
    if (!sseeded) {
        remap.resize(soup.verts.size());
        for (size_t i = 0; i < soup.verts.size(); ++i)
            remap[i] = weld(soup.verts[i].pos, 0, global_space);
    }

    // STEP triangulations are indexed, so the same source node commonly
    // appears in many triangle corners. Cache the welded result per
    // (source-index, solid) pair instead of repeating the 27-cell spatial
    // lookup for every corner. A source index may still be referenced by more
    // than one solid in arbitrary caller data; the solid stays part of the key
    // so touching objects never share an editable vertex.
    std::vector<uint32_t> seeded_owner;
    std::vector<uint32_t> seeded_remap;
    std::unordered_map<uint64_t, uint32_t> alternate_seeded_remap;
    if (sseeded) {
        seeded_owner.assign(soup.verts.size(), kNone);
        seeded_remap.assign(soup.verts.size(), kNone);
    }
    auto seeded_weld = [&](uint32_t source, uint32_t owner, const WeldSpace& space) {
        if (seeded_remap[source] == kNone) {
            seeded_owner[source] = owner;
            seeded_remap[source] = weld(soup.verts[source].pos, owner, space);
            return seeded_remap[source];
        }
        if (seeded_owner[source] == owner) return seeded_remap[source];
        const uint64_t key = ((uint64_t)source << 32) | owner;
        auto it = alternate_seeded_remap.find(key);
        if (it != alternate_seeded_remap.end()) return it->second;
        const uint32_t mapped = weld(soup.verts[source].pos, owner, space);
        alternate_seeded_remap.emplace(key, mapped);
        return mapped;
    };

    em.tris.reserve(soup.indices.size() / 3);
    std::vector<uint32_t> seeds; // filtered in sync with degenerate-tri drops
    std::vector<uint32_t> sseeds;
    // Imported per-triangle materials (OBJ + MTL) ride the same filter. An id
    // the soup's table cannot resolve falls back to DEFAULT here, once.
    const bool mseeded = soup.tri_material.size() == input_tri_count;
    const size_t mat_limit = kMaterialCount + std::min(soup.materials.size(),
                                                       (size_t)kImportedMaterialMax);
    std::vector<uint8_t> mats;
    uint32_t active_owner = kNone;
    const WeldSpace* active_space = nullptr;
    for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
        const uint32_t owner = sseeded ? (*tri_solid_seeds)[i / 3] : 0;
        if (sseeded && (active_space == nullptr || owner != active_owner)) {
            active_owner = owner;
            active_space = &solid_spaces.at(owner).space;
        }
        const WeldSpace& space = sseeded ? *active_space : global_space;
        const uint32_t a = sseeded ? seeded_weld(soup.indices[i], owner, space)
                                   : remap[soup.indices[i]];
        const uint32_t b = sseeded ? seeded_weld(soup.indices[i + 1], owner, space)
                                   : remap[soup.indices[i + 1]];
        const uint32_t c = sseeded ? seeded_weld(soup.indices[i + 2], owner, space)
                                   : remap[soup.indices[i + 2]];
        if (a == b || b == c || a == c) continue; // collapsed by welding
        em.tris.push_back({a, b, c});
        if (seeded) seeds.push_back((*tri_face_seeds)[i / 3]);
        if (sseeded) sseeds.push_back((*tri_solid_seeds)[i / 3]);
        if (mseeded) {
            const uint8_t m = soup.tri_material[i / 3];
            mats.push_back(m < mat_limit ? m : 0);
        }
    }
    if (mseeded) {
        em.tri_material = std::move(mats);
        em.imported_materials.assign(soup.materials.begin(),
                                     soup.materials.begin() + (mat_limit - kMaterialCount));
    } else {
        em.tri_material.assign(em.tris.size(), 0); // everything starts DEFAULT
    }

    em.rebuild_topology(crease_deg, seeded ? &seeds : nullptr,
                        sseeded ? &sseeds : nullptr);
    return em;
}

void EditMesh::rebuild_topology(float crease_deg, const std::vector<uint32_t>* seed_face_ids,
                                const std::vector<uint32_t>* seed_solid_ids) {
    // Copy caller seeds before clearing derived state. This also makes passing
    // a snapshot of the current tri_face safe and retains each old face as a
    // local reclassification group for kNone (partially edited) triangles.
    const bool have_face_seeds = seed_face_ids && seed_face_ids->size() == tris.size();
    const std::vector<uint32_t> face_seed = have_face_seeds
                                                ? *seed_face_ids
                                                : std::vector<uint32_t>{};
    const std::vector<uint32_t> reclass_group =
        have_face_seeds && tri_face.size() == tris.size()
            ? tri_face
            : std::vector<uint32_t>{};
    if (seed_solid_ids && seed_solid_ids->size() == tris.size()) tri_solid = *seed_solid_ids;
    // Enforce object-local edit vertices for seeded imports and also repair old
    // recovery files produced before this invariant existed.
    split_cross_solid_vertices(pos, tris, tri_solid);
    faces.clear();
    edges.clear();
    tri_face.assign(tris.size(), kNone);
    tri_material.resize(tris.size(), 0); // safety net for hand-built meshes
    solid_count = 0;
    recompute_bounds();
    if (tris.empty()) return;

    // --- unique edges + triangle adjacency ----------------------------------
    std::unordered_map<EdgeKey, uint32_t, EdgeHash> edge_of;
    edge_of.reserve(tris.size() * 3 / 2);
    // Per-tri: the 3 edge ids (for region growing).
    std::vector<std::array<uint32_t, 3>> tri_edges(tris.size());
    // Object discovery must include every incident triangle on a non-manifold
    // edge even though Edge retains only t0/t1 for ordinary shading adjacency.
    std::vector<uint32_t> component_parent(tris.size());
    for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) component_parent[t] = t;
    auto component_root = [&](uint32_t t) {
        while (component_parent[t] != t) {
            component_parent[t] = component_parent[component_parent[t]];
            t = component_parent[t];
        }
        return t;
    };
    auto join_components = [&](uint32_t a, uint32_t b) {
        a = component_root(a);
        b = component_root(b);
        if (a != b) component_parent[b] = a;
    };

    for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
        const glm::uvec3& tr = tris[t];
        const uint32_t v[3] = {tr.x, tr.y, tr.z};
        for (int k = 0; k < 3; ++k) {
            uint32_t a = v[k], b = v[(k + 1) % 3];
            if (a > b) std::swap(a, b);
            auto it = edge_of.find({a, b});
            if (it == edge_of.end()) {
                uint32_t id = (uint32_t)edges.size();
                edges.push_back({a, b, t, kNone, false});
                edge_of.emplace(EdgeKey{a, b}, id);
                tri_edges[t][k] = id;
            } else {
                Edge& e = edges[it->second];
                join_components(e.t0, t);
                if (e.t1 == kNone) e.t1 = t;
                // Non-manifold (3+ tris on an edge): t0/t1 keep the first two
                // for shading; component_parent above still connects them all.
                tri_edges[t][k] = it->second;
            }
        }
    }

    // --- objects ---------------------------------------------------------------
    // Persistent identity when we have it; otherwise derive connected
    // components over shared edges ONCE and remember them. Never re-derived,
    // so objects cannot fracture when an edit splits a connectivity island.
    if (tri_solid.size() != tris.size()) {
        tri_solid.resize(tris.size());
        std::unordered_map<uint32_t, uint32_t> solid_for_root;
        solid_for_root.reserve(tris.size());
        uint32_t next = 0;
        for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
            const uint32_t root = component_root(t);
            auto [it, inserted] = solid_for_root.emplace(root, next);
            if (inserted) ++next;
            tri_solid[t] = it->second;
        }

        // Components that meet only at a welded point have different solid ids
        // but still alias that position. Split them, then rebuild adjacency once
        // with the now-persistent ownership map.
        if (split_cross_solid_vertices(pos, tris, tri_solid)) {
            rebuild_topology(crease_deg, seed_face_ids, nullptr);
            return;
        }
    }
    for (uint32_t id : tri_solid)
        if (id != kNone) solid_count = std::max(solid_count, id + 1);

    // --- smooth vs feature edges ---------------------------------------------
    const float cos_crease = std::cos(glm::radians(crease_deg));
    std::vector<glm::vec3> tn(tris.size());
    for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) tn[t] = tri_normal(t);

    std::vector<uint8_t> smooth(edges.size(), 0);
    for (size_t e = 0; e < edges.size(); ++e) {
        if (edges[e].t1 == kNone) continue; // boundary => feature
        smooth[e] = glm::dot(tn[edges[e].t0], tn[edges[e].t1]) >= cos_crease;
    }

    // --- logical faces --------------------------------------------------------
    if (have_face_seeds) {
        // STEP path: group by both B-rep face and owning solid. A malformed or
        // reused face seed must never merge selection across object boundaries.
        // kNone is deliberately left unseeded: localized topology edits can
        // reclassify only the affected triangles without discarding authored
        // face identity everywhere else in an assembly.
        std::unordered_map<uint64_t, uint32_t> face_for_seed;
        face_for_seed.reserve(tris.size() / 2 + 1);
        for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
            if (face_seed[t] == kNone) continue;
            const uint64_t key = ((uint64_t)face_seed[t] << 32) | tri_solid[t];
            auto [it, inserted] = face_for_seed.emplace(key, (uint32_t)faces.size());
            if (inserted) {
                faces.emplace_back();
                faces.back().seed = face_seed[t];
            }
            tri_face[t] = it->second;
            faces[it->second].tris.push_back(t);
        }

        // Region-grow only the explicitly unseeded edit neighborhood. It may
        // split/merge as geometry changes, but cannot absorb an untouched
        // imported face. Material boundaries remain hard while reclassifying.
        std::vector<uint32_t> stack;
        for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
            if (face_seed[t] != kNone || tri_face[t] != kNone) continue;
            const uint32_t fid = (uint32_t)faces.size();
            faces.emplace_back();
            stack.push_back(t);
            tri_face[t] = fid;
            while (!stack.empty()) {
                const uint32_t cur = stack.back();
                stack.pop_back();
                faces[fid].tris.push_back(cur);
                for (uint32_t eid : tri_edges[cur]) {
                    if (!smooth[eid]) continue;
                    const Edge& e = edges[eid];
                    const uint32_t other = (e.t0 == cur) ? e.t1 : e.t0;
                    if (other != kNone && face_seed[other] == kNone &&
                        tri_face[other] == kNone &&
                        tri_solid[other] == tri_solid[cur] &&
                        tri_material[other] == tri_material[cur] &&
                        (reclass_group.empty() ||
                         reclass_group[other] == reclass_group[cur])) {
                        tri_face[other] = fid;
                        stack.push_back(other);
                    }
                }
            }
        }
    } else {
        // Region-grow across smooth edges. An imported material's boundary is
        // hard: it is a fact of the source (a sphere half chrome, half paint)
        // and must not be harmonized away below. Preset ids keep merging
        // across smooth edges as before (a pulled face's walls join the
        // coplanar sides).
        auto material_joins = [&](uint32_t a, uint32_t b) {
            const uint8_t ma = tri_material[a], mb = tri_material[b];
            return ma == mb || (!material_is_imported(ma) && !material_is_imported(mb));
        };
        std::vector<uint32_t> stack;
        for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
            if (tri_face[t] != kNone) continue;
            uint32_t fid = (uint32_t)faces.size();
            faces.emplace_back();
            stack.push_back(t);
            tri_face[t] = fid;
            while (!stack.empty()) {
                uint32_t cur = stack.back();
                stack.pop_back();
                faces[fid].tris.push_back(cur);
                for (uint32_t eid : tri_edges[cur]) {
                    if (!smooth[eid]) continue;
                    const Edge& e = edges[eid];
                    uint32_t other = (e.t0 == cur) ? e.t1 : e.t0;
                    if (other != kNone && tri_face[other] == kNone &&
                        tri_solid[other] == tri_solid[cur] && material_joins(other, cur)) {
                        tri_face[other] = fid;
                        stack.push_back(other);
                    }
                }
            }
        }
    }

    // A logical face must be material-uniform (to_render_mesh shares corners
    // within a face; mixed tris would interpolate material ids). Region growing
    // can merge differently-assigned tris across a smooth edge — harmonize to
    // the face's first (lowest-index) tri.
    for (const Face& f : faces) {
        if (f.tris.empty()) continue;
        const uint8_t m = tri_material[f.tris[0]];
        for (uint32_t t : f.tris) tri_material[t] = m;
    }

    // Feature flag: boundary or a face transition.
    for (size_t e = 0; e < edges.size(); ++e) {
        const Edge& ed = edges[e];
        edges[e].feature = (ed.t1 == kNone) || (tri_face[ed.t0] != tri_face[ed.t1]);
    }

    // Face normal / centroid / planarity.
    for (Face& f : faces) {
        glm::vec3 nsum(0.0f), csum(0.0f);
        float asum = 0.0f;
        for (uint32_t t : f.tris) {
            float a = tri_area(t);
            const glm::uvec3& tr = tris[t];
            nsum += tn[t] * a;
            csum += (pos[tr.x] + pos[tr.y] + pos[tr.z]) * (a / 3.0f);
            asum += a;
        }
        float nlen = glm::length(nsum);
        f.normal = (nlen > 1e-20f) ? nsum / nlen : glm::vec3(0.0f, 1.0f, 0.0f);
        f.center = (asum > 1e-20f) ? csum / asum : glm::vec3(0.0f);
        f.planar = true;
        for (uint32_t t : f.tris)
            if (glm::dot(tn[t], f.normal) < 0.999f) {
                f.planar = false;
                break;
            }
        if (!f.tris.empty()) f.solid = tri_solid[f.tris[0]];
    }
}

Mesh EditMesh::to_render_mesh(std::vector<uint32_t>* out_tri_src,
                              std::vector<uint32_t>* out_vert_src,
                              const std::vector<uint8_t>* solid_hidden) const {
    Mesh m;
    if (out_vert_src) out_vert_src->clear();
    if (empty()) return m;

    // Per (vertex, face) corner: normals accumulate area-weighted within the
    // face only => smooth inside a logical face, hard crease across faces.
    std::unordered_map<uint64_t, uint32_t> corner; // (vert<<32|face) -> render vert
    corner.reserve(pos.size() * 2);

    m.indices.reserve(tris.size() * 3);
    if (out_tri_src) {
        out_tri_src->clear();
        out_tri_src->reserve(tris.size());
    }

    // Curved logical faces (tri normals disagree) get the wireframe contour
    // band; flat faces must NOT — at grazing view angles the band floods an
    // entire plate white. Flat outlines come from feature edges alone.
    std::vector<uint8_t> face_curved(faces.size(), 0);
    for (size_t fi = 0; fi < faces.size(); ++fi) {
        const Face& F = faces[fi];
        if (F.tris.size() < 2) continue;
        glm::vec3 n0(0.0f);
        for (uint32_t t : F.tris) {
            const glm::uvec3& tr = tris[t];
            glm::vec3 n = glm::cross(pos[tr.y] - pos[tr.x], pos[tr.z] - pos[tr.x]);
            float l = glm::length(n);
            if (l < 1e-12f) continue;
            n /= l;
            if (glm::length(n0) < 0.5f) { n0 = n; continue; }
            if (glm::dot(n0, n) < 0.9962f) { face_curved[fi] = 255; break; } // ~5 deg
        }
    }

    auto tri_hidden = [&](uint32_t t) {
        if (!solid_hidden) return false;
        uint32_t s = faces[tri_face[t]].solid;
        return s < solid_hidden->size() && (*solid_hidden)[s];
    };
    for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
        if (tri_hidden(t)) continue;
        const glm::uvec3& tr = tris[t];
        glm::vec3 fn = glm::cross(pos[tr.y] - pos[tr.x], pos[tr.z] - pos[tr.x]); // area-weighted
        const uint32_t f = tri_face[t];
        const uint32_t v[3] = {tr.x, tr.y, tr.z};
        for (int k = 0; k < 3; ++k) {
            uint64_t key = ((uint64_t)v[k] << 32) | f;
            auto it = corner.find(key);
            uint32_t ridx;
            if (it == corner.end()) {
                ridx = (uint32_t)m.verts.size();
                // color.r = material preset id (faces are material-uniform, so
                // corner sharing is safe); g/b spare; a = editor moving flag
                // (255 = static — app flips it to 0 on dragged verts).
                m.verts.push_back({pos[v[k]], glm::vec3(0.0f),
                                   {tri_material[t], face_curved[f], 0, 255}});
                if (out_vert_src) out_vert_src->push_back(v[k]);
                corner.emplace(key, ridx);
            } else {
                ridx = it->second;
            }
            m.verts[ridx].normal += fn;
            m.indices.push_back(ridx);
        }
        if (out_tri_src) out_tri_src->push_back(t);
    }

    for (auto& v : m.verts) {
        float len = glm::length(v.normal);
        v.normal = (len > 1e-20f) ? v.normal / len : glm::vec3(0.0f, 1.0f, 0.0f);
    }
    m.bmin = bmin;
    m.bmax = bmax;
    m.materials = imported_materials; // ids >= kMaterialCount in color.r
    return m;
}

std::vector<glm::vec4> EditMesh::feature_edge_lines(const std::vector<uint8_t>* moving,
                                                    const std::vector<uint8_t>* solid_hidden) const {
    std::vector<glm::vec4> lines;
    auto flag = [&](uint32_t v) {
        return (moving && v < moving->size() && (*moving)[v]) ? 1.0f : 0.0f;
    };
    auto edge_hidden = [&](const Edge& e) {
        if (!solid_hidden) return false;
        uint32_t s = faces[tri_face[e.t0]].solid;
        return s < solid_hidden->size() && (*solid_hidden)[s];
    };
    for (const Edge& e : edges)
        if (e.feature) {
            if (edge_hidden(e)) continue;
            lines.push_back(glm::vec4(pos[e.v0], flag(e.v0)));
            lines.push_back(glm::vec4(pos[e.v1], flag(e.v1)));
        }
    return lines;
}

std::vector<uint32_t> EditMesh::face_verts(uint32_t face) const {
    std::vector<uint32_t> out;
    if (face >= faces.size()) return out;
    for (uint32_t t : faces[face].tris) {
        out.push_back(tris[t].x);
        out.push_back(tris[t].y);
        out.push_back(tris[t].z);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<uint32_t> EditMesh::solid_verts(uint32_t solid) const {
    std::vector<uint32_t> out;
    // tri_solid is persistent object identity; faces are only a derived
    // selection view and may be temporarily stale during topology edits.
    for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
        if (t >= tri_solid.size() || tri_solid[t] != solid) continue;
        out.push_back(tris[t].x);
        out.push_back(tris[t].y);
        out.push_back(tris[t].z);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

bool EditMesh::raycast(const glm::vec3& ro, const glm::vec3& rd, RayHit* out,
                       const std::vector<uint8_t>* skip_solid) const {
    // Moller-Trumbore over every triangle; keep the nearest front hit.
    float best = std::numeric_limits<float>::max();
    uint32_t best_tri = kNone;
    const bool skipping = skip_solid && !skip_solid->empty() && tri_solid.size() == tris.size();
    for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
        if (skipping && tri_solid[t] < skip_solid->size() && (*skip_solid)[tri_solid[t]]) continue;
        const glm::uvec3& tr = tris[t];
        const glm::vec3& a = pos[tr.x];
        glm::vec3 e1 = pos[tr.y] - a, e2 = pos[tr.z] - a;
        glm::vec3 pv = glm::cross(rd, e2);
        float det = glm::dot(e1, pv);
        if (std::fabs(det) < 1e-12f) continue;
        float inv = 1.0f / det;
        glm::vec3 tv = ro - a;
        float u = glm::dot(tv, pv) * inv;
        if (u < -1e-6f || u > 1.0f + 1e-6f) continue;
        glm::vec3 qv = glm::cross(tv, e1);
        float v = glm::dot(rd, qv) * inv;
        if (v < -1e-6f || u + v > 1.0f + 1e-6f) continue;
        float tt = glm::dot(e2, qv) * inv;
        if (tt > 1e-6f && tt < best) {
            best = tt;
            best_tri = t;
        }
    }
    if (best_tri == kNone) return false;
    if (out) {
        out->tri = best_tri;
        out->t = best;
        out->point = ro + rd * best;
    }
    return true;
}

std::vector<uint32_t> EditMesh::feature_verts() const {
    std::vector<uint8_t> on(pos.size(), 0);
    bool any = false;
    for (const Edge& e : edges)
        if (e.feature) {
            on[e.v0] = on[e.v1] = 1;
            any = true;
        }
    std::vector<uint32_t> out;
    if (!any) {
        out.resize(pos.size());
        for (uint32_t i = 0; i < (uint32_t)pos.size(); ++i) out[i] = i;
        return out;
    }
    for (uint32_t i = 0; i < (uint32_t)pos.size(); ++i)
        if (on[i]) out.push_back(i);
    return out;
}

std::vector<uint32_t> EditMesh::pushpull_prepare(uint32_t face) {
    std::vector<uint32_t> moving;
    if (face >= faces.size()) return moving;
    Face& F = faces[face];
    std::vector<uint8_t> in_face(tris.size(), 0);
    for (uint32_t t : F.tris) in_face[t] = 1;

    // Boundary edges of the face: one adjacent tri inside, the other not.
    struct BEdge { uint32_t a, b; };            // ordered along the face winding
    std::vector<BEdge> boundary;
    std::unordered_map<uint64_t, int> edge_count; // undirected presence inside face
    auto ekey = [](uint32_t a, uint32_t b) {
        return ((uint64_t)std::min(a, b) << 32) | std::max(a, b);
    };
    for (uint32_t t : F.tris) {
        const glm::uvec3& tr = tris[t];
        const uint32_t v[3] = {tr.x, tr.y, tr.z};
        for (int k = 0; k < 3; ++k) edge_count[ekey(v[k], v[(k + 1) % 3])]++;
    }
    for (uint32_t t : F.tris) {
        const glm::uvec3& tr = tris[t];
        const uint32_t v[3] = {tr.x, tr.y, tr.z};
        for (int k = 0; k < 3; ++k) {
            uint32_t a = v[k], b = v[(k + 1) % 3];
            if (edge_count[ekey(a, b)] == 1) boundary.push_back({a, b}); // face-winding order
        }
    }

    // Duplicate every boundary vertex; face tris switch to the duplicates so the
    // originals stay glued to the neighbor faces.
    std::unordered_map<uint32_t, uint32_t> dup;
    for (const BEdge& e : boundary) {
        for (uint32_t v : {e.a, e.b})
            if (!dup.count(v)) {
                dup[v] = (uint32_t)pos.size();
                pos.push_back(pos[v]);
            }
    }
    for (uint32_t t : F.tris) {
        glm::uvec3& tr = tris[t];
        for (int k = 0; k < 3; ++k) {
            auto it = dup.find(tr[k]);
            if (it != dup.end()) tr[k] = it->second;
        }
    }

    // Side walls: (a, b) original edge -> quad a,b,b',a' (outward-facing when
    // the pull goes along +normal; a pull along -normal flips them inside out,
    // which is fine — shading is two-sided and topology gets rebuilt on bake).
    uint32_t wall_face = (uint32_t)faces.size();
    const uint8_t wall_mat = F.tris.empty() ? 0 : tri_material[F.tris[0]];
    const uint32_t wall_solid = F.solid;   // read before emplace_back — it may
    const glm::vec3 wall_normal = F.normal; // reallocate and dangle F
    faces.emplace_back();
    faces.back().solid = wall_solid;
    faces.back().normal = wall_normal;
    for (const BEdge& e : boundary) {
        uint32_t a = e.a, b = e.b, a2 = dup[e.a], b2 = dup[e.b];
        uint32_t t0 = (uint32_t)tris.size();
        tris.push_back({a, b, b2});
        tris.push_back({a, b2, a2});
        tri_face.push_back(wall_face);
        tri_face.push_back(wall_face);
        tri_material.push_back(wall_mat); // walls inherit the pulled face's look
        tri_material.push_back(wall_mat);
        faces.back().tris.push_back(t0);
        faces.back().tris.push_back(t0 + 1);
    }

    // Walls belong to the same object as the pulled face.
    if (tri_solid.size() < tris.size()) tri_solid.resize(tris.size(), wall_solid);

    // Moving set = every vert the face's tris now reference. (faces[face], not
    // F: the emplace_back above may have reallocated the vector.)
    for (uint32_t t : faces[face].tris) {
        moving.push_back(tris[t].x);
        moving.push_back(tris[t].y);
        moving.push_back(tris[t].z);
    }
    std::sort(moving.begin(), moving.end());
    moving.erase(std::unique(moving.begin(), moving.end()), moving.end());
    return moving;
}

std::vector<uint32_t> EditMesh::duplicate_solids(const std::vector<uint32_t>& solids) {
    std::vector<uint8_t> take(solid_count, 0);
    for (uint32_t s : solids)
        if (s < solid_count) take[s] = 1;

    std::unordered_map<uint32_t, uint32_t> vmap;
    std::vector<uint32_t> new_verts;
    std::vector<glm::uvec3> new_tris;
    std::vector<uint8_t> new_mats; // copies keep their materials
    std::vector<uint32_t> new_solids;
    // Each SOURCE solid gets its own fresh id — copying three objects yields
    // three objects, not one fused blob.
    std::vector<uint32_t> new_id(solid_count, kNone);
    uint32_t next_solid = solid_count;
    for (const Face& f : faces) {
        if (f.solid >= take.size() || !take[f.solid]) continue;
        if (new_id[f.solid] == kNone) new_id[f.solid] = next_solid++;
        for (uint32_t t : f.tris) {
            glm::uvec3 tr = tris[t];
            for (int k = 0; k < 3; ++k) {
                auto it = vmap.find(tr[k]);
                if (it == vmap.end()) {
                    uint32_t nv = (uint32_t)pos.size();
                    pos.push_back(pos[tr[k]]);
                    vmap.emplace(tr[k], nv);
                    new_verts.push_back(nv);
                    tr[k] = nv;
                } else {
                    tr[k] = it->second;
                }
            }
            new_tris.push_back(tr);
            new_mats.push_back(tri_material[t]);
            new_solids.push_back(new_id[f.solid]);
        }
    }
    tris.insert(tris.end(), new_tris.begin(), new_tris.end());
    tri_material.insert(tri_material.end(), new_mats.begin(), new_mats.end());
    tri_solid.insert(tri_solid.end(), new_solids.begin(), new_solids.end());
    return new_verts;
}

namespace {
// Rebuild pos/tris keeping only the tris whose keep flag is set; drops orphans.
// tri_material is filtered in lockstep so it stays sized == tris.
void compact(EditMesh& em, const std::vector<uint8_t>& keep_tri) {
    em.tri_material.resize(em.tris.size(), 0); // guard hand-built meshes
    const bool have_faces = em.tri_face.size() == em.tris.size();
    std::vector<glm::uvec3> kept;
    std::vector<uint8_t> kept_mat;
    std::vector<uint32_t> kept_solid;
    std::vector<uint32_t> kept_face;
    for (size_t t = 0; t < em.tris.size(); ++t)
        if (keep_tri[t]) {
            kept.push_back(em.tris[t]);
            kept_mat.push_back(em.tri_material[t]);
            kept_solid.push_back(em.tri_solid.size() == em.tris.size() ? em.tri_solid[t] : 0);
            if (have_faces) kept_face.push_back(em.tri_face[t]);
        }
    std::vector<uint32_t> vmap(em.pos.size(), EditMesh::kNone);
    std::vector<glm::vec3> np;
    for (auto& tr : kept)
        for (int k = 0; k < 3; ++k) {
            if (vmap[tr[k]] == EditMesh::kNone) {
                vmap[tr[k]] = (uint32_t)np.size();
                np.push_back(em.pos[tr[k]]);
            }
            tr[k] = vmap[tr[k]];
        }
    em.pos = std::move(np);
    em.tris = std::move(kept);
    em.tri_material = std::move(kept_mat);
    em.tri_solid = std::move(kept_solid);
    em.tri_face = have_faces ? std::move(kept_face) : std::vector<uint32_t>{};
}
} // namespace

void EditMesh::delete_faces(const std::vector<uint32_t>& face_ids) {
    std::vector<uint8_t> keep(tris.size(), 1);
    for (uint32_t f : face_ids)
        if (f < faces.size())
            for (uint32_t t : faces[f].tris) keep[t] = 0;
    compact(*this, keep);
}

void EditMesh::delete_solids(const std::vector<uint32_t>& solid_ids) {
    std::vector<uint8_t> kill(solid_count, 0);
    for (uint32_t s : solid_ids)
        if (s < solid_count) kill[s] = 1;
    std::vector<uint8_t> keep(tris.size(), 1);
    for (const Face& f : faces)
        if (f.solid < kill.size() && kill[f.solid])
            for (uint32_t t : f.tris) keep[t] = 0;
    compact(*this, keep);
}

void EditMesh::transform_verts(const std::vector<uint32_t>& verts, const glm::mat4& M) {
    for (uint32_t v : verts)
        if (v < pos.size()) pos[v] = glm::vec3(M * glm::vec4(pos[v], 1.0f));
}

void EditMesh::append(const EditMesh& other) {
    std::vector<uint32_t> face_seeds;
    const bool preserve_faces = tri_face.size() == tris.size() &&
                                other.tri_face.size() == other.tris.size();
    if (preserve_faces) {
        face_seeds = tri_face;
        face_seeds.insert(face_seeds.end(), other.tri_face.begin(), other.tri_face.end());
    }
    const uint32_t vbase = (uint32_t)pos.size();
    const uint32_t sbase = solid_count;
    // The appended document's imported ids move into this table's numbering.
    const std::array<uint8_t, 256> remap = adopt_materials(other.imported_materials);
    pos.insert(pos.end(), other.pos.begin(), other.pos.end());
    for (const glm::uvec3& t : other.tris)
        tris.push_back({t.x + vbase, t.y + vbase, t.z + vbase});
    for (uint8_t m : other.tri_material) tri_material.push_back(remap[m]);
    for (uint32_t s : other.tri_solid) tri_solid.push_back(sbase + s);
    solid_count = sbase + other.solid_count;
    rebuild_topology(30.0f, preserve_faces ? &face_seeds : nullptr);
}

void EditMesh::recompute_bounds() {
    if (pos.empty()) {
        bmin = bmax = glm::vec3(0.0f);
        return;
    }
    glm::vec3 lo{std::numeric_limits<float>::max()};
    glm::vec3 hi{std::numeric_limits<float>::lowest()};
    for (const glm::vec3& p : pos) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    bmin = lo;
    bmax = hi;
}

void EditMesh::set_material_faces(const std::vector<uint32_t>& face_ids, uint8_t m) {
    for (uint32_t f : face_ids)
        if (f < faces.size())
            for (uint32_t t : faces[f].tris) tri_material[t] = m;
}

void EditMesh::set_material_solids(const std::vector<uint32_t>& solid_ids, uint8_t m) {
    std::vector<uint8_t> take(solid_count, 0);
    for (uint32_t s : solid_ids)
        if (s < solid_count) take[s] = 1;
    for (const Face& f : faces)
        if (f.solid < take.size() && take[f.solid])
            for (uint32_t t : f.tris) tri_material[t] = m;
}

std::array<uint8_t, 256> EditMesh::adopt_materials(const std::vector<ImportedMaterial>& other) {
    std::array<uint8_t, 256> remap{};
    for (int id = 0; id < kMaterialCount; ++id) remap[id] = (uint8_t)id;
    // Ids past the other table stay DEFAULT (remap is zero-initialized).
    const size_t n = std::min(other.size(), (size_t)kImportedMaterialMax);
    for (size_t i = 0; i < n; ++i)
        remap[kMaterialCount + i] = intern_imported_material(imported_materials, other[i]);
    return remap;
}

// --------------------------------------------------------------------------
// Imported material table, flat form: "IMT1", u32 count, then per entry
//   u32 name length, name bytes, f32 albedo[3], roughness, metallic, opacity,
//   emission[3], u8 texture state, u32 texture length, texture bytes.
namespace {
constexpr uint32_t kMaxMaterialString = 4096;

void put_u32(std::string& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back((char)((v >> (8 * i)) & 0xffu));
}
void put_f32(std::string& out, float f) {
    uint32_t v = 0;
    std::memcpy(&v, &f, 4);
    put_u32(out, v);
}
void put_str(std::string& out, const std::string& s) {
    const uint32_t n = (uint32_t)std::min<size_t>(s.size(), kMaxMaterialString);
    put_u32(out, n);
    out.append(s.data(), n);
}

struct Reader {
    const unsigned char* p;
    size_t left;
    bool u32(uint32_t* v) {
        if (left < 4) return false;
        *v = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        p += 4;
        left -= 4;
        return true;
    }
    bool f32(float* f) {
        uint32_t v = 0;
        if (!u32(&v)) return false;
        std::memcpy(f, &v, 4);
        return std::isfinite(*f);
    }
    bool str(std::string* s) {
        uint32_t n = 0;
        if (!u32(&n) || n > kMaxMaterialString || n > left) return false;
        s->assign(reinterpret_cast<const char*>(p), n);
        p += n;
        left -= n;
        return true;
    }
};
} // namespace

std::string encode_imported_materials(const std::vector<ImportedMaterial>& table) {
    std::string out = "IMT1";
    const size_t n = std::min(table.size(), (size_t)kImportedMaterialMax);
    put_u32(out, (uint32_t)n);
    for (size_t i = 0; i < n; ++i) {
        const ImportedMaterial& m = table[i];
        put_str(out, m.name);
        for (float f : {m.albedo.x, m.albedo.y, m.albedo.z, m.roughness, m.metallic, m.opacity,
                        m.emission.x, m.emission.y, m.emission.z})
            put_f32(out, f);
        out.push_back((char)m.texture_state);
        put_str(out, m.texture);
    }
    return out;
}

bool decode_imported_materials(const char* data, size_t size,
                               std::vector<ImportedMaterial>* out) {
    if (!data || size < 8 || std::memcmp(data, "IMT1", 4) != 0) return false;
    Reader r{reinterpret_cast<const unsigned char*>(data) + 4, size - 4};
    uint32_t n = 0;
    if (!r.u32(&n) || n > (uint32_t)kImportedMaterialMax) return false;
    std::vector<ImportedMaterial> table(n);
    for (ImportedMaterial& m : table) {
        float f[9];
        if (!r.str(&m.name)) return false;
        for (float& v : f)
            if (!r.f32(&v)) return false;
        if (r.left < 1 || r.p[0] > (unsigned char)ImportedTexture::Missing) return false;
        m.texture_state = (ImportedTexture)r.p[0];
        ++r.p;
        --r.left;
        if (!r.str(&m.texture)) return false;
        m.albedo = glm::clamp(glm::vec3(f[0], f[1], f[2]), 0.0f, 1.0f);
        m.roughness = std::clamp(f[3], 0.0f, 1.0f);
        m.metallic = std::clamp(f[4], 0.0f, 1.0f);
        m.opacity = std::clamp(f[5], 0.0f, 1.0f);
        m.emission = glm::max(glm::vec3(f[6], f[7], f[8]), 0.0f);
    }
    if (r.left != 0) return false; // the block is exactly one table
    *out = std::move(table);
    return true;
}

} // namespace photon
