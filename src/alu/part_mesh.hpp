#pragma once
#include "../edit_mesh.hpp"
#include <string>

namespace photon::alu {
// Project-owned evaluated geometry, including materials and logical identity.
// Unlike disposable STEP caches, these files are required project assets.
// CARPART1 holds preset materials; CARPART2 adds the imported material table
// (an OBJ's MTL) and is written only when the part carries one.
EditMesh extract_part(const EditMesh& mesh, const std::vector<uint32_t>& solids);
bool save_part_mesh(const std::string& path, const EditMesh& mesh, std::string* err);
bool load_part_mesh(const std::string& path, EditMesh* mesh, std::string* err);
}
