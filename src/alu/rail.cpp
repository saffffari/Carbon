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

bool make_connector_op(const AluConnector& c, const AluCatalog& cat,
                       geom::ExtrudeProfile* out) {
    const AluPartSpec* part = cat.part(c.part);
    if (!part || part->kind != "angle-set") return false;
    const double a = part->a_mm, t = part->t_mm, b = part->b_mm;
    if (a <= 0.0 || t <= 0.0 || b <= 0.0 || t >= a) return false;
    // L outline in the placement plane, legs along +x and +y; the record's
    // frame orients it into the joint corner.
    geom::Profile p;
    p.loops.push_back({{0.0, 0.0}, {a, 0.0}, {a, t}, {t, t}, {t, a}, {0.0, a}});
    if (!geom::normalize(&p) || !geom::is_valid(p)) return false;
    out->profile = std::move(p);
    out->frame = c.place.plane();
    out->distance = b;
    out->mode = geom::BoolMode::Add;
    out->targets.clear();
    return true;
}

} // namespace photon::alu
