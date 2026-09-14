#pragma once

#include "edit_mesh.hpp"

namespace photon {

// Resolve the connected closed boundary of a logical face shared by two picks.
// Distinct holes remain separate loops. Ambiguous/branching boundaries fail
// without changing selection; there is no arbitrary traversal through a junction.
std::vector<uint32_t> edge_loop_between(const EditMesh& mesh, uint32_t first,
                                       uint32_t second);

} // namespace photon
