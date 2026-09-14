#pragma once
#include "document.hpp"
#include "materialize.hpp"
#include <string>
#include <vector>
namespace photon::rechner {
struct PerfboardSpec { int columns=0, rows=0; double pitch_mm=2.54, thickness_mm=1.6; std::string provenance; };
ComponentDefinition make_perfboard_definition(const std::string&, const std::string&, const PerfboardSpec&);
ComponentDefinition make_teensy41_definition(const std::string& geometry_uri = {});
std::vector<ComponentDefinition> make_useful_electronics_catalog();
GeometryLoadResult load_builtin_electronics_geometry(const GeometryLoadRequest& request);
struct GridPlacementRequest { Id component=kInvalidId, board=kInvalidId; std::string component_anchor_port; int board_column=0, board_row=0, quarter_turns=0; bool underside=false; };
struct GridPlacementResult { bool success=false; std::string detail; Pose component_pose; std::vector<std::string> occupied_holes; };
GridPlacementResult snap_to_perfboard(const AssemblyDocument&, const GridPlacementRequest&, double tolerance_mm=0.05);
} // namespace photon::rechner
