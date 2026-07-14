#include "exporter.hpp"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace photon {

bool save_stl(const std::string& path, const EditMesh& em, std::string* err) {
    if (em.empty()) {
        if (err) *err = "nothing to save";
        return false;
    }
    std::ofstream fs(path, std::ios::binary);
    if (!fs) {
        if (err) *err = "cannot open for writing: " + path;
        return false;
    }
    char header[80] = "6photon binary STL";
    fs.write(header, 80);
    uint32_t count = (uint32_t)em.tris.size();
    fs.write(reinterpret_cast<const char*>(&count), 4);

    for (uint32_t t = 0; t < count; ++t) {
        const glm::uvec3& tr = em.tris[t];
        glm::vec3 n = em.tri_normal(t);
        float rec[12] = {n.x, n.y, n.z,
                         em.pos[tr.x].x, em.pos[tr.x].y, em.pos[tr.x].z,
                         em.pos[tr.y].x, em.pos[tr.y].y, em.pos[tr.y].z,
                         em.pos[tr.z].x, em.pos[tr.z].y, em.pos[tr.z].z};
        uint16_t attr = 0;
        fs.write(reinterpret_cast<const char*>(rec), 48);
        fs.write(reinterpret_cast<const char*>(&attr), 2);
    }
    fs.flush();
    if (!fs) {
        if (err) *err = "write failed";
        return false;
    }
    return true;
}

std::string edited_path(const std::string& source_path, const char* ext) {
    std::filesystem::path p(source_path);
    std::filesystem::path out = p.parent_path() / (p.stem().string() + "-edit");
    out += ext;
    return out.string();
}

} // namespace photon
