#include "format_io.hpp"
#include "alu/jsonio.hpp"
#include "geom/validate.hpp"
#include "materials.hpp"
#include "mesh_import.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glm/gtc/quaternion.hpp>
#include <iomanip>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

namespace photon {
namespace {
using J = alu::JValue;
void u16(std::ostream &out, uint16_t v) {
    out.put(char(v));
    out.put(char(v >> 8));
}
void u32(std::ostream &out, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        out.put(char(v >> (i * 8)));
}
void f32(std::ostream &out, float v) { u32(out, std::bit_cast<uint32_t>(v)); }
uint32_t crc(const std::string &data) {
    uint32_t c = ~0u;
    for (unsigned char b : data) {
        c ^= b;
        for (int i = 0; i < 8; ++i)
            c = (c >> 1) ^ (0xedb88320u & uint32_t(-int(c & 1)));
    }
    return ~c;
}
void zip_store(std::ostream &out, const std::vector<std::pair<std::string, std::string>> &entries) {
    struct Entry {
        uint32_t offset, crc, size;
    };
    std::vector<Entry> records;
    for (const auto &[name, data] : entries) {
        Entry r{uint32_t(out.tellp()), crc(data), uint32_t(data.size())};
        records.push_back(r);
        u32(out, 0x04034b50);
        u16(out, 20);
        u16(out, 0);
        u16(out, 0);
        u16(out, 0);
        u16(out, 0);
        u32(out, r.crc);
        u32(out, r.size);
        u32(out, r.size);
        u16(out, uint16_t(name.size()));
        u16(out, 0);
        out << name << data;
    }
    uint32_t central = uint32_t(out.tellp());
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto &[name, data] = entries[i];
        const auto &r = records[i];
        u32(out, 0x02014b50);
        u16(out, 20);
        u16(out, 20);
        u16(out, 0);
        u16(out, 0);
        u16(out, 0);
        u16(out, 0);
        u32(out, r.crc);
        u32(out, r.size);
        u32(out, r.size);
        u16(out, uint16_t(name.size()));
        u16(out, 0);
        u16(out, 0);
        u16(out, 0);
        u16(out, 0);
        u32(out, 0);
        u32(out, r.offset);
        out << name;
    }
    uint32_t size = uint32_t(out.tellp()) - central;
    u32(out, 0x06054b50);
    u16(out, 0);
    u16(out, 0);
    u16(out, uint16_t(entries.size()));
    u16(out, uint16_t(entries.size()));
    u32(out, size);
    u32(out, central);
    u16(out, 0);
}
J arr(std::initializer_list<double> values) {
    J a = J::make_array();
    for (auto v : values)
        a.push(J::of(v));
    return a;
}
bool valid_mesh(const EditMesh &mesh, std::string *error) {
    if (mesh.empty() || mesh.pos.size() > 20000000 || mesh.tris.size() > 20000000) {
        if (error)
            *error = "Empty mesh or exchange limit exceeded";
        return false;
    }
    for (const auto &p : mesh.pos)
        for (int k = 0; k < 3; ++k)
            if (!std::isfinite(p[k])) {
                if (error)
                    *error = "Non-finite vertex";
                return false;
            }
    for (const auto &t : mesh.tris)
        for (int k = 0; k < 3; ++k)
            if (t[k] >= mesh.pos.size()) {
                if (error)
                    *error = "Invalid vertex index";
                return false;
            }
    return true;
}
void bounds_normals(Mesh &mesh) {
    mesh.bmin = glm::vec3(std::numeric_limits<float>::max());
    mesh.bmax = -mesh.bmin;
    for (auto &v : mesh.verts) {
        for (int k = 0; k < 3; ++k)
            if (!std::isfinite(v.pos[k]))
                throw std::runtime_error("Non-finite vertex");
        mesh.bmin = glm::min(mesh.bmin, v.pos);
        mesh.bmax = glm::max(mesh.bmax, v.pos);
        v.normal = {};
    }
    const glm::dvec3 extent = glm::dvec3(mesh.bmax) - glm::dvec3(mesh.bmin);
    const double normal_scale = std::max({extent.x, extent.y, extent.z, 1e-100});
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        if (a >= mesh.verts.size() || b >= mesh.verts.size() || c >= mesh.verts.size())
            throw std::runtime_error("Index outside vertex buffer");
        // Common scaling preserves area weighting while avoiding overflow in
        // float cross products for large, otherwise finite input coordinates.
        auto n = glm::vec3(glm::cross(
            (glm::dvec3(mesh.verts[b].pos) - glm::dvec3(mesh.verts[a].pos)) / normal_scale,
            (glm::dvec3(mesh.verts[c].pos) - glm::dvec3(mesh.verts[a].pos)) / normal_scale));
        mesh.verts[a].normal += n;
        mesh.verts[b].normal += n;
        mesh.verts[c].normal += n;
    }
    for (auto &v : mesh.verts)
        if (glm::length(v.normal) > 1e-20f)
            v.normal = glm::normalize(v.normal);
}
} // namespace
bool save_exchange(const std::string &path, const EditMesh &mesh, std::string *error) {
    auto fail = [&](const std::string &message) {
        if (error)
            *error = message;
        return false;
    };
    if (!valid_mesh(mesh, error))
        return false;
    const auto ext = std::filesystem::path(path).extension().string();
    if (ext != ".obj" && ext != ".off" && ext != ".glb" && ext != ".3mf")
        return fail("Unsupported exchange extension");
    if (std::filesystem::symlink_status(path).type() != std::filesystem::file_type::not_found)
        return fail("Choose a new output path; source files are preserved");
    // ZIP32 and GLB2 have32-bit byte lengths; bounded mesh limits above keep
    // all package resources below that bound in this exporter.
    std::string temporary = path + ".carbon-XXXXXX";
    const int fd = mkstemp(temporary.data());
    if (fd < 0)
        return fail("Cannot create export temporary file");
    close(fd);
    std::ofstream out(temporary, std::ios::binary);
    if (!out)
        return fail("Cannot create output");
    out << std::setprecision(9);
    if (ext == ".obj" || ext == ".off") {
        if (ext == ".obj")
            out << "# Carbon evaluated mesh; coordinates in millimeters\n";
        else
            out << "OFF\n" << mesh.pos.size() << ' ' << mesh.tris.size() << " 0\n";
        for (const auto &p : mesh.pos)
            out << (ext == ".obj" ? "v " : "") << p.x << ' ' << p.y << ' ' << p.z << '\n';
        uint32_t previous = EditMesh::kNone;
        for (size_t i = 0; i < mesh.tris.size(); ++i) {
            const auto &t = mesh.tris[i];
            if (ext == ".obj") {
                uint32_t body = i < mesh.tri_solid.size() ? mesh.tri_solid[i] : 0;
                if (body != previous) {
                    out << "g body_" << body << '\n';
                    previous = body;
                }
                out << "f " << t.x + 1 << ' ' << t.y + 1 << ' ' << t.z + 1 << '\n';
            } else
                out << "3 " << t.x << ' ' << t.y << ' ' << t.z << '\n';
        }
    } else if (ext == ".glb") {
        std::ostringstream binary(std::ios::binary);
        for (const auto &p : mesh.pos) {
            f32(binary, p.x * .001f);
            f32(binary, p.z * .001f);
            f32(binary, -p.y * .001f);
        }
        const uint32_t vertex_bytes = uint32_t(mesh.pos.size() * 12);
        for (const auto &t : mesh.tris) {
            u32(binary, t.x);
            u32(binary, t.y);
            u32(binary, t.z);
        }
        J root = J::make_object(), asset = J::make_object();
        asset.set("version", J::of("2.0"));
        asset.set("generator", J::of("Carbon evaluated mesh exporter"));
        root.set("asset", asset);
        J buffers = J::make_array(), buffer = J::make_object();
        buffer.set("byteLength", J::of(double(vertex_bytes + mesh.tris.size() * 12)));
        buffers.push(buffer);
        root.set("buffers", buffers);
        J views = J::make_array();
        for (int i = 0; i < 2; ++i) {
            J view = J::make_object();
            view.set("buffer", J::of(0.));
            view.set("byteOffset", J::of(i ? double(vertex_bytes) : 0.));
            view.set("byteLength", J::of(i ? double(mesh.tris.size() * 12) : double(vertex_bytes)));
            view.set("target", J::of(i ? 34963. : 34962.));
            views.push(view);
        }
        root.set("bufferViews", views);
        J accessors = J::make_array(), positions = J::make_object();
        positions.set("bufferView", J::of(0.));
        positions.set("componentType", J::of(5126.));
        positions.set("count", J::of(double(mesh.pos.size())));
        positions.set("type", J::of("VEC3"));
        positions.set("min", arr({mesh.bmin.x * .001, mesh.bmin.z * .001, -mesh.bmax.y * .001}));
        positions.set("max", arr({mesh.bmax.x * .001, mesh.bmax.z * .001, -mesh.bmin.y * .001}));
        accessors.push(positions);
        J indices = J::make_object();
        indices.set("bufferView", J::of(1.));
        indices.set("componentType", J::of(5125.));
        indices.set("count", J::of(double(mesh.tris.size() * 3)));
        indices.set("type", J::of("SCALAR"));
        accessors.push(indices);
        root.set("accessors", accessors);
        J primitive = J::make_object(), attributes = J::make_object();
        attributes.set("POSITION", J::of(0.));
        primitive.set("attributes", attributes);
        primitive.set("indices", J::of(1.));
        primitive.set("mode", J::of(4.));
        J primitives = J::make_array();
        primitives.push(primitive);
        J item = J::make_object();
        item.set("primitives", primitives);
        J meshes = J::make_array();
        meshes.push(item);
        root.set("meshes", meshes);
        J node = J::make_object();
        node.set("mesh", J::of(0.));
        node.set("name", J::of("Carbon mesh"));
        J nodes = J::make_array();
        nodes.push(node);
        root.set("nodes", nodes);
        J scene = J::make_object();
        scene.set("nodes", arr({0}));
        J scenes = J::make_array();
        scenes.push(scene);
        root.set("scenes", scenes);
        root.set("scene", J::of(0.));
        std::string json = alu::json_write(root), bin = std::move(binary).str();
        while (json.size() % 4)
            json += ' ';
        while (bin.size() % 4)
            bin += '\0';
        u32(out, 0x46546c67);
        u32(out, 2);
        u32(out, uint32_t(28 + json.size() + bin.size()));
        u32(out, uint32_t(json.size()));
        u32(out, 0x4e4f534a);
        out << json;
        u32(out, uint32_t(bin.size()));
        u32(out, 0x004e4942);
        out.write(bin.data(), std::streamsize(bin.size()));
    } else {
        const auto validation = geom::validate_solids(mesh);
        if (!validation.ok) {
            out.close();
            std::filesystem::remove(temporary);
            return fail("3MF manufacturing export requires a validated closed solid");
        }
        std::ostringstream model;
        model << std::setprecision(9)
              << "<?xml version=\"1.0\" encoding=\"UTF-8\"?><model unit=\"millimeter\" "
                 "xml:lang=\"en-US\" "
                 "xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\"><metadata "
                 "name=\"Application\">Carbon</metadata><resources><object id=\"1\" "
                 "type=\"model\"><mesh><vertices>";
        for (const auto &p : mesh.pos)
            model << "<vertex x=\"" << p.x << "\" y=\"" << p.y << "\" z=\"" << p.z << "\"/>";
        model << "</vertices><triangles>";
        for (const auto &t : mesh.tris)
            model << "<triangle v1=\"" << t.x << "\" v2=\"" << t.y << "\" v3=\"" << t.z << "\"/>";
        model << "</triangles></mesh></object></resources><build><item "
                 "objectid=\"1\"/></build></model>";
        zip_store(
            out,
            {{"[Content_Types].xml",
              "<?xml version=\"1.0\"?><Types "
              "xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default "
              "Extension=\"rels\" "
              "ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default "
              "Extension=\"model\" "
              "ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/></Types>"},
             {"_rels/.rels",
              "<?xml version=\"1.0\"?><Relationships "
              "xmlns=\"http://schemas.openxmlformats.org/package/2006/"
              "relationships\"><Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" "
              "Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/></"
              "Relationships>"},
             {"3D/3dmodel.model", model.str()}});
    }
    out.close();
    if (!out) {
        std::filesystem::remove(temporary);
        return fail("Export write failed");
    }
    std::error_code ec;
    std::filesystem::create_hard_link(temporary, path, ec);
    std::filesystem::remove(temporary);
    if (ec)
        return fail(ec.message());
    if (error)
        error->clear();
    return true;
}
Mesh load_off(const std::string &path, std::string *error) {
    try {
        std::ifstream file(path);
        std::string token;
        auto next = [&]() {
            while (file >> token) {
                if (token.starts_with('#')) {
                    std::getline(file, token);
                    continue;
                }
                return token;
            }
            throw std::runtime_error("Unexpected end of OFF file");
        };
        if (next() != "OFF")
            throw std::runtime_error("Only plain OFF meshes are supported");
        auto count = [&]() {
            auto text = next();
            size_t end = 0;
            auto v = std::stoull(text, &end);
            if (end != text.size() || v > 20000000)
                throw std::runtime_error("OFF count exceeds limit");
            return size_t(v);
        };
        size_t nv = count(), nf = count();
        count();
        if (nv == 0 || nf == 0)
            throw std::runtime_error("OFF is empty");
        Mesh mesh;
        mesh.verts.resize(nv);
        for (auto &v : mesh.verts) {
            for (int k = 0; k < 3; ++k) {
                auto text = next();
                size_t end = 0;
                v.pos[k] = std::stof(text, &end);
                if (end != text.size() || !std::isfinite(v.pos[k]))
                    throw std::runtime_error("Invalid OFF coordinate");
            }
            v.color = {200, 200, 205, 255};
        }
        for (size_t f = 0; f < nf; ++f) {
            size_t n = count();
            if (n != 3)
                throw std::runtime_error("OFF import currently requires triangulated faces");
            for (int k = 0; k < 3; ++k) {
                auto i = count();
                if (i >= nv)
                    throw std::runtime_error("OFF vertex index outside mesh");
                mesh.indices.push_back(uint32_t(i));
            }
        }
        bounds_normals(mesh);
        return mesh;
    } catch (const std::exception &e) {
        if (error)
            *error = e.what();
        return {};
    }
}

Mesh load_glb(const std::string &path, std::string *error) {
    // glTF 2.0 through the scene importer (import_gltf.cpp, cgltf): bounds,
    // index ranges, cycles, required extensions and finite vertices are
    // validated there; glTF metres / +Y up arrive as millimetres / +Z up.
    ImportSoup soup;
    try {
        if (!load_gltf(path, &soup, error))
            return {};
    } catch (const std::exception &e) {
        if (error)
            *error = e.what();
        return {};
    }
    return std::move(soup.mesh);
}
} // namespace photon
