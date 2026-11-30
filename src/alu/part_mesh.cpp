#include "part_mesh.hpp"
#include "../materials.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>

namespace photon::alu {
static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(glm::vec3) == 12 && sizeof(glm::uvec3) == 12);
namespace {
uint64_t digest(const std::vector<char>& b) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : b) h = (h ^ c) * 1099511628211ull;
    return h;
}
template<class T> void pack(std::vector<char>& b, const std::vector<T>& v) {
    const char* p = reinterpret_cast<const char*>(v.data());
    b.insert(b.end(), p, p + v.size() * sizeof(T));
}
template<class T> void unpack(const std::vector<char>& b, size_t& off,
                             std::vector<T>& v, size_t n) {
    v.resize(n); std::memcpy(v.data(), b.data() + off, n * sizeof(T));
    off += n * sizeof(T);
}
}

EditMesh extract_part(const EditMesh& mesh, const std::vector<uint32_t>& solids) {
    EditMesh p;
    p.imported_materials = mesh.imported_materials; // ids keep their meaning
    std::vector<uint32_t> sm(mesh.solid_count, EditMesh::kNone);
    for (uint32_t s : solids) if (s < sm.size() && sm[s] == EditMesh::kNone)
        sm[s] = p.solid_count++;
    std::vector<uint32_t> vm(mesh.pos.size(), EditMesh::kNone), seeds;
    for (size_t i = 0; i < mesh.tris.size(); ++i) {
        const uint32_t s = mesh.tri_solid[i];
        if (s >= sm.size() || sm[s] == EditMesh::kNone) continue;
        glm::uvec3 t;
        for (int k = 0; k < 3; ++k) {
            uint32_t v = mesh.tris[i][k];
            if (vm[v] == EditMesh::kNone) { vm[v] = p.pos.size(); p.pos.push_back(mesh.pos[v]); }
            t[k] = vm[v];
        }
        p.tris.push_back(t); p.tri_solid.push_back(sm[s]);
        p.tri_material.push_back(mesh.tri_material[i]); seeds.push_back(mesh.tri_face[i]);
    }
    if (!p.empty()) p.rebuild_topology(30, &seeds);
    return p;
}

bool save_part_mesh(const std::string& path, const EditMesh& m, std::string* err) {
    if (m.empty() || m.tri_material.size() != m.tris.size() ||
        m.tri_solid.size() != m.tris.size() || m.tri_face.size() != m.tris.size()) {
        if (err) *err = "INVALID PART SNAPSHOT";
        return false;
    }
    std::vector<char> payload;
    pack(payload, m.pos); pack(payload, m.tris); pack(payload, m.tri_material);
    pack(payload, m.tri_solid); pack(payload, m.tri_face);
    // CARPART2 = CARPART1 + the imported material table after the arrays;
    // a part without imported materials stays CARPART1 byte for byte.
    const bool v2 = !m.imported_materials.empty();
    const std::string table = v2 ? encode_imported_materials(m.imported_materials) : std::string();
    payload.insert(payload.end(), table.begin(), table.end());
    uint32_t counts[3] = {(uint32_t)m.pos.size(), (uint32_t)m.tris.size(), m.solid_count};
    uint64_t hash = digest(payload);
    const uint32_t table_bytes = (uint32_t)table.size();
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(v2 ? "CARPART2" : "CARPART1", 8); f.write(reinterpret_cast<char*>(counts), sizeof counts);
    f.write(reinterpret_cast<char*>(&hash), sizeof hash);
    if (v2) f.write(reinterpret_cast<const char*>(&table_bytes), sizeof table_bytes);
    f.write(payload.data(), payload.size()); f.close();
    if (!f) { if (err) *err = "CANNOT WRITE PART: " + path; return false; }
    return true;
}

bool load_part_mesh(const std::string& path, EditMesh* mesh, std::string* err) {
    auto fail = [&] { if (err) *err = "INVALID OR DAMAGED PART: " + path; return false; };
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return fail();
    const auto bytes = f.tellg(); f.seekg(0);
    char magic[8]; uint32_t c[3]{}; uint64_t hash{}; uint32_t table_bytes = 0;
    f.read(magic, 8); f.read(reinterpret_cast<char*>(c), sizeof c);
    f.read(reinterpret_cast<char*>(&hash), sizeof hash);
    const bool v2 = f && !std::memcmp(magic, "CARPART2", 8);
    if (v2) f.read(reinterpret_cast<char*>(&table_bytes), sizeof table_bytes);
    uint64_t len = uint64_t(c[0]) * 12 + uint64_t(c[1]) * 21;
    const uint64_t header = v2 ? 32 : 28;
    if (!f || (!v2 && std::memcmp(magic, "CARPART1", 8)) || !c[0] || !c[1] || !c[2] ||
        c[0] > 20000000 || c[1] > 20000000 || c[2] > c[1] || table_bytes > (1u << 24) ||
        uint64_t(bytes) != header + len + table_bytes) return fail();
    std::vector<char> payload(len + table_bytes); f.read(payload.data(), payload.size());
    if (!f || digest(payload) != hash) return fail();
    EditMesh m; size_t off = 0; std::vector<uint32_t> seeds;
    unpack(payload, off, m.pos, c[0]); unpack(payload, off, m.tris, c[1]);
    unpack(payload, off, m.tri_material, c[1]); unpack(payload, off, m.tri_solid, c[1]);
    unpack(payload, off, seeds, c[1]); m.solid_count = c[2];
    if (v2 && !decode_imported_materials(payload.data() + off, table_bytes, &m.imported_materials))
        return fail();
    const size_t material_limit = kMaterialCount + m.imported_materials.size();
    for (auto v : m.pos) if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return fail();
    for (size_t i = 0; i < m.tris.size(); ++i) {
        auto t = m.tris[i];
        if (t.x >= c[0] || t.y >= c[0] || t.z >= c[0] ||
            m.tri_solid[i] >= c[2] || seeds[i] >= c[1] || m.tri_material[i] >= material_limit) return fail();
    }
    m.rebuild_topology(30, &seeds); *mesh = std::move(m); return true;
}
}
