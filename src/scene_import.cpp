// Extension dispatch of the scene importers (mesh_import.hpp). Kept apart
// from the shared machinery so a tool that needs one format links one.
#include "mesh_import.hpp"

#include <cctype>
#include <filesystem>
#include <new>
#include <stdexcept>

namespace photon {

namespace fs = std::filesystem;

namespace {
std::string lower_ext(const std::string& path) {
    std::string e = fs::path(path).extension().string();
    for (char& c : e) c = (char)std::tolower((unsigned char)c);
    return e;
}
} // namespace

bool file_is_scene(const std::string& path) {
    const std::string e = lower_ext(path);
    return e == ".gltf" || e == ".glb" || e == ".dae" || e == ".3mf" || e == ".usd" ||
           e == ".usda" || e == ".usdc" || e == ".usdz";
}

bool load_scene(const std::string& path, ImportSoup* out, std::string* err) {
    const std::string e = lower_ext(path);
    try {
        if (e == ".gltf" || e == ".glb") return load_gltf(path, out, err);
        if (e == ".dae") return load_collada(path, out, err);
        if (e == ".3mf") return load_3mf(path, out, err);
        if (e == ".usd" || e == ".usda" || e == ".usdc" || e == ".usdz") return load_usd(path, out, err);
    } catch (const std::bad_alloc&) {
        if (err) *err = "Out of memory reading " + fs::path(path).filename().string();
        return false;
    } catch (const std::exception& ex) {
        if (err) *err = ex.what();
        return false;
    }
    if (err) *err = "Unsupported scene format " + e;
    return false;
}

} // namespace photon
