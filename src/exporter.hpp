#pragma once
#include "edit_mesh.hpp"

#include <string>

namespace photon {

// Mesh exporters — the write side of the "edit a face or two, save it back"
// workflow. STEP stays import-only (DESIGN.md); edited geometry leaves as
// binary STL or binary PLY.
bool save_stl(const std::string& path, const EditMesh& em, std::string* err = nullptr);

// Convenience: derive "<stem>-edit.<ext>" next to the source file.
std::string edited_path(const std::string& source_path, const char* ext);

} // namespace photon
