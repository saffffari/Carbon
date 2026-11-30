#include "rail.hpp"

#include "section.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace photon::alu {

bool make_rail_op(const AluRail& rail, const AluCatalog& cat, geom::ExtrudeProfile* out) {
    const AluProfileSpec* spec = cat.profile(rail.profile);
    if (!spec || rail.length_mm <= 0.0) return false;
    geom::Profile section = make_section(*spec);
    if (section.empty()) return false;
    out->profile = std::move(section);
    out->frame = rail.place.plane();
    out->distance = rail.length_mm;
    out->mode = geom::BoolMode::Add;
    out->targets.clear();
    return true;
}

bool seat_branch_origin(const AluRail& parent, const AluProfileSpec& spec,
                        const glm::dvec3& snapped_point, const glm::dvec3& child_axis,
                        glm::dvec3* out_origin) {
    if (!out_origin || spec.w_mm <= 0.0 || spec.h_mm <= 0.0 ||
        glm::length(parent.place.axis) < 1e-9 || glm::length(child_axis) < 1e-9)
        return false;
    const glm::dvec3 parent_axis = glm::normalize(parent.place.axis);
    const glm::dvec3 branch_axis = glm::normalize(child_axis);
    if (std::abs(glm::dot(parent_axis, branch_axis)) > 0.05) return false;
    const double t = std::clamp(glm::dot(snapped_point - parent.place.origin, parent_axis),
                                0.0, parent.length_mm);
    const glm::dvec3 center = parent.place.origin + parent_axis * t;
    const geom::PlaneFrame frame = parent.place.plane();
    const double x = std::abs(glm::dot(branch_axis, frame.x));
    const double y = std::abs(glm::dot(branch_axis, frame.y));
    double distance = std::numeric_limits<double>::infinity();
    if (x > 1e-9) distance = std::min(distance, 0.5 * spec.w_mm / x);
    if (y > 1e-9) distance = std::min(distance, 0.5 * spec.h_mm / y);
    if (!std::isfinite(distance)) return false;
    *out_origin = center + branch_axis * distance;
    return true;
}

bool is_end_connector_kind(const std::string& kind) {
    return kind == "cap" || kind == "cube" || kind == "foot";
}

bool make_connector_op(const AluConnector& c, const AluCatalog& cat,
                       geom::ExtrudeProfile* out) {
    const AluPartSpec* part = cat.part(c.part);
    if (!part) return false;
    geom::Profile p;
    double distance = 0.0;
    if (part->kind == "angle-set") {
        const double a = part->a_mm, t = part->t_mm, b = part->b_mm;
        if (a <= 0.0 || t <= 0.0 || b <= 0.0 || t >= a) return false;
        // L outline in the placement plane, legs along +x and +y; the record's
        // frame orients it into the joint corner.
        p.loops.push_back({{0.0, 0.0}, {a, 0.0}, {a, t}, {t, t}, {t, a}, {0.0, a}});
        distance = b;
    } else if (is_end_connector_kind(part->kind)) {
        const double a = part->a_mm, b = part->b_mm > 0.0 ? part->b_mm : part->a_mm;
        const double t = part->t_mm;
        if (a <= 0.0 || b <= 0.0 || t <= 0.0) return false;
        p = part->kind == "foot" ? geom::make_circle({0.0, 0.0}, a)
                                 : geom::make_rect({-a * 0.5, -b * 0.5}, {a * 0.5, b * 0.5});
        distance = t;
    } else {
        return false; // fastening sets, nuts, screws: inside the joint
    }
    if (!geom::normalize(&p) || !geom::is_valid(p)) return false;
    out->profile = std::move(p);
    out->frame = c.place.plane();
    out->distance = distance;
    out->mode = geom::BoolMode::Add;
    out->targets.clear();
    return true;
}

bool end_connector_placement(const AluRail& rail, int end, const AluProfileSpec& spec,
                             AluPlacement* out) {
    if (!out || (end != 0 && end != 1) || glm::length(rail.place.axis) < 1e-9 ||
        spec.w_mm <= 0.0 || spec.h_mm <= 0.0)
        return false;
    const glm::dvec3 axis = glm::normalize(rail.place.axis);
    const glm::dvec3 outward = end ? axis : -axis;
    const glm::dvec3 cap = rail.place.origin + axis * (end ? rail.length_mm : 0.0);
    out->origin = cap;
    out->axis = outward;
    // Roll the deterministic from_normal frame so local x lands on the rail
    // section's x (which lies in this plane: it is perpendicular to the axis).
    const geom::PlaneFrame section = rail.place.plane();
    const geom::PlaneFrame f0 = geom::PlaneFrame::from_normal(cap, outward);
    const double cx = glm::dot(section.x, f0.x), cy = glm::dot(section.x, f0.y);
    out->roll_deg = std::atan2(cy, cx) * 180.0 / 3.14159265358979323846;
    return true;
}

bool bracket_placement(const AluRail& a, int end_a, const AluRail& b,
                       const AluProfileSpec& pa, const AluPartSpec& part, int side,
                       AluPlacement* out) {
    if (!out || (end_a != 0 && end_a != 1) || part.b_mm <= 0.0 ||
        glm::length(a.place.axis) < 1e-9 || glm::length(b.place.axis) < 1e-9)
        return false;
    // Corner frame: legs run up A (away from the joint) and along B.
    const glm::dvec3 up = glm::normalize(a.place.axis * (end_a ? -1.0 : 1.0));
    glm::dvec3 along = glm::normalize(b.place.axis);
    const glm::dvec3 cap = a.place.origin + a.place.axis * (end_a ? a.length_mm : 0.0);
    if (side == 0) {
        // The side of A with room on B for the bracket leg (a cap near B's
        // end must not hang the bracket off it).
        const double t = glm::dot(cap - b.place.origin, along);
        if (b.length_mm - t < t) along = -along;
    } else if (side < 0) {
        along = -along;
    }
    // Bracket sits against A's side face, on B's surface: inner corner = cap
    // shifted off A by its true extent along the leg (support of A's section
    // rect in that direction — exact for any roll/rectangle).
    const glm::dvec3 corner = cap + along * section_half_extent(a, pa, along);
    // Plane: x = along B, y = up A, z = x cross y (extrusion, centered by
    // shifting half the bracket width against z).
    const glm::dvec3 zc = glm::cross(along, up);
    if (glm::length(zc) < 1e-9) return false; // A runs along B: no corner
    const glm::dvec3 z = glm::normalize(zc);
    out->axis = z;
    // Encode the in-plane axes via roll: from_normal gives a deterministic x;
    // roll carries it onto `along`.
    const geom::PlaneFrame f0 = geom::PlaneFrame::from_normal(corner, z);
    out->roll_deg = std::atan2(glm::dot(along, f0.y), glm::dot(along, f0.x)) * 180.0 /
                    3.14159265358979323846;
    out->origin = corner - z * (part.b_mm * 0.5);
    return true;
}

int bracket_side(const AluPlacement& placement, const AluRail& b) {
    return glm::dot(placement.plane().x, b.place.axis) >= 0.0 ? 1 : -1;
}

double section_half_extent(const AluRail& rail, const AluProfileSpec& spec,
                           const glm::dvec3& dir) {
    const geom::PlaneFrame f = rail.place.plane();
    return std::abs(glm::dot(f.x, dir)) * spec.w_mm * 0.5 +
           std::abs(glm::dot(f.y, dir)) * spec.h_mm * 0.5;
}

bool rail_gap(const AluRail& a, const AluRail& b, const AluCatalog& cat,
              double* clear_mm, glm::dvec3* dir) {
    const AluProfileSpec* pa = cat.profile(a.profile);
    const AluProfileSpec* pb = cat.profile(b.profile);
    if (!pa || !pb || glm::length(a.place.axis) < 1e-9 || glm::length(b.place.axis) < 1e-9)
        return false;
    const glm::dvec3 ua = glm::normalize(a.place.axis);
    const glm::dvec3 ub = glm::normalize(b.place.axis);
    if (std::abs(glm::dot(ua, ub)) < 0.999) return false; // not parallel
    glm::dvec3 d = b.place.origin - a.place.origin;
    d -= ua * glm::dot(d, ua); // perpendicular offset between the axis lines
    const double dist = glm::length(d);
    if (dist < 1e-6) return false; // same line: no side to measure from
    const glm::dvec3 n = d / dist;
    const double gap = dist - section_half_extent(a, *pa, n) - section_half_extent(b, *pb, n);
    if (clear_mm) *clear_mm = gap;
    if (dir) *dir = n;
    return true;
}

bool rail_gap_translation(const AluRail& a, const AluRail& b, const AluCatalog& cat,
                          double target_mm, glm::dvec3* delta) {
    double gap = 0.0;
    glm::dvec3 n(0.0);
    if (!delta || !std::isfinite(target_mm) || !rail_gap(a, b, cat, &gap, &n)) return false;
    *delta = n * (target_mm - gap);
    return true;
}

} // namespace photon::alu
