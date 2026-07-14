#pragma once
#include "edit_mesh.hpp"

#include <string>

namespace photon {

// STEP/IGES import via OpenCASCADE (import-only — 6photon edits meshes and
// exports mesh formats; B-rep round-tripping is explicitly out of scope, see
// DESIGN.md). Tessellates with a bbox-relative deflection and hands the exact
// B-rep face ids to EditMesh, so face selection and PushPull operate on real
// CAD faces instead of crease-angle guesses.
//
// Compiled only when SIXP_HAS_OCCT is defined (CMake finds OpenCASCADE);
// otherwise the stubs report "built without STEP support".
bool step_supported();
bool load_step(const std::string& path, EditMesh* out, std::string* err);

// True for .step/.stp/.iges/.igs extensions (case-insensitive).
bool file_is_step(const std::string& path);

} // namespace photon
