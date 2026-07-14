#pragma once
#include "mesh.hpp"

#include <iosfwd>
#include <string>

namespace photon {

// Load a triangle mesh from a file. Supported:
//   - PLY (ascii or binary) with a "face" element (vertex_indices); reads
//     optional per-vertex normals (nx/ny/nz) and colors (red/green/blue or r/g/b).
//   - Wavefront OBJ (v / vn / f, with f a/b/c, a/t/n, or a//n forms).
// If normals are absent they are computed per-vertex from face geometry.
// On failure returns an empty mesh and sets *err (if non-null).
Mesh load_mesh(const std::string& path, std::string* err = nullptr);

// PLY-only stream core (e.g. a mesh PLY embedded in memory): consumes the
// stream from its current position. load_mesh's .ply branch delegates here;
// OBJ stays path-based (its line parser wants a text-mode file).
Mesh load_mesh_ply(std::istream& is, std::string* err = nullptr);

// True if the file looks like a triangle mesh (an .obj, or a .ply that declares
// a "face" element) rather than a bare point cloud. Cheap header-only sniff.
bool file_is_mesh(const std::string& path);

} // namespace photon
