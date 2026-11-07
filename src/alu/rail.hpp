#pragma once
// Records → geometry ops (ALUFRAME.md): build the ExtrudeProfile that
// materializes a rail/connector record as a solid. Callers submit the op
// through the Photon Geometry boundary (App::commit_geom_op in the UI,
// geom::evaluate directly in tests) — alu code never touches the evaluator.
#include "doc.hpp"

#include "../geom/ops.hpp"

namespace photon::alu {

// Rail record → standalone-body extrusion (Add, no targets). False when the
// profile key is unknown or its parameters cannot form a valid section.
bool make_rail_op(const AluRail& rail, const AluCatalog& cat, geom::ExtrudeProfile* out);

// Moves a perpendicular child rail start from an owning rail center/snap onto
// the parent profile outer surface in the child extrusion direction.
bool seat_branch_origin(const AluRail& parent, const AluProfileSpec& parent_profile,
                        const glm::dvec3& snapped_point, const glm::dvec3& child_axis,
                        glm::dvec3* out_origin);

// Connector record → solid. Angle sets are an L in the placement plane (legs
// along local +x/+y, extruded along +z by the part's width). End connectors
// (cap, cube, foot) are the part's a×b rectangle (foot: Ø a disc) centered on
// the placement origin and extruded t along +z, the rail end's outward
// direction. Fastening sets are hidden inside the joint: no solid, false.
bool make_connector_op(const AluConnector& c, const AluCatalog& cat,
                       geom::ExtrudeProfile* out);

// True for part kinds that seat on a rail END face rather than in a joint.
bool is_end_connector_kind(const std::string& kind);

// Placement for an end connector on `end` (0 start, 1 end) of `rail`: origin
// at the end-face center, axis outward, rolled so the connector's local x
// follows the rail section's x (an a×b part stays aligned with a w×h rail).
bool end_connector_placement(const AluRail& rail, int end, const AluProfileSpec& spec,
                             AluPlacement* out);

// Support of the rail's section rectangle along a unit direction (half extent
// of the section's bounding slab in that direction).
double section_half_extent(const AluRail& rail, const AluProfileSpec& spec,
                           const glm::dvec3& dir);

// Clear gap between two PARALLEL rails: distance between their facing
// surfaces, measured perpendicular to the axes, plus the unit direction from
// `a` toward `b`. False when the rails are not parallel, share a line, or a
// profile is unknown. The gap is negative when sections overlap.
bool rail_gap(const AluRail& a, const AluRail& b, const AluCatalog& cat,
              double* clear_mm, glm::dvec3* dir);

// Translation that moves `b` so its clear gap to `a` becomes `target_mm`.
bool rail_gap_translation(const AluRail& a, const AluRail& b, const AluCatalog& cat,
                          double target_mm, glm::dvec3* delta);

} // namespace photon::alu
