#pragma once
#include "edit_mesh.hpp"
#include <array>
#include <string>

namespace photon {
// 0 body, 1 point, 2 edge, 3 face; independent of UI dependencies.
struct Inspection {
    bool valid = false;
    glm::dvec3 minimum{}, maximum{};
    double distance = -1, area = -1, angle_degrees = -1;
    std::string basis = "Evaluated mesh";
};
Inspection inspect_selection(const EditMesh &, int kind, const std::vector<uint32_t> &ids);
// Orthonormal face frame: longest boundary segment projected into the face;
// deterministic fallback for degenerate/curved selections.
std::array<glm::vec3, 3> face_axes(const EditMesh &, uint32_t face);
} // namespace photon
