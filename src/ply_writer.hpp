#pragma once
#include "mesh.hpp"

#include <iosfwd>
#include <string>

namespace photon {

// Binary little-endian PLY export of the in-memory mesh — the write mirror of
// mesh_loader. The header is hand-written (no tinyply) so the property order is
// exactly what we promise:
//   Mesh -> x/y/z + nx/ny/nz float + red/green/blue uchar, plus a face element
//           (uchar-count list of uint indices, 3 per triangle)
// On failure sets *err (if non-null) and returns false.

bool save_ply(std::ostream& os, const Mesh& mesh, std::string* err = nullptr);
bool save_ply(const std::string& path, const Mesh& mesh, std::string* err = nullptr);

} // namespace photon
