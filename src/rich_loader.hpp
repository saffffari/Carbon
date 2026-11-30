#pragma once

#include "edit_mesh.hpp"

#include <string>

namespace photon {

// Loaders for the "rich" scene formats: FBX (ufbx), Rhino .3dm (openNURBS
// when built in), glTF / GLB, COLLADA, USD and 3MF (mesh_import.hpp).
// Unlike the plain mesh formats these carry real object structure, so every
// source node / object / build item seeds a stable carbon object id, exactly
// like STEP solids do, and their materials arrive as read-only imported
// materials. Sizes convert from the file's declared unit to millimetres and
// its up axis to +Z.
bool file_is_rich(const std::string& path);
// *note (if non-null) is cleared, then names what a successful load
// simplified (textures shown as their mean colour, missing textures,
// materials merged past the table's room, ignored animation).
bool load_rich(const std::string& path, EditMesh* out, std::string* err,
               std::string* note = nullptr);

bool fbx_supported();
bool rhino3dm_supported();

} // namespace photon
