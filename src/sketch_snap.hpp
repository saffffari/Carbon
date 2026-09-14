#pragma once

#include "snap.hpp"

#include <span>

namespace photon {

// A reference path is open unless its last vertex explicitly repeats its first.
// It carries no manufacturing profile semantics and is never sent to a kernel.
struct SketchPathView {
    std::span<const glm::dvec2> points;
    bool closed = false;
};

struct SketchSnapHit {
    SnapType type = SnapType::None;
    glm::dvec2 point{}; // exact plane-local point, not a round trip through floats
    glm::vec2 px{};
    bool valid() const { return type != SnapType::None; }
};

SketchSnapHit query_sketch_snap(std::span<const SketchPathView> paths,
                               const glm::dmat4& plane_to_world,
                               const glm::mat4& view_projection,
                               const glm::vec2& viewport, const glm::vec2& cursor,
                               float tolerance_px = 12.0f);

// Finite segment intersection only. Parallel/collinear overlaps are deliberately
// not a unique intersection; existing endpoints provide their usable targets.
bool sketch_segment_intersection(const glm::dvec2& a, const glm::dvec2& b,
                                 const glm::dvec2& c, const glm::dvec2& d,
                                 glm::dvec2* result);

glm::dvec2 sketch_orthogonal(const glm::dvec2& anchor, const glm::dvec2& cursor);
bool sketch_point_at_length(const glm::dvec2& anchor, const glm::dvec2& cursor,
                            double length, glm::dvec2* result);

} // namespace photon
