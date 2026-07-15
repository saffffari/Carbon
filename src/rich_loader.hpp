#pragma once

#include "edit_mesh.hpp"

#include <string>

namespace photon {

// Loaders for the "rich" scene formats — FBX (ufbx) and Rhino .3dm
// (openNURBS when built in). Unlike the plain mesh formats these carry real
// object structure, so every source node/object seeds a stable 6photon
// object id, exactly like STEP solids do.
bool file_is_rich(const std::string& path);
bool load_rich(const std::string& path, EditMesh* out, std::string* err);

bool fbx_supported();
bool rhino3dm_supported();

} // namespace photon
