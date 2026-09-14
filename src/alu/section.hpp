#pragma once
// T-slot cross-section generation (ALUFRAME.md): catalog parameters →
// geom::Profile, ready for geom::ExtrudeProfile. The section is analytic
// (lines + arcs, double precision); the rail solid it produces is a derived
// cache, regenerated whenever a rail record changes.
//
// Section frame: x right, y up, origin at the section center; a rail
// extrudes along the frame's +z. Faces are numbered 0=+y 1=-x 2=-y 3=+x.
#include "catalog.hpp"

#include "../geom/profile.hpp"

#include <vector>

namespace photon::alu {

// Outer boundary (slot notches walked CCW) + CW core-bore holes.
// Returns an empty profile when the parameters cannot form a simple outline
// (slot wider than the face, cavities overlapping, ...) — callers treat that
// exactly like geom::OpStatus::OpenProfile.
geom::Profile make_section(const AluProfileSpec& spec);

// One T-slot on the section boundary: where a T-nut sits and parts mount.
struct SlotLine {
    int face = 0;             // 0=+y 1=-x 2=-y 3=+x
    int index = 0;            // slot index along that face
    glm::dvec2 surface{0.0};  // slot centerline point on the outer surface
    glm::dvec2 outward{0.0};  // unit outward normal of that face
};
std::vector<SlotLine> slot_lines(const AluProfileSpec& spec);

} // namespace photon::alu
