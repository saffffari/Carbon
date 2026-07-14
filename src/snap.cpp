#include "snap.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace photon {

namespace {

// World -> screen px. Returns false when behind the eye.
bool project(const glm::mat4& vp, const glm::vec2& viewport, const glm::vec3& p,
             glm::vec2* out) {
    glm::vec4 c = vp * glm::vec4(p, 1.0f);
    if (c.w <= 1e-6f) return false;
    glm::vec3 ndc = glm::vec3(c) / c.w;
    // Negative-height viewport: NDC +Y is screen-up, row 0 is the top.
    out->x = (ndc.x * 0.5f + 0.5f) * viewport.x;
    out->y = (0.5f - ndc.y * 0.5f) * viewport.y;
    return true;
}

} // namespace

void SnapEngine::rebuild(const EditMesh& em) {
    cands_.clear();
    feat_edges_.clear();
    if (em.empty()) return;

    for (uint32_t v : em.feature_verts())
        cands_.push_back({em.pos[v], SnapType::End, v, EditMesh::kNone});

    for (const EditMesh::Edge& e : em.edges)
        if (e.feature) {
            cands_.push_back(
                {0.5f * (em.pos[e.v0] + em.pos[e.v1]), SnapType::Mid, e.v0, e.v1});
            feat_edges_.emplace_back(e.v0, e.v1);
        }

    for (const EditMesh::Face& f : em.faces)
        if (f.planar && !f.tris.empty()) {
            // Anchor the centroid's skip-check to any face vert.
            uint32_t v = em.tris[f.tris[0]].x;
            cands_.push_back({f.center, SnapType::Cen, v, EditMesh::kNone});
        }
}

SnapHit SnapEngine::query(const EditMesh& em, const glm::vec2& cursor, const glm::mat4& vp,
                          const glm::vec2& viewport, const glm::vec3& ray_origin,
                          const glm::vec3& ray_dir, float tol_px, float fallback_plane_z,
                          const std::vector<uint8_t>* moving) const {
    SnapHit hit;
    auto is_moving = [&](uint32_t v) {
        return moving && v != EditMesh::kNone && v < moving->size() && (*moving)[v];
    };

    // --- tier 1..3: point candidates, priority-ordered -------------------------
    // One pass gathers the best per type; then priority picks among those within
    // tolerance. (END slightly extends its reach: corners are what you want most.)
    float best_d[4] = {1e9f, 1e9f, 1e9f, 1e9f}; // index by SnapType End/Mid/Cen
    glm::vec3 best_p[4]{};
    glm::vec2 best_px[4]{};
    for (const Cand& c : cands_) {
        if (is_moving(c.v0) || is_moving(c.v1)) continue;
        glm::vec2 px;
        if (!project(vp, viewport, c.p, &px)) continue;
        float d = glm::length(px - cursor);
        int slot = (c.t == SnapType::End) ? 0 : (c.t == SnapType::Mid) ? 1 : 2;
        if (d < best_d[slot]) {
            best_d[slot] = d;
            best_p[slot] = c.p;
            best_px[slot] = px;
        }
    }
    const float end_tol = tol_px * 1.25f; // corners get a little extra gravity
    if (best_d[0] <= end_tol) {
        hit = {SnapType::End, best_p[0], best_px[0]};
        return hit;
    }
    if (best_d[1] <= tol_px) {
        hit = {SnapType::Mid, best_p[1], best_px[1]};
        return hit;
    }
    if (best_d[2] <= tol_px) {
        hit = {SnapType::Cen, best_p[2], best_px[2]};
        return hit;
    }

    // --- tier 4: on-edge (closest point on a feature edge, in screen space) ----
    {
        float best = tol_px;
        for (const auto& [a, b] : feat_edges_) {
            if (is_moving(a) || is_moving(b)) continue;
            glm::vec2 pa, pb;
            if (!project(vp, viewport, em.pos[a], &pa)) continue;
            if (!project(vp, viewport, em.pos[b], &pb)) continue;
            glm::vec2 ab = pb - pa;
            float len2 = glm::dot(ab, ab);
            if (len2 < 1e-6f) continue;
            float t = std::clamp(glm::dot(cursor - pa, ab) / len2, 0.0f, 1.0f);
            float d = glm::length(pa + ab * t - cursor);
            if (d < best) {
                best = d;
                // Same parameter on the 3D segment (good enough at snap scale).
                hit.type = SnapType::OnEdge;
                hit.point = glm::mix(em.pos[a], em.pos[b], t);
                hit.px = pa + ab * t;
            }
        }
        if (hit.valid()) return hit;
    }

    // --- tier 5: on-face (raycast) ----------------------------------------------
    {
        EditMesh::RayHit rh;
        if (em.raycast(ray_origin, ray_dir, &rh)) {
            // Skip if the hit face is being dragged.
            bool skip = false;
            if (moving) {
                const glm::uvec3& tr = em.tris[rh.tri];
                skip = is_moving(tr.x) && is_moving(tr.y) && is_moving(tr.z);
            }
            if (!skip) {
                glm::vec2 px;
                project(vp, viewport, rh.point, &px);
                return {SnapType::OnFace, rh.point, px};
            }
        }
    }

    // --- tier 6: construction plane (z = fallback height) -----------------------
    if (std::fabs(ray_dir.z) > 1e-6f) {
        float t = (fallback_plane_z - ray_origin.z) / ray_dir.z;
        if (t > 0.0f) {
            glm::vec3 p = ray_origin + ray_dir * t;
            glm::vec2 px;
            project(vp, viewport, p, &px);
            return {SnapType::Plane, p, px};
        }
    }
    return hit; // None
}

} // namespace photon
