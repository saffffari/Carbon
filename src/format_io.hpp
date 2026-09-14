#pragma once
#include "edit_mesh.hpp"
#include <string>
namespace photon {
bool save_exchange(const std::string &path, const EditMesh &, std::string *error = nullptr);
Mesh load_off(const std::string &path, std::string *error = nullptr);
Mesh load_glb(const std::string &path, std::string *error = nullptr);
} // namespace photon
