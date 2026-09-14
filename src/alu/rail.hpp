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

// Angle-set connector → L-bracket extrusion in the record's placement plane
// (legs along local +x/+y, extruded along +z by the part's width).
// Fastening sets are hidden inside the joint: no solid, returns false.
bool make_connector_op(const AluConnector& c, const AluCatalog& cat,
                       geom::ExtrudeProfile* out);

} // namespace photon::alu
