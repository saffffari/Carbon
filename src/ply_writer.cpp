#include "ply_writer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <ostream>
#include <sstream>
#include <string>

namespace photon {

namespace {

// We write binary_little_endian by memcpy'ing native scalars: every platform we
// target (x86, ARM) is little-endian, so the bytes are already in file order.
// A small append-to-buffer helper keeps the per-vertex loops branch-free and
// lets us issue one os.write per element block (fast + a single failure point).
void put_f32(std::string& buf, float v) {
    char b[sizeof(float)];
    std::memcpy(b, &v, sizeof(float));
    buf.append(b, sizeof(float));
}

void put_u32(std::string& buf, uint32_t v) {
    char b[sizeof(uint32_t)];
    std::memcpy(b, &v, sizeof(uint32_t));
    buf.append(b, sizeof(uint32_t));
}

void put_u8(std::string& buf, uint8_t v) { buf.push_back((char)v); }

// Flush the accumulated binary body and report stream health in one place.
bool finish(std::ostream& os, const std::string& body, std::string* err) {
    os.write(body.data(), (std::streamsize)body.size());
    os.flush();
    if (!os) {
        if (err) *err = "stream write failed";
        return false;
    }
    return true;
}

// Open-and-delegate shared by the three path wrappers.
template <typename T>
bool save_to_path(const std::string& path, const T& geo, std::string* err) {
    std::ofstream fs(path, std::ios::binary);
    if (!fs) {
        if (err) *err = "cannot open file for writing: " + path;
        return false;
    }
    return save_ply(fs, geo, err);
}

} // namespace

// ------------------------------- Mesh ---------------------------------------

bool save_ply(std::ostream& os, const Mesh& mesh, std::string* err) {
    if (mesh.empty()) {
        if (err) *err = "nothing to save";
        return false;
    }

    std::ostringstream hdr;
    hdr << "ply\n"
        << "format binary_little_endian 1.0\n"
        << "element vertex " << mesh.verts.size() << "\n"
        << "property float x\n"
        << "property float y\n"
        << "property float z\n"
        << "property float nx\n"
        << "property float ny\n"
        << "property float nz\n"
        << "property uchar red\n"
        << "property uchar green\n"
        << "property uchar blue\n"
        << "element face " << mesh.triangle_count() << "\n"
        << "property list uchar uint vertex_indices\n"
        << "end_header\n";
    os << hdr.str();

    std::string body;
    body.reserve(mesh.verts.size() * (6 * sizeof(float) + 3) +
                 mesh.triangle_count() * (1 + 3 * sizeof(uint32_t)));
    for (const MeshVertex& v : mesh.verts) {
        put_f32(body, v.pos.x);
        put_f32(body, v.pos.y);
        put_f32(body, v.pos.z);
        put_f32(body, v.normal.x);
        put_f32(body, v.normal.y);
        put_f32(body, v.normal.z);
        put_u8(body, v.color.r);
        put_u8(body, v.color.g);
        put_u8(body, v.color.b);
    }
    // Faces: uchar list count (always 3 — we only hold triangles) + 3 uints.
    const size_t tris = mesh.triangle_count();
    for (size_t t = 0; t < tris; ++t) {
        put_u8(body, 3);
        put_u32(body, mesh.indices[3 * t]);
        put_u32(body, mesh.indices[3 * t + 1]);
        put_u32(body, mesh.indices[3 * t + 2]);
    }
    return finish(os, body, err);
}

bool save_ply(const std::string& path, const Mesh& mesh, std::string* err) {
    return save_to_path(path, mesh, err);
}

} // namespace photon
