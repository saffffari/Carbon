#include "ray_bvh.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace photon {

void RayBvh::clear() {
    nodes_.clear();
    order_.clear();
    tri_count_ = vert_count_ = 0;
}

void RayBvh::build(const EditMesh& em) {
    clear();
    const uint32_t n = (uint32_t)em.tris.size();
    tri_count_ = em.tris.size();
    vert_count_ = em.pos.size();
    if (n == 0) return;
    std::vector<glm::vec3> lo(n), hi(n), mid(n);
    for (uint32_t t = 0; t < n; ++t) {
        const glm::uvec3& tr = em.tris[t];
        const glm::vec3 &a = em.pos[tr.x], &b = em.pos[tr.y], &c = em.pos[tr.z];
        lo[t] = glm::min(a, glm::min(b, c));
        hi[t] = glm::max(a, glm::max(b, c));
        mid[t] = 0.5f * (lo[t] + hi[t]);
    }
    order_.resize(n);
    for (uint32_t t = 0; t < n; ++t) order_[t] = t;
    nodes_.reserve(2 * (n / 4 + 1));
    struct Range {
        uint32_t begin, end, parent;
        bool right;
    };
    std::vector<Range> todo;
    todo.push_back({0, n, ~0u, false});
    while (!todo.empty()) {
        const Range r = todo.back();
        todo.pop_back();
        const uint32_t me = (uint32_t)nodes_.size();
        nodes_.push_back({});
        if (r.parent != ~0u && r.right) nodes_[r.parent].first = me;
        glm::vec3 blo(std::numeric_limits<float>::max()), bhi(-std::numeric_limits<float>::max());
        glm::vec3 clo = blo, chi = bhi;
        for (uint32_t i = r.begin; i < r.end; ++i) {
            const uint32_t t = order_[i];
            blo = glm::min(blo, lo[t]);
            bhi = glm::max(bhi, hi[t]);
            clo = glm::min(clo, mid[t]);
            chi = glm::max(chi, mid[t]);
        }
        nodes_[me].lo = blo;
        nodes_[me].hi = bhi;
        const uint32_t count = r.end - r.begin;
        const glm::vec3 ext = chi - clo;
        const int axis = ext.x >= ext.y && ext.x >= ext.z ? 0 : (ext.y >= ext.z ? 1 : 2);
        if (count <= 4 || ext[axis] <= 0.0f) {
            nodes_[me].first = r.begin;
            nodes_[me].count = count;
            continue;
        }
        const uint32_t half = r.begin + count / 2;
        std::nth_element(order_.begin() + r.begin, order_.begin() + half, order_.begin() + r.end,
                         [&](uint32_t a, uint32_t b) { return mid[a][axis] < mid[b][axis]; });
        nodes_[me].count = 0;
        // Depth first, left first: the left child is always me + 1; the
        // right child records its index into nodes_[me].first when it is made.
        todo.push_back({half, r.end, me, true});
        todo.push_back({r.begin, half, me, false});
    }
}

bool RayBvh::raycast(const EditMesh& em, const glm::vec3& ro, const glm::vec3& rd, EditMesh::RayHit* out,
                     const std::vector<uint8_t>* skip_solid) const {
    if (nodes_.empty()) return false;
    const glm::vec3 inv(1.0f / (std::fabs(rd.x) > 1e-20f ? rd.x : 1e-20f),
                        1.0f / (std::fabs(rd.y) > 1e-20f ? rd.y : 1e-20f),
                        1.0f / (std::fabs(rd.z) > 1e-20f ? rd.z : 1e-20f));
    const bool skipping = skip_solid && !skip_solid->empty() && em.tri_solid.size() == em.tris.size();
    float best = std::numeric_limits<float>::max();
    uint32_t best_tri = EditMesh::kNone;
    auto box = [&](const Node& nd, float* tnear) {
        const glm::vec3 t0 = (nd.lo - ro) * inv, t1 = (nd.hi - ro) * inv;
        const glm::vec3 a = glm::min(t0, t1), b = glm::max(t0, t1);
        const float tn = std::max(std::max(a.x, a.y), std::max(a.z, 0.0f));
        const float tf = std::min(std::min(b.x, b.y), b.z);
        *tnear = tn;
        return tn <= tf * 1.00001f + 1e-6f && tn < best;
    };
    uint32_t stack[128];
    int sp = 0;
    float tn = 0.0f;
    if (!box(nodes_[0], &tn)) return false;
    stack[sp++] = 0;
    while (sp > 0) {
        const Node& nd = nodes_[stack[--sp]];
        if (nd.count > 0) {
            for (uint32_t i = nd.first; i < nd.first + nd.count; ++i) {
                const uint32_t t = order_[i];
                if (skipping && em.tri_solid[t] < skip_solid->size() && (*skip_solid)[em.tri_solid[t]]) continue;
                const glm::uvec3& tr = em.tris[t];
                const glm::vec3& a = em.pos[tr.x];
                const glm::vec3 e1 = em.pos[tr.y] - a, e2 = em.pos[tr.z] - a;
                const glm::vec3 pv = glm::cross(rd, e2);
                const float det = glm::dot(e1, pv);
                if (std::fabs(det) < 1e-12f) continue;
                const float id = 1.0f / det;
                const glm::vec3 tv = ro - a;
                const float u = glm::dot(tv, pv) * id;
                if (u < -1e-6f || u > 1.0f + 1e-6f) continue;
                const glm::vec3 qv = glm::cross(tv, e1);
                const float v = glm::dot(rd, qv) * id;
                if (v < -1e-6f || u + v > 1.0f + 1e-6f) continue;
                const float tt = glm::dot(e2, qv) * id;
                if (tt > 1e-6f && tt < best) {
                    best = tt;
                    best_tri = t;
                }
            }
            continue;
        }
        const uint32_t l = (uint32_t)(&nd - nodes_.data()) + 1, r = nd.first;
        float tl = 0.0f, tr = 0.0f;
        const bool hl = box(nodes_[l], &tl), hr = box(nodes_[r], &tr);
        if (sp > 124) { // pathological depth: fall back to visiting both
            if (hl) stack[sp++] = l;
            if (hr) stack[sp++] = r;
            continue;
        }
        if (hl && hr) { // nearer child on top
            if (tl <= tr) {
                stack[sp++] = r;
                stack[sp++] = l;
            } else {
                stack[sp++] = l;
                stack[sp++] = r;
            }
        } else if (hl) {
            stack[sp++] = l;
        } else if (hr) {
            stack[sp++] = r;
        }
    }
    if (best_tri == EditMesh::kNone) return false;
    if (out) {
        out->tri = best_tri;
        out->t = best;
        out->point = ro + rd * best;
    }
    return true;
}

} // namespace photon
