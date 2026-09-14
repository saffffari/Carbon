#include "validate.hpp"

#include "../edit_mesh.hpp"

#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <vector>

namespace photon::geom {

namespace {

bool finite3(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

} // namespace

SolidValidation validate_solids(const EditMesh& em,
                                const std::vector<uint8_t>* only_solids) {
    SolidValidation v;
    char buf[160];
    auto counted = [&](uint32_t solid) {
        return !only_solids || (solid < only_solids->size() && (*only_solids)[solid]);
    };

    if (em.tris.empty() || em.pos.empty()) {
        v.detail = "empty mesh";
        return v;
    }
    if (em.tri_material.size() != em.tris.size() ||
        em.tri_solid.size() != em.tris.size()) {
        v.detail = "bookkeeping arrays out of sync with tris";
        return v;
    }

    // Finite values + bounds for the degeneracy tolerance.
    glm::vec3 lo(std::numeric_limits<float>::max());
    glm::vec3 hi(std::numeric_limits<float>::lowest());
    for (const glm::vec3& p : em.pos) {
        if (!finite3(p)) {
            ++v.nonfinite_values;
            continue;
        }
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    if (v.nonfinite_values) {
        std::snprintf(buf, sizeof buf, "%u non-finite vertex values", v.nonfinite_values);
        v.detail = buf;
        return v;
    }
    const double diag = glm::length(glm::dvec3(hi) - glm::dvec3(lo));
    // Explicit scale-aware tolerance (GEOMETRY.md numeric rules): a triangle
    // is degenerate when its area collapses relative to the model scale.
    const double area_tol = std::max(diag * diag * 1e-14, 1e-30);

    uint32_t max_solid = 0;
    for (uint32_t s : em.tri_solid)
        if (s != EditMesh::kNone) max_solid = std::max(max_solid, s);
    std::vector<double> volume6(max_solid + 1, 0.0); // 6x signed volume per body
    std::vector<uint32_t> body_tris(max_solid + 1, 0);

    // Oriented edge matching per body: every directed edge needs exactly one
    // opposite mate inside the same body (closed 2-manifold + consistent
    // winding in one check). Key = (solid, directed edge).
    struct KeyHash {
        size_t operator()(const std::array<uint64_t, 2>& k) const {
            return std::hash<uint64_t>()(k[0] * 0x9e3779b97f4a7c15ull ^ k[1]);
        }
    };
    std::unordered_map<std::array<uint64_t, 2>, int64_t, KeyHash> edge_balance;
    edge_balance.reserve(em.tris.size() * 3);

    for (uint32_t t = 0; t < (uint32_t)em.tris.size(); ++t) {
        const glm::uvec3& tr = em.tris[t];
        const uint32_t s = em.tri_solid[t];
        if (tr.x >= em.pos.size() || tr.y >= em.pos.size() || tr.z >= em.pos.size()) {
            v.detail = "triangle index out of range";
            return v;
        }
        if (!counted(s)) continue;
        const glm::dvec3 a(em.pos[tr.x]), b(em.pos[tr.y]), c(em.pos[tr.z]);
        if (0.5 * glm::length(glm::cross(b - a, c - a)) <= area_tol) ++v.degenerate_tris;

        volume6[s] += glm::dot(a, glm::cross(b, c));
        ++body_tris[s];

        const uint32_t vv[3] = {tr.x, tr.y, tr.z};
        for (int k = 0; k < 3; ++k) {
            const uint64_t e0 = vv[k], e1 = vv[(k + 1) % 3];
            // A directed edge cancels its opposite; leftovers are defects.
            ++edge_balance[{(uint64_t)s, (e0 << 32) | e1}];
        }
    }

    // Counts are per DIRECTED edge: an unmated one is open (hole or winding
    // flip); a repeated one (or one whose mate repeats) is non-manifold.
    for (const auto& [key, count] : edge_balance) {
        const uint64_t rev = ((key[1] & 0xffffffffull) << 32) | (key[1] >> 32);
        auto it = edge_balance.find({key[0], rev});
        const int64_t mate = (it == edge_balance.end()) ? 0 : it->second;
        if (count > 1 || mate > 1)
            ++v.nonmanifold_edges;
        else if (mate == 0)
            ++v.open_edges;
    }

    for (uint32_t s = 0; s <= max_solid; ++s) {
        if (!body_tris[s]) continue;
        ++v.bodies;
        if (volume6[s] <= 0.0) ++v.negative_volume_bodies;
    }

    if (v.bodies == 0) {
        v.detail = "no non-empty bodies";
        return v;
    }
    if (v.degenerate_tris) {
        std::snprintf(buf, sizeof buf, "%u degenerate triangles", v.degenerate_tris);
        v.detail = buf;
        return v;
    }
    if (v.open_edges || v.nonmanifold_edges) {
        std::snprintf(buf, sizeof buf, "%u open / %u non-manifold edges",
                      v.open_edges, v.nonmanifold_edges);
        v.detail = buf;
        return v;
    }
    if (v.negative_volume_bodies) {
        std::snprintf(buf, sizeof buf, "%u bodies with non-positive volume",
                      v.negative_volume_bodies);
        v.detail = buf;
        return v;
    }
    v.ok = true;
    return v;
}

} // namespace photon::geom
