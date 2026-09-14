#include "mesh_loader.hpp"
#include "format_io.hpp"

#include <tinyply.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <istream>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>

namespace photon {

using tinyply::PlyData;
using tinyply::PlyFile;
using tinyply::Type;

namespace {

// Recompute the bounding box and (if requested) area-weighted per-vertex normals
// from the current vertices + indices. Always run finalize before returning a mesh.
void finalize(Mesh& m, bool compute_normals) {
    glm::vec3 bmin{std::numeric_limits<float>::max()};
    glm::vec3 bmax{std::numeric_limits<float>::lowest()};
    for (const auto& v : m.verts) {
        bmin = glm::min(bmin, v.pos);
        bmax = glm::max(bmax, v.pos);
    }
    m.bmin = bmin;
    m.bmax = bmax;

    if (!compute_normals) return;
    for (auto& v : m.verts) v.normal = glm::vec3(0.0f);
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        uint32_t a = m.indices[i], b = m.indices[i + 1], c = m.indices[i + 2];
        if (a >= m.verts.size() || b >= m.verts.size() || c >= m.verts.size()) continue;
        glm::vec3 p0 = m.verts[a].pos, p1 = m.verts[b].pos, p2 = m.verts[c].pos;
        // Un-normalized cross => weighted by triangle area; sum over incident faces.
        glm::vec3 fn = glm::cross(p1 - p0, p2 - p0);
        m.verts[a].normal += fn;
        m.verts[b].normal += fn;
        m.verts[c].normal += fn;
    }
    for (auto& v : m.verts) {
        float len = glm::length(v.normal);
        v.normal = (len > 1e-12f) ? v.normal / len : glm::vec3(0.0f, 1.0f, 0.0f);
    }
}

std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// ----------------------------- OBJ -----------------------------------------

Mesh load_obj(const std::string& path, std::string* err) {
    Mesh mesh;
    std::ifstream fs(path);
    if (!fs) {
        if (err) *err = "cannot open file: " + path;
        return mesh;
    }

    std::vector<glm::vec3> positions;
    std::vector<glm::vec3> normals;
    bool had_normals = false;

    // Cache (posIdx,normIdx) -> emitted vertex index so shared verts are reused
    // (an OBJ vertex is the unique pairing of a position and a normal).
    std::unordered_map<long long, uint32_t> emitted;
    auto pack = [](int p, int n) -> long long {
        // Disjoint 64-bit pack: position in the high 32 bits, normal in the low 32, so
        // distinct (p,n) pairs never collide. (The old `<<21 ^` aliased past ~2M normals.)
        return ((long long)(p + 1) << 32) | (long long)(uint32_t)(n + 1);
    };

    auto fix_index = [](int idx, int count) -> int {
        // OBJ is 1-based; negative indices are relative to the end.
        if (idx > 0) return idx - 1;
        if (idx < 0) return count + idx;
        return -1;
    };

    std::string line;
    while (std::getline(fs, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        std::string tag;
        ss >> tag;
        if (tag == "v") {
            glm::vec3 p(0.0f); // zero-init so a truncated "v" line stays finite, not NaN
            ss >> p.x >> p.y >> p.z;
            positions.push_back(p);
        } else if (tag == "vn") {
            glm::vec3 nrm(0.0f);
            ss >> nrm.x >> nrm.y >> nrm.z;
            normals.push_back(nrm);
            had_normals = true;
        } else if (tag == "f") {
            // Parse the polygon's verts, then fan-triangulate.
            std::vector<uint32_t> face;
            std::string tok;
            while (ss >> tok) {
                int pi = 0, ni = 0;
                // Forms: a | a/t | a/t/n | a//n
                size_t s1 = tok.find('/');
                if (s1 == std::string::npos) {
                    pi = std::atoi(tok.c_str());
                } else {
                    pi = std::atoi(tok.substr(0, s1).c_str());
                    size_t s2 = tok.find('/', s1 + 1);
                    if (s2 != std::string::npos && s2 + 1 < tok.size())
                        ni = std::atoi(tok.substr(s2 + 1).c_str());
                }
                int p = fix_index(pi, (int)positions.size());
                int n = (ni != 0) ? fix_index(ni, (int)normals.size()) : -1;
                if (p < 0 || p >= (int)positions.size()) continue;

                long long key = pack(p, n);
                auto it = emitted.find(key);
                uint32_t vidx;
                if (it != emitted.end()) {
                    vidx = it->second;
                } else {
                    MeshVertex mv{};
                    mv.pos = positions[p];
                    mv.normal = (n >= 0 && n < (int)normals.size()) ? normals[n]
                                                                    : glm::vec3(0.0f);
                    mv.color = {200, 200, 205, 255};
                    vidx = (uint32_t)mesh.verts.size();
                    mesh.verts.push_back(mv);
                    emitted.emplace(key, vidx);
                }
                face.push_back(vidx);
            }
            for (size_t k = 2; k < face.size(); ++k) {
                mesh.indices.push_back(face[0]);
                mesh.indices.push_back(face[k - 1]);
                mesh.indices.push_back(face[k]);
            }
        }
    }

    if (mesh.verts.empty() || mesh.indices.empty()) {
        if (err) *err = "no triangles parsed from OBJ: " + path;
        mesh.verts.clear();
        mesh.indices.clear();
        return mesh;
    }
    finalize(mesh, !had_normals);
    return mesh;
}

// ----------------------------- STL -----------------------------------------

// STL is a bare triangle soup (no shared vertices, no colors). We keep it as a
// soup — three verts per facet with the FACET normal — so it flat-shades the
// way CAD parts should. Topology for editing is rebuilt later by welding
// (EditMesh), not here. Facet normals in files are often junk; we recompute
// from the winding and only fall back to the stored normal on degenerate tris.
constexpr glm::u8vec4 kStlColor{200, 200, 205, 255};

void push_facet(Mesh& mesh, const glm::vec3 v[3], glm::vec3 file_normal) {
    glm::vec3 n = glm::cross(v[1] - v[0], v[2] - v[0]);
    float len = glm::length(n);
    if (len > 1e-12f)
        n /= len;
    else if (glm::length(file_normal) > 1e-6f)
        n = glm::normalize(file_normal);
    else
        return; // fully degenerate: skip
    uint32_t base = (uint32_t)mesh.verts.size();
    for (int k = 0; k < 3; ++k)
        mesh.verts.push_back({v[k], n, kStlColor});
    mesh.indices.push_back(base);
    mesh.indices.push_back(base + 1);
    mesh.indices.push_back(base + 2);
}

Mesh load_stl_ascii(const std::string& path, std::string* err) {
    Mesh mesh;
    std::ifstream fs(path);
    if (!fs) {
        if (err) *err = "cannot open file: " + path;
        return mesh;
    }
    std::string tok;
    glm::vec3 fn(0.0f), v[3];
    int vi = 0;
    while (fs >> tok) {
        if (tok == "facet") {
            fs >> tok; // "normal"
            fs >> fn.x >> fn.y >> fn.z;
            vi = 0;
        } else if (tok == "vertex") {
            glm::vec3 p(0.0f);
            fs >> p.x >> p.y >> p.z;
            if (vi < 3) v[vi] = p;
            ++vi;
        } else if (tok == "endfacet") {
            if (vi == 3) push_facet(mesh, v, fn);
            vi = 0;
        }
    }
    if (mesh.empty()) {
        if (err) *err = "no facets parsed from ASCII STL: " + path;
        return mesh;
    }
    finalize(mesh, false);
    return mesh;
}

Mesh load_stl(const std::string& path, std::string* err) {
    std::ifstream fs(path, std::ios::binary | std::ios::ate);
    if (!fs) {
        if (err) *err = "cannot open file: " + path;
        return {};
    }
    const uint64_t fsize = (uint64_t)fs.tellg();
    fs.seekg(0);

    // Binary iff the header's facet count is consistent with the file size —
    // "solid" at byte 0 alone proves nothing (plenty of binary STLs start with it).
    if (fsize >= 84) {
        char header[80];
        uint32_t count = 0;
        fs.read(header, 80);
        fs.read(reinterpret_cast<char*>(&count), 4);
        if (fsize == 84ull + 50ull * count && count > 0) {
            Mesh mesh;
            mesh.verts.reserve((size_t)count * 3);
            mesh.indices.reserve((size_t)count * 3);
            std::vector<char> buf((size_t)count * 50);
            fs.read(buf.data(), (std::streamsize)buf.size());
            if (!fs) {
                if (err) *err = "truncated binary STL: " + path;
                return {};
            }
            for (uint32_t i = 0; i < count; ++i) {
                const char* rec = buf.data() + (size_t)i * 50;
                float f[12];
                std::memcpy(f, rec, 48);
                glm::vec3 fn{f[0], f[1], f[2]};
                glm::vec3 v[3] = {{f[3], f[4], f[5]}, {f[6], f[7], f[8]}, {f[9], f[10], f[11]}};
                push_facet(mesh, v, fn);
            }
            if (mesh.empty()) {
                if (err) *err = "no valid facets in binary STL: " + path;
                return mesh;
            }
            finalize(mesh, false);
            return mesh;
        }
    }
    return load_stl_ascii(path, err);
}

// ----------------------------- PLY -----------------------------------------

Mesh load_ply_mesh(const std::string& path, std::string* err) {
    std::ifstream fs(path, std::ios::binary);
    if (!fs) {
        if (err) *err = "cannot open file: " + path;
        return {};
    }
    return load_mesh_ply(fs, err);
}

} // namespace

Mesh load_mesh_ply(std::istream& is, std::string* err) {
    Mesh mesh;
    try {
        PlyFile file;
        file.parse_header(is);

        std::shared_ptr<PlyData> vtx, nrm, col, faces;
        vtx = file.request_properties_from_element("vertex", {"x", "y", "z"});
        try {
            nrm = file.request_properties_from_element("vertex", {"nx", "ny", "nz"});
        } catch (...) {
            nrm = nullptr;
        }
        try {
            col = file.request_properties_from_element("vertex", {"red", "green", "blue"});
        } catch (...) {
            try {
                col = file.request_properties_from_element("vertex", {"r", "g", "b"});
            } catch (...) {
                col = nullptr;
            }
        }
        // Triangle faces. list_size_hint=3 asks tinyply for exactly-3 lists; if the
        // mesh has variable/quad faces this throws and we re-request with hint 0.
        bool tri_hint = true;
        try {
            faces = file.request_properties_from_element("face", {"vertex_indices"}, 3);
        } catch (...) {
            try {
                faces = file.request_properties_from_element("face", {"vertex_indices"}, 0);
                tri_hint = false;
            } catch (...) {
                try {
                    faces = file.request_properties_from_element("face", {"vertex_index"}, 0);
                    tri_hint = false;
                } catch (...) {
                    faces = nullptr;
                }
            }
        }

        file.read(is);

        const size_t n = vtx ? vtx->count : 0;
        if (n == 0) {
            if (err) *err = "no vertices in PLY";
            return mesh;
        }
        if (!faces || faces->count == 0) {
            if (err) *err = "no faces in PLY (not a mesh)";
            return mesh;
        }
        mesh.verts.resize(n);

        // --- positions ---
        const uint8_t* pbuf = vtx->buffer.get();
        if (vtx->t == Type::FLOAT32) {
            const float* f = reinterpret_cast<const float*>(pbuf);
            for (size_t i = 0; i < n; ++i)
                mesh.verts[i].pos = {f[3 * i], f[3 * i + 1], f[3 * i + 2]};
        } else if (vtx->t == Type::FLOAT64) {
            const double* d = reinterpret_cast<const double*>(pbuf);
            for (size_t i = 0; i < n; ++i)
                mesh.verts[i].pos = {(float)d[3 * i], (float)d[3 * i + 1], (float)d[3 * i + 2]};
        } else {
            if (err) *err = "unsupported position type (need float or double)";
            mesh.verts.clear();
            return mesh;
        }

        // --- normals (optional) ---
        bool had_normals = false;
        if (nrm && nrm->count == n) {
            if (nrm->t == Type::FLOAT32) {
                const float* f = reinterpret_cast<const float*>(nrm->buffer.get());
                for (size_t i = 0; i < n; ++i)
                    mesh.verts[i].normal = {f[3 * i], f[3 * i + 1], f[3 * i + 2]};
                had_normals = true;
            } else if (nrm->t == Type::FLOAT64) {
                const double* d = reinterpret_cast<const double*>(nrm->buffer.get());
                for (size_t i = 0; i < n; ++i)
                    mesh.verts[i].normal = {(float)d[3 * i], (float)d[3 * i + 1],
                                            (float)d[3 * i + 2]};
                had_normals = true;
            }
        }

        // --- colors (optional) ---
        if (col && col->count == n) {
            if (col->t == Type::UINT8 || col->t == Type::INT8) {
                const uint8_t* c = col->buffer.get();
                for (size_t i = 0; i < n; ++i)
                    mesh.verts[i].color = {c[3 * i], c[3 * i + 1], c[3 * i + 2], 255};
            } else if (col->t == Type::FLOAT32) {
                const float* c = reinterpret_cast<const float*>(col->buffer.get());
                auto to8 = [](float v) {
                    return (uint8_t)std::clamp(v * 255.0f, 0.0f, 255.0f);
                };
                for (size_t i = 0; i < n; ++i)
                    mesh.verts[i].color = {to8(c[3 * i]), to8(c[3 * i + 1]), to8(c[3 * i + 2]), 255};
            } else {
                for (auto& v : mesh.verts) v.color = {200, 200, 205, 255};
            }
        } else {
            for (auto& v : mesh.verts) v.color = {200, 200, 205, 255};
        }

        // --- faces -> triangle index list ---
        auto read_index = [&](const uint8_t* base, Type t, size_t i) -> uint32_t {
            switch (t) {
                case Type::UINT32:
                case Type::INT32: return reinterpret_cast<const uint32_t*>(base)[i];
                case Type::UINT16:
                case Type::INT16: return reinterpret_cast<const uint16_t*>(base)[i];
                case Type::UINT8:
                case Type::INT8: return reinterpret_cast<const uint8_t*>(base)[i];
                default: return 0;
            }
        };
        const uint8_t* fbuf = faces->buffer.get();
        if (tri_hint) {
            // Exactly 3 indices per face, tightly packed: count*3 indices total.
            const size_t total = faces->count * 3;
            mesh.indices.reserve(total);
            for (size_t i = 0; i < total; ++i)
                mesh.indices.push_back(read_index(fbuf, faces->t, i));
        } else {
            // Variable-length lists flattened by tinyply (hint 0): we don't have the
            // per-face counts here, so assume a triangulated mesh (the common case)
            // and treat the flat buffer as consecutive triangles.
            const size_t total = faces->buffer.size_bytes() /
                                 ((faces->t == Type::UINT8 || faces->t == Type::INT8) ? 1
                                  : (faces->t == Type::UINT16 || faces->t == Type::INT16)
                                      ? 2
                                      : 4);
            const size_t tris = total / 3;
            mesh.indices.reserve(tris * 3);
            for (size_t i = 0; i < tris * 3; ++i)
                mesh.indices.push_back(read_index(fbuf, faces->t, i));
        }

        finalize(mesh, !had_normals);
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        mesh.verts.clear();
        mesh.indices.clear();
    }
    return mesh;
}

Mesh load_mesh(const std::string& path, std::string* err) {
    std::string lower = to_lower(path);
    auto has_ext = [&](const char* e) {
        size_t n = std::strlen(e);
        return lower.size() >= n && lower.compare(lower.size() - n, n, e) == 0;
    };
    if (has_ext(".off")) return load_off(path, err);
    if (has_ext(".glb")) return load_glb(path, err);
    if (has_ext(".obj")) return load_obj(path, err);
    if (has_ext(".stl")) return load_stl(path, err);
    return load_ply_mesh(path, err);
}

bool file_is_mesh(const std::string& path) {
    std::string lower = to_lower(path);
    if (lower.ends_with(".off") || lower.ends_with(".glb")) return true;
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".obj") == 0) return true;
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".stl") == 0) return true;
    if (!(lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".ply") == 0)) return false;

    // PLY: a mesh iff the header declares a "face" element. Read just the header.
    std::ifstream fs(path, std::ios::binary);
    if (!fs) return false;
    std::string line;
    bool in_header = false;
    while (std::getline(fs, line)) {
        // Strip a trailing CR (Windows-authored PLYs).
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("ply", 0) == 0) in_header = true;
        if (!in_header) continue;
        if (line.rfind("element face", 0) == 0) return true;
        if (line.rfind("end_header", 0) == 0) break;
    }
    return false;
}

} // namespace photon
