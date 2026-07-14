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
    int64_t x, y, z;
    bool operator==(const CellKey& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct CellHash {
    size_t operator()(const CellKey& k) const {
        return (size_t)(k.x * 73856093ll ^ k.y * 19349663ll ^ k.z * 83492791ll);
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

EditMesh EditMesh::from_mesh(const Mesh& soup, float rel_weld_eps, float crease_deg) {
    EditMesh em;
    if (soup.empty()) return em;

    const float diag = glm::length(soup.bmax - soup.bmin);
    const float eps = std::max(diag, 1e-6f) * rel_weld_eps;
    const float inv_cell = 1.0f / std::max(eps, 1e-30f);

    std::unordered_map<CellKey, std::vector<uint32_t>, CellHash> grid;
    grid.reserve(soup.verts.size());
    std::vector<uint32_t> remap(soup.verts.size());

    for (size_t i = 0; i < soup.verts.size(); ++i) {
        const glm::vec3 p = soup.verts[i].pos;
        // Probe every cell the epsilon-ball around p can touch (<= 2 per axis).
        const int64_t lo[3] = {(int64_t)std::floor((p.x - eps) * inv_cell),
                               (int64_t)std::floor((p.y - eps) * inv_cell),
                               (int64_t)std::floor((p.z - eps) * inv_cell)};
        const int64_t hi[3] = {(int64_t)std::floor((p.x + eps) * inv_cell),
                               (int64_t)std::floor((p.y + eps) * inv_cell),
                               (int64_t)std::floor((p.z + eps) * inv_cell)};
        uint32_t found = kNone;
        for (int64_t cx = lo[0]; cx <= hi[0] && found == kNone; ++cx)
            for (int64_t cy = lo[1]; cy <= hi[1] && found == kNone; ++cy)
                for (int64_t cz = lo[2]; cz <= hi[2] && found == kNone; ++cz) {
                    auto it = grid.find({cx, cy, cz});
                    if (it == grid.end()) continue;
                    for (uint32_t cand : it->second)
                        if (glm::length(em.pos[cand] - p) <= eps) {
                            found = cand;
                            break;
                        }
                }
        if (found == kNone) {
            found = (uint32_t)em.pos.size();
            em.pos.push_back(p);
            grid[{(int64_t)std::floor(p.x * inv_cell), (int64_t)std::floor(p.y * inv_cell),
                  (int64_t)std::floor(p.z * inv_cell)}]
                .push_back(found);
        }
        remap[i] = found;
    }

    em.tris.reserve(soup.indices.size() / 3);
    for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
        uint32_t a = remap[soup.indices[i]];
        uint32_t b = remap[soup.indices[i + 1]];
        uint32_t c = remap[soup.indices[i + 2]];
        if (a == b || b == c || a == c) continue; // collapsed by welding
        em.tris.push_back({a, b, c});
    }

    em.rebuild_topology(crease_deg);
    return em;
}

void EditMesh::rebuild_topology(float crease_deg, const std::vector<uint32_t>* seed_face_ids) {
    faces.clear();
    edges.clear();
    tri_face.assign(tris.size(), kNone);
    solid_count = 0;
    recompute_bounds();
    if (tris.empty()) return;

    // --- unique edges + triangle adjacency ----------------------------------
    std::unordered_map<EdgeKey, uint32_t, EdgeHash> edge_of;
    edge_of.reserve(tris.size() * 3 / 2);
    // Per-tri: the 3 edge ids (for region growing).
    std::vector<std::array<uint32_t, 3>> tri_edges(tris.size());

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
                if (e.t1 == kNone) e.t1 = t;
                // Non-manifold (3+ tris on an edge): keep first two, still works.
                tri_edges[t][k] = it->second;
            }
        }
    }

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
    if (seed_face_ids && seed_face_ids->size() == tris.size()) {
        // STEP path: face ids come from the B-rep tessellation.
        uint32_t max_id = 0;
        for (uint32_t id : *seed_face_ids) max_id = std::max(max_id, id);
        faces.resize(max_id + 1);
        for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
            tri_face[t] = (*seed_face_ids)[t];
            faces[tri_face[t]].tris.push_back(t);
        }
    } else {
        // Region-grow across smooth edges.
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
                    if (other != kNone && tri_face[other] == kNone) {
                        tri_face[other] = fid;
                        stack.push_back(other);
                    }
                }
            }
        }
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
    }

    // --- solids: connected components over ANY shared edge --------------------
    {
        std::vector<uint32_t> tri_solid(tris.size(), kNone);
        std::vector<uint32_t> stack;
        for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
            if (tri_solid[t] != kNone) continue;
            uint32_t sid = solid_count++;
            stack.push_back(t);
            tri_solid[t] = sid;
            while (!stack.empty()) {
                uint32_t cur = stack.back();
                stack.pop_back();
                for (uint32_t eid : tri_edges[cur]) {
                    const Edge& e = edges[eid];
                    uint32_t other = (e.t0 == cur) ? e.t1 : e.t0;
                    if (other != kNone && tri_solid[other] == kNone) {
                        tri_solid[other] = sid;
                        stack.push_back(other);
                    }
                }
            }
        }
        for (Face& f : faces)
            if (!f.tris.empty()) f.solid = tri_solid[f.tris[0]];
    }
}

Mesh EditMesh::to_render_mesh(std::vector<uint32_t>* out_tri_src) const {
    Mesh m;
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

    for (uint32_t t = 0; t < (uint32_t)tris.size(); ++t) {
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
                m.verts.push_back({pos[v[k]], glm::vec3(0.0f), {200, 200, 205, 255}});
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
    return m;
}

std::vector<glm::vec3> EditMesh::feature_edge_lines() const {
    std::vector<glm::vec3> lines;
    for (const Edge& e : edges)
        if (e.feature) {
            lines.push_back(pos[e.v0]);
            lines.push_back(pos[e.v1]);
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
    for (const Face& f : faces) {
        if (f.solid != solid) continue;
        for (uint32_t t : f.tris) {
            out.push_back(tris[t].x);
            out.push_back(tris[t].y);
            out.push_back(tris[t].z);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

void EditMesh::transform_verts(const std::vector<uint32_t>& verts, const glm::mat4& M) {
    for (uint32_t v : verts)
        if (v < pos.size()) pos[v] = glm::vec3(M * glm::vec4(pos[v], 1.0f));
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

} // namespace photon
