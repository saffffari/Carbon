#pragma once

#include "mesh.hpp"

namespace photon {

// Primitive generators for MODEL > ADD. All dimensions in scene units,
// centered on the world origin in XY, base resting on z = 0 (CAD habit:
// parts stand on the floor). Triangle soup out — EditMesh::from_mesh welds
// and finds the feature edges/faces.
Mesh make_box(float sx, float sy, float sz);
Mesh make_cylinder(float dia, float h, int seg = 64);
Mesh make_sphere(float dia, int seg = 48, int rings = 24);
Mesh make_cone(float dia, float h, int seg = 64);
Mesh make_plane(float sx, float sy);

} // namespace photon
