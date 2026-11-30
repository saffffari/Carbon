#pragma once
#include "mesh.hpp"

#include <iosfwd>
#include <string>

namespace photon {

// Load a triangle mesh from a file. Supported:
//   - PLY (ascii or binary) with a "face" element (vertex_indices); reads
//     optional per-vertex normals (nx/ny/nz) and colors (red/green/blue or r/g/b).
//     Vertex or face colours become imported materials: one per colour
//     (binned within 1/64 per channel), past 237 merged by colour (the note
//     says how many).
//   - glTF 2.0 (.glb, .gltf) through import_gltf.cpp, with its materials.
//     The scene formats keep their object structure through load_rich.
//   - Wavefront OBJ (v / vn / f, with f a/b/c, a/t/n, or a//n forms), with its
//     materials: mtllib (relative to the OBJ) and usemtl per face. The MTL's
//     newmtl / Kd / Ks / Ns / d / Tr / Ke / illum / Pr / Pm / map_Kd become
//     read-only imported materials (Mesh::materials + Mesh::tri_material).
//     map_Kd (relative to the MTL) is flattened to the texture's mean colour.
// If normals are absent they are computed per-vertex from face geometry.
// On failure returns an empty mesh and sets *err (if non-null).
// *note (if non-null) is cleared, then names what a successful load could
// not honour: a missing or unreadable MTL, a material no MTL defines, an
// unreadable texture, flattened textures. Those parts fall back (DEFAULT
// material; a missing texture keeps the material's Kd) — never a failure.
Mesh load_mesh(const std::string& path, std::string* err = nullptr,
               std::string* note = nullptr);

// PLY-only stream core (e.g. a mesh PLY embedded in memory): consumes the
// stream from its current position. load_mesh's .ply branch delegates here;
// OBJ stays path-based (its line parser wants a text-mode file).
Mesh load_mesh_ply(std::istream& is, std::string* err = nullptr, std::string* note = nullptr);

// True if the file looks like a triangle mesh (an .obj, or a .ply that declares
// a "face" element) rather than a bare point cloud. Cheap header-only sniff.
bool file_is_mesh(const std::string& path);

} // namespace photon
