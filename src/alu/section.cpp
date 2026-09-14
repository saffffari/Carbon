#include "section.hpp"

#include <algorithm>
#include <cmath>

namespace photon::alu {

namespace {

constexpr double kEps = 1e-9;
constexpr double kMarginMM = 0.5; // clearance between features on a face

// Append p unless it duplicates the current tail (arc endpoints meet side
// endpoints exactly; zero-length segments would only feed the validator noise).
void push(std::vector<glm::dvec2>* loop, const glm::dvec2& p) {
    if (!loop->empty()) {
        const glm::dvec2 d = loop->back() - p;
        if (std::abs(d.x) < kEps && std::abs(d.y) < kEps) return;
    }
    loop->push_back(p);
}

int quarter_arc_segments(double radius) {
    return std::max(3, geom::circle_segments(radius) / 4);
}

// One straight side of the outline, walked CCW from `a` toward `b`, with
// T-slot notches at walk positions `centers` (sorted ascending).
bool emit_side(std::vector<glm::dvec2>* loop, const glm::dvec2& a, const glm::dvec2& b,
               const glm::dvec2& outward, const AluProfileSpec& s,
               const std::vector<double>& centers) {
    const glm::dvec2 walk = b - a;
    const double len = glm::length(walk);
    if (len < kEps) return false;
    const glm::dvec2 d = walk / len;
    const double s2 = s.slot_mm * 0.5;
    const double c2 = s.cavity_w_mm * 0.5;
    const double tt = s.throat_mm;
    const double cd = s.cavity_d_mm;
    if (s2 <= 0.0 || c2 <= s2 || tt <= 0.0 || cd <= 0.0) return false;

    push(loop, a);
    double prev_end = 0.0;
    for (double uc : centers) {
        if (uc - c2 < prev_end + kMarginMM || uc + c2 > len - kMarginMM)
            return false; // slot leaves the face or collides with its neighbor
        const auto at = [&](double u, double depth) { return a + d * u - outward * depth; };
        push(loop, at(uc - s2, 0.0));
        push(loop, at(uc - s2, tt));
        push(loop, at(uc - c2, tt));
        push(loop, at(uc - c2, tt + cd));
        push(loop, at(uc + c2, tt + cd));
        push(loop, at(uc + c2, tt));
        push(loop, at(uc + s2, tt));
        push(loop, at(uc + s2, 0.0));
        prev_end = uc + c2;
    }
    push(loop, b);
    return true;
}

void emit_corner(std::vector<glm::dvec2>* loop, const glm::dvec2& center, double r,
                 double a0_deg, double a1_deg) {
    const double d2r = 3.14159265358979323846 / 180.0;
    const auto pts = geom::arc_points(center, r, a0_deg * d2r, a1_deg * d2r,
                                      quarter_arc_segments(r));
    for (const glm::dvec2& p : pts) push(loop, p);
}

} // namespace

geom::Profile make_section(const AluProfileSpec& s) {
    geom::Profile out;
    const double w2 = s.w_mm * 0.5, h2 = s.h_mm * 0.5, r = s.corner_r_mm;
    if (w2 <= 0.0 || h2 <= 0.0 || r < 0.0 || r >= std::min(w2, h2)) return out;
    if (s.throat_mm + s.cavity_d_mm >= std::min(w2, h2)) return out; // slots meet in the middle

    // Slot centers become walk-parameter positions per side (sorted ascending).
    // Sides walk CCW: top +x → -x, left +y → -y, bottom -x → +x, right -y → +y.
    const auto walk_pos = [](const std::vector<double>& centers, bool reversed,
                             double offset) {
        std::vector<double> u;
        u.reserve(centers.size());
        for (double c : centers) u.push_back(reversed ? offset - c : c + offset);
        std::sort(u.begin(), u.end());
        return u;
    };
    const double ox = w2 - r, oy = h2 - r; // straight-segment half extents

    std::vector<glm::dvec2> loop;
    bool ok = true;
    // top: A=(ox, h2) → B=(-ox, h2), u = ox - x
    ok &= emit_side(&loop, {ox, h2}, {-ox, h2}, {0.0, 1.0}, s, walk_pos(s.slots_x, true, ox));
    emit_corner(&loop, {-ox, oy}, r, 90.0, 180.0);
    // left: A=(-w2, oy) → B=(-w2, -oy), u = oy - y
    ok &= emit_side(&loop, {-w2, oy}, {-w2, -oy}, {-1.0, 0.0}, s, walk_pos(s.slots_y, true, oy));
    emit_corner(&loop, {-ox, -oy}, r, 180.0, 270.0);
    // bottom: A=(-ox, -h2) → B=(ox, -h2), u = x + ox
    ok &= emit_side(&loop, {-ox, -h2}, {ox, -h2}, {0.0, -1.0}, s, walk_pos(s.slots_x, false, ox));
    emit_corner(&loop, {ox, -oy}, r, 270.0, 360.0);
    // right: A=(w2, -oy) → B=(w2, oy), u = y + oy
    ok &= emit_side(&loop, {w2, -oy}, {w2, oy}, {1.0, 0.0}, s, walk_pos(s.slots_y, false, oy));
    emit_corner(&loop, {ox, oy}, r, 0.0, 90.0);
    if (!ok || loop.size() < 3) return out;

    // Close: the final arc lands back on the first point.
    if (glm::length(loop.front() - loop.back()) < kEps) loop.pop_back();
    out.loops.push_back(std::move(loop));

    for (const glm::dvec2& c : s.bores) {
        if (s.bore_mm <= 0.0) break;
        geom::Profile bore = geom::make_circle(c, s.bore_mm);
        for (auto& l : bore.loops) out.loops.push_back(std::move(l));
    }

    if (!geom::normalize(&out) || !geom::is_valid(out)) return geom::Profile{};
    return out;
}

std::vector<SlotLine> slot_lines(const AluProfileSpec& s) {
    std::vector<SlotLine> out;
    const double w2 = s.w_mm * 0.5, h2 = s.h_mm * 0.5;
    int i = 0;
    for (double x : s.slots_x) out.push_back({0, i++, {x, h2}, {0.0, 1.0}});
    i = 0;
    for (double y : s.slots_y) out.push_back({1, i++, {-w2, y}, {-1.0, 0.0}});
    i = 0;
    for (double x : s.slots_x) out.push_back({2, i++, {x, -h2}, {0.0, -1.0}});
    i = 0;
    for (double y : s.slots_y) out.push_back({3, i++, {w2, y}, {1.0, 0.0}});
    return out;
}

} // namespace photon::alu
