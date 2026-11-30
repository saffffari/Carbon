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

// Closest point of the line a + t d to the ray o + s r (s >= 0). False when
// they are parallel or the point would be behind the eye.
bool line_near_ray(const glm::vec3& a, const glm::vec3& d, const glm::vec3& o, const glm::vec3& r,
                   glm::vec3* out) {
    const glm::vec3 w = a - o;
    const float A = glm::dot(d, d), B = glm::dot(d, r), C = glm::dot(r, r);
    const float D = glm::dot(d, w), E = glm::dot(r, w);
    const float den = A * C - B * B;
    if (std::fabs(den) <= 1e-9f * A * C) return false;
    const float s = (A * E - B * D) / den;
    if (s <= 0.0f) return false;
    const float t = (B * E - C * D) / den;
    *out = a + d * t;
    return true;
}

// Where two lines meet, if they do (closest points within eps).
bool lines_meet(const glm::vec3& a, const glm::vec3& d, const glm::vec3& b, const glm::vec3& e,
                float eps, glm::vec3* out) {
    const glm::vec3 w = a - b;
    const float A = glm::dot(d, d), B = glm::dot(d, e), C = glm::dot(e, e);
    const float D = glm::dot(d, w), E = glm::dot(e, w);
    const float den = A * C - B * B;
    if (std::fabs(den) <= 1e-6f * A * C) return false; // parallel
    const float t = (B * E - C * D) / den, u = (A * E - B * D) / den;
    const glm::vec3 p = a + d * t, q = b + e * u;
    if (glm::length(p - q) > eps) return false;
    *out = 0.5f * (p + q);
    return true;
}

} // namespace

void SnapEngine::rebuild(const EditMesh& em, const std::vector<ExactSnapPoint>* exact) {
    cands_.clear();
    feat_edges_.clear();
    if (em.empty()) return;

    std::vector<uint32_t> vertex_solid(em.pos.size(), EditMesh::kNone);
    std::vector<uint32_t> solid_vertex(em.solid_count, EditMesh::kNone);
    for (std::size_t t = 0; t < em.tris.size(); ++t)
        for (uint32_t v : {em.tris[t].x, em.tris[t].y, em.tris[t].z}) {
            if (v < vertex_solid.size() && vertex_solid[v] == EditMesh::kNone)
                vertex_solid[v] = em.tri_solid[t];
            const uint32_t s = em.tri_solid[t];
            if (s < solid_vertex.size() && solid_vertex[s] == EditMesh::kNone) solid_vertex[s] = v;
        }

    if (exact) {
        // B-rep points. Each rides on a vertex of its body, so a body under a
        // live drag does not snap to itself.
        for (const ExactSnapPoint& p : *exact) {
            const uint32_t v = p.solid < solid_vertex.size() ? solid_vertex[p.solid] : EditMesh::kNone;
            cands_.push_back({p.p, p.type, v, EditMesh::kNone, p.solid});
        }
    } else {
        for (uint32_t v : em.feature_verts())
            cands_.push_back({em.pos[v], SnapType::End, v, EditMesh::kNone, vertex_solid[v]});
        for (const EditMesh::Edge& e : em.edges)
            if (e.feature)
                cands_.push_back(
                    {0.5f * (em.pos[e.v0] + em.pos[e.v1]), SnapType::Mid, e.v0, e.v1, vertex_solid[e.v0]});
        for (const EditMesh::Face& f : em.faces)
            if (f.planar && !f.tris.empty()) {
                // Anchor the centroid's skip-check to any face vert.
                uint32_t v = em.tris[f.tris[0]].x;
                cands_.push_back({f.center, SnapType::Cen, v, EditMesh::kNone, f.solid});
            }
    }
    for (const EditMesh::Edge& e : em.edges)
        if (e.feature) feat_edges_.push_back({e.v0, e.v1, vertex_solid[e.v0]});
}

float SnapEngine::grid_pitch(const SnapContext& ctx, const glm::mat4& vp, const glm::vec2& viewport,
                             const glm::vec3& p, float* spacing_px) {
    glm::vec2 a, bx, by;
    const float base = std::max(ctx.grid_base, 1e-6f);
    if (spacing_px) *spacing_px = 0.0f;
    if (!project(vp, viewport, p, &a) || !project(vp, viewport, p + ctx.x * base, &bx) ||
        !project(vp, viewport, p + ctx.y * base, &by))
        return base;
    const float px = std::min(glm::length(bx - a), glm::length(by - a)); // the foreshortened way
    if (px <= 1e-6f) return base * 1e6f;
    // The finest decade of the drawn grid at least grid_cell_px apart: what
    // you see is what you snap to.
    const float k = std::clamp(std::ceil(std::log10(ctx.grid_cell_px / px)), -6.0f, 8.0f);
    const float f = std::pow(10.0f, k);
    if (spacing_px) *spacing_px = px * f;
    return base * f;
}

SnapHit SnapEngine::query(const EditMesh& em, const glm::vec2& cursor, const glm::mat4& vp,
                          const glm::vec2& viewport, const glm::vec3& ray_origin,
                          const glm::vec3& ray_dir, const SnapContext& ctx, float tol_px,
                          const std::vector<uint8_t>* moving) const {
    SnapHit hit;
    auto is_moving = [&](uint32_t v) {
        return moving && v != EditMesh::kNone && v < moving->size() && (*moving)[v];
    };

    // --- points on the bodies, priority-ordered --------------------------------
    // One pass gathers the best per type; then priority picks among those within
    // tolerance. (END slightly extends its reach: corners are what you want most.)
    if (ctx.objects) {
        constexpr SnapType order[4] = {SnapType::End, SnapType::Mid, SnapType::Cen, SnapType::Quad};
        float best_d[4] = {1e9f, 1e9f, 1e9f, 1e9f};
        glm::vec3 best_p[4]{};
        glm::vec2 best_px[4]{};
        uint32_t best_solid[4] = {EditMesh::kNone, EditMesh::kNone, EditMesh::kNone, EditMesh::kNone};
        for (const Cand& c : cands_) {
            if (is_moving(c.v0) || is_moving(c.v1)) continue;
            const int slot = c.t == SnapType::End ? 0 : c.t == SnapType::Mid ? 1 : c.t == SnapType::Cen ? 2 : 3;
            glm::vec2 px;
            if (!project(vp, viewport, c.p, &px)) continue;
            const float d = glm::length(px - cursor);
            if (d < best_d[slot]) {
                best_d[slot] = d;
                best_p[slot] = c.p;
                best_px[slot] = px;
                best_solid[slot] = c.solid;
            }
        }
        for (int i = 0; i < 4; ++i)
            if (best_d[i] <= (i == 0 ? tol_px * 1.25f : tol_px)) {
                hit.type = order[i];
                hit.point = best_p[i];
                hit.px = best_px[i];
                hit.solid = best_solid[i];
                return hit;
            }
    }

    // --- tracking lines through the anchors -------------------------------------
    // Along the construction frame's x, y and normal from every anchor: a point
    // in line with the last pick, or with a point the cursor rested on, wins
    // over a bare face or the grid. Where two such lines cross wins over one.
    if (ctx.objects && !ctx.anchors.empty()) {
        struct Near {
            glm::vec3 p;
            glm::vec2 px;
            float d;
            int anchor, axis;
        };
        Near lines[24];
        int n_lines = 0;
        const glm::vec3 axes[3] = {ctx.x, ctx.y, ctx.n};
        const int n_anchors = std::min<int>((int)ctx.anchors.size(), 8);
        for (int a = 0; a < n_anchors; ++a)
            for (int k = 0; k < 3; ++k) {
                glm::vec3 p;
                glm::vec2 px;
                if (!line_near_ray(ctx.anchors[a], axes[k], ray_origin, ray_dir, &p)) continue;
                if (!project(vp, viewport, p, &px)) continue;
                const float d = glm::length(px - cursor);
                if (d < tol_px * 1.5f && n_lines < 24) lines[n_lines++] = {p, px, d, a, k};
            }
        // Two lines that cross near the cursor.
        float best_int = tol_px;
        for (int i = 0; i < n_lines; ++i)
            for (int j = i + 1; j < n_lines; ++j) {
                if (lines[i].anchor == lines[j].anchor) continue; // same anchor: they meet at it
                const glm::vec3 a = ctx.anchors[lines[i].anchor], b = ctx.anchors[lines[j].anchor];
                const float eps = 1e-4f * std::max({1.0f, glm::length(a), glm::length(b)});
                glm::vec3 p;
                glm::vec2 px;
                if (!lines_meet(a, axes[lines[i].axis], b, axes[lines[j].axis], eps, &p)) continue;
                if (!project(vp, viewport, p, &px)) continue;
                const float d = glm::length(px - cursor);
                if (d < best_int) {
                    best_int = d;
                    hit = {};
                    hit.type = SnapType::Intersection;
                    hit.point = p;
                    hit.px = px;
                    hit.from = a;
                    hit.axis = lines[i].axis;
                    hit.from2 = b;
                    hit.axis2 = lines[j].axis;
                }
            }
        if (hit.valid()) return hit;
        int best = -1;
        for (int i = 0; i < n_lines; ++i)
            if (lines[i].d <= tol_px * 0.8f && (best < 0 || lines[i].d < lines[best].d)) best = i;
        if (best >= 0) {
            hit.type = SnapType::Track;
            hit.point = lines[best].p;
            hit.px = lines[best].px;
            hit.from = ctx.anchors[lines[best].anchor];
            hit.axis = lines[best].axis;
            if (ctx.grid) {
                // Near a whole grid step along the line, land on it: a tracked
                // distance reads 30.000, not 29.440. Free in between.
                const glm::vec3 d = axes[hit.axis];
                const float pitch = grid_pitch(ctx, vp, viewport, hit.point);
                const float along = std::round(glm::dot(hit.point - hit.from, d) / pitch) * pitch;
                glm::vec2 px;
                if (project(vp, viewport, hit.from + d * along, &px) &&
                    glm::length(px - hit.px) <= ctx.grid_snap_px) { // the step is near the pointer
                    hit.point = hit.from + d * along;
                    hit.px = px;
                }
            }
            return hit;
        }
    }

    // --- on-edge (closest point on a feature edge, in screen space) ------------
    if (ctx.objects && ctx.edges) {
        float best = tol_px;
        for (const EdgeCand& edge : feat_edges_) {
            const uint32_t a = edge.v0, b = edge.v1;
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
                // Screen-space interpolation is projective. Correct by clip W
                // so the picked 3D point reprojects to the glyph under perspective.
                const float wa = (vp * glm::vec4(em.pos[a], 1.0f)).w;
                const float wb = (vp * glm::vec4(em.pos[b], 1.0f)).w;
                const float world_t = t * wa / ((1.0f - t) * wb + t * wa);
                hit.type = SnapType::OnEdge;
                hit.point = glm::mix(em.pos[a], em.pos[b], world_t);
                hit.px = pa + ab * t;
                hit.solid = edge.solid;
            }
        }
        if (hit.valid()) return hit;
    }

    // --- on-face (raycast) ----------------------------------------------------------
    {
        EditMesh::RayHit rh;
        if (ctx.bvh && ctx.bvh->built_for(em) ? ctx.bvh->raycast(em, ray_origin, ray_dir, &rh)
                                               : em.raycast(ray_origin, ray_dir, &rh)) {
            // Skip if the hit face is being dragged.
            bool skip = false;
            if (moving) {
                const glm::uvec3& tr = em.tris[rh.tri];
                skip = is_moving(tr.x) && is_moving(tr.y) && is_moving(tr.z);
            }
            if (!skip) {
                glm::vec2 px;
                project(vp, viewport, rh.point, &px);
                return {SnapType::OnFace, rh.point, px, em.tri_solid[rh.tri]};
            }
        }
    }

    // --- the construction plane, on its grid ---------------------------------------
    const float den = glm::dot(ray_dir, ctx.n);
    if (std::fabs(den) > 1e-6f) {
        const float t = glm::dot(ctx.origin - ray_origin, ctx.n) / den;
        if (t > 0.0f) {
            glm::vec3 p = ray_origin + ray_dir * t;
            SnapType type = SnapType::Plane;
            if (ctx.grid) {
                // Per axis, like the grid shader draws it: along a foreshortened
                // axis the coarser decade is what shows, and what snaps.
                const float base = std::max(ctx.grid_base, 1e-6f);
                glm::vec2 a0, ax, ay;
                float pu = base, pv = base, su = 0.0f, sv = 0.0f;
                if (project(vp, viewport, p, &a0) && project(vp, viewport, p + ctx.x * base, &ax) &&
                    project(vp, viewport, p + ctx.y * base, &ay)) {
                    auto decade = [&](float px, float* pitch, float* spacing) {
                        if (px <= 1e-6f) {
                            *pitch = base * 1e6f;
                            return;
                        }
                        const float f = std::pow(10.0f, std::clamp(std::ceil(std::log10(ctx.grid_cell_px / px)), -6.0f, 8.0f));
                        *pitch = base * f;
                        *spacing = px * f;
                    };
                    decade(glm::length(ax - a0), &pu, &su);
                    decade(glm::length(ay - a0), &pv, &sv);
                }
                const glm::vec3 l = p - ctx.origin;
                const float u = std::round(glm::dot(l, ctx.x) / pu) * pu;
                const float v = std::round(glm::dot(l, ctx.y) / pv) * pv;
                const glm::vec3 g = ctx.origin + ctx.x * u + ctx.y * v;
                // Soft: a third of a cell around each grid point (at most
                // grid_snap_px), free in between, so a dense grid never feels
                // like a magnet and a sparse one never misses.
                const float reach = std::min(ctx.grid_snap_px, 0.34f * std::min(su, sv));
                glm::vec2 gpx;
                if (project(vp, viewport, g, &gpx) && glm::length(gpx - cursor) <= reach) {
                    p = g;
                    type = SnapType::Grid;
                }
            }
            glm::vec2 px;
            if (project(vp, viewport, p, &px)) return {type, p, px};
        }
    }
    return hit; // None
}

} // namespace photon
