#include "sketch_snap.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace photon {
namespace {
double cross2(glm::dvec2 a, glm::dvec2 b) { return a.x * b.y - a.y * b.x; }
bool finite(glm::dvec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }
}

bool sketch_segment_intersection(const glm::dvec2& a, const glm::dvec2& b,
                                 const glm::dvec2& c, const glm::dvec2& d,
                                 glm::dvec2* result) {
    if (!result || !finite(a) || !finite(b) || !finite(c) || !finite(d)) return false;
    const auto r = b - a, s = d - c;
    const double scale = glm::length(r) * glm::length(s);
    const double det = cross2(r, s);
    if (!std::isfinite(scale) || scale <= 0.0 || std::abs(det) <= scale * 1e-12) return false;
    const double t = cross2(c - a, s) / det;
    const double u = cross2(c - a, r) / det;
    constexpr double eps = 1e-10;
    if (t < -eps || t > 1.0 + eps || u < -eps || u > 1.0 + eps) return false;
    *result = a + std::clamp(t, 0.0, 1.0) * r;
    return finite(*result);
}

glm::dvec2 sketch_orthogonal(const glm::dvec2& anchor, const glm::dvec2& cursor) {
    const auto d = cursor - anchor;
    return std::abs(d.x) >= std::abs(d.y) ? glm::dvec2(cursor.x, anchor.y)
                                         : glm::dvec2(anchor.x, cursor.y);
}

bool sketch_point_at_length(const glm::dvec2& anchor, const glm::dvec2& cursor,
                            double length, glm::dvec2* result) {
    if (!result || !finite(anchor) || !finite(cursor) || !std::isfinite(length) || length <= 0.0)
        return false;
    const auto d = cursor - anchor;
    const double n = glm::length(d);
    if (!std::isfinite(n) || n <= 0.0) return false;
    *result = anchor + d * (length / n);
    return finite(*result);
}

SketchSnapHit query_sketch_snap(std::span<const SketchPathView> paths,
                               const glm::dmat4& plane_to_world,
                               const glm::mat4& view_projection,
                               const glm::vec2& viewport, const glm::vec2& cursor,
                               float tolerance_px) {
    SketchSnapHit best;
    if (!std::isfinite(tolerance_px) || tolerance_px <= 0.0f ||
        viewport.x <= 0.0f || viewport.y <= 0.0f) return best;
    const glm::dmat4 vp = glm::dmat4(view_projection) * plane_to_world;
    auto project = [&](const glm::dvec2& p, glm::vec2* px, double* clip_w = nullptr) {
        if (!finite(p)) return false;
        const auto c = vp * glm::dvec4(p, 0.0, 1.0);
        if (!std::isfinite(c.w) || c.w <= 1e-12) return false;
        *px = glm::vec2((c.x / c.w * 0.5 + 0.5) * viewport.x,
                        (0.5 - c.y / c.w * 0.5) * viewport.y);
        if (clip_w) *clip_w = c.w;
        return std::isfinite(px->x) && std::isfinite(px->y);
    };
    auto priority = [](SnapType t) {
        return t == SnapType::End ? 0 : t == SnapType::Intersection ? 1 :
               t == SnapType::Mid ? 2 : 3;
    };
    float best_dist = std::numeric_limits<float>::infinity();
    auto offer = [&](glm::dvec2 p, SnapType type) {
        glm::vec2 px;
        if (!project(p, &px)) return;
        const float dist = glm::length(px - cursor);
        if (dist > tolerance_px) return;
        if (!best.valid() || priority(type) < priority(best.type) ||
            (priority(type) == priority(best.type) && dist < best_dist)) {
            best = {type, p, px};
            best_dist = dist;
        }
    };
    struct Segment { glm::dvec2 a, b; float distance; };
    std::vector<Segment> nearby;
    for (const auto& path : paths) {
        const size_t n = path.points.size();
        for (const auto& p : path.points) offer(p, SnapType::End);
        if (n < 2) continue;
        for (size_t i = 0; i < n - 1 + size_t(path.closed); ++i) {
            const auto a = path.points[i], b = path.points[(i + 1) % n];
            offer((a + b) * 0.5, SnapType::Mid);
            glm::vec2 pa, pb;
            double wa, wb;
            if (!project(a, &pa, &wa) || !project(b, &pb, &wb)) continue;
            const auto ab = pb - pa;
            const float l2 = glm::dot(ab, ab);
            if (l2 <= 1e-12f) continue;
            const float screen_t = std::clamp(glm::dot(cursor - pa, ab) / l2, 0.0f, 1.0f);
            const float distance = glm::length(pa + ab * screen_t - cursor);
            if (distance > tolerance_px) continue;
            const double t = screen_t * wa / ((1.0 - screen_t) * wb + screen_t * wa);
            offer(a + (b - a) * t, SnapType::OnEdge);
            nearby.push_back({a, b, distance});
        }
    }
    // Only nearby segments can intersect inside the pick circle. Bound the
    // local pair pass when many dense curves overlap at one screen pixel.
    constexpr size_t max_nearby = 64;
    if (nearby.size() > max_nearby) {
        std::stable_sort(nearby.begin(), nearby.end(), [](const auto& a, const auto& b) {
            return a.distance < b.distance;
        });
        nearby.resize(max_nearby);
    }
    for (size_t i = 0; i < nearby.size(); ++i)
        for (size_t j = i + 1; j < nearby.size(); ++j) {
            glm::dvec2 p;
            if (sketch_segment_intersection(nearby[i].a, nearby[i].b,
                                            nearby[j].a, nearby[j].b, &p))
                offer(p, SnapType::Intersection);
        }
    return best;
}

} // namespace photon
