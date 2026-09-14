#include "alu/jsonio.hpp"
#include "format_io.hpp"
#include "geom/validate.hpp"
#include "primitives.hpp"
#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <unistd.h>
int main(int argc, char **argv) {
    using namespace photon;
    int checks = 0, failures = 0;
    auto check = [&](bool okay, const char *label) {
        ++checks;
        if (!okay) {
            ++failures;
            std::cerr << label << '\n';
        }
    };
    const auto dir = argc > 1 ? std::filesystem::path(argv[1])
                              : std::filesystem::temp_directory_path() /
                                    ("carbon-formats-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    auto mesh = EditMesh::from_mesh(make_box(10, 20, 30));
    std::string error;
    for (auto ext : {".obj", ".off", ".glb", ".3mf"})
        check(save_exchange((dir / (std::string("box") + ext)).string(), mesh, &error), ext);
    check(!save_exchange((dir / "box.off").string(), mesh, &error), "no overwrite");
    auto off = load_off((dir / "box.off").string(), &error);
    check(!off.empty() && off.indices.size() == mesh.tris.size() * 3, "OFF roundtrip");
    auto glb = load_glb((dir / "box.glb").string(), &error);
    check(!glb.empty() && glb.indices.size() == mesh.tris.size() * 3, "GLB roundtrip");
    check(glm::length(glb.bmin - mesh.bmin) < 1e-4f && glm::length(glb.bmax - mesh.bmax) < 1e-4f,
          "GLB units and axes");
    if (!glb.empty())
        check(geom::validate_solids(EditMesh::from_mesh(glb)).ok, "GLB winding");
    std::ofstream(dir / "bad.off") << "OFF\n3 1 0\n0 0 0\n1 0 0\n0 1 0\n3 0 1 99\n";
    check(load_off((dir / "bad.off").string(), &error).empty(), "OFF malformed index");
    std::ofstream(dir / "bad.glb") << "invalid";
    check(load_glb((dir / "bad.glb").string(), &error).empty(), "GLB malformed");
    // Alter a real exported GLB to check scene transforms, resource bounds and
    // malformed authoring inputs through the public loader.
    std::ifstream source(dir / "box.glb", std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(source)), {});
    uint32_t json_size = 0;
    std::memcpy(&json_size, bytes.data() + 12, 4);
    alu::JValue original;
    check(alu::json_parse(bytes.substr(20, json_size), &original, &error),
          "exported GLB JSON parses");
    const std::string original_bin = bytes.substr(28 + json_size);
    auto field = [](alu::JValue &object, const char *key) -> alu::JValue & {
        for (size_t i = 0; i < object.keys.size(); ++i)
            if (object.keys[i] == key)
                return object.array[i];
        return object.set(key, {});
    };
    auto array = [](std::initializer_list<double> values) {
        auto a = alu::JValue::make_array();
        for (double n : values)
            a.push(alu::JValue::of(n));
        return a;
    };
    auto altered = [&](const std::string &name, alu::JValue doc, std::string bin) {
        auto json = alu::json_write(doc);
        while (json.size() % 4)
            json += ' ';
        std::ofstream out(dir / name, std::ios::binary);
        auto u32 = [&](uint32_t n) {
            for (int i = 0; i < 4; ++i)
                out.put(char(n >> (8 * i)));
        };
        u32(0x46546c67);
        u32(2);
        u32(uint32_t(28 + json.size() + bin.size()));
        u32(uint32_t(json.size()));
        u32(0x4e4f534a);
        out << json;
        u32(uint32_t(bin.size()));
        u32(0x004e4942);
        out << bin;
        out.close();
        return load_glb((dir / name).string(), &error);
    };
    auto doc = original;
    field(doc, "nodes").array[0].set("translation", array({1, 2, 3}));
    auto shifted = altered("shift.glb", doc, original_bin);
    check(!shifted.empty() &&
              glm::length(shifted.bmin - mesh.bmin - glm::vec3(1000, -3000, 2000)) < .001f,
          "GLB node translation and unit conversion");
    doc = original;
    field(doc, "nodes").array[0].set("scale", array({-1, 1, 1}));
    auto mirrored = altered("mirror.glb", doc, original_bin);
    check(!mirrored.empty() && geom::validate_solids(EditMesh::from_mesh(mirrored)).ok,
          "GLB reflected node preserves winding");
    doc = original;
    field(doc, "nodes").array[0].set("children", array({0}));
    check(altered("cycle.glb", doc, original_bin).empty(), "GLB cyclic graph rejected");
    doc = original;
    auto required = alu::JValue::make_array();
    required.push(alu::JValue::of("unknown"));
    doc.set("extensionsRequired", required);
    check(altered("extension.glb", doc, original_bin).empty(), "GLB required extension rejected");
    doc = original;
    field(field(doc, "bufferViews").array[0], "byteLength") = alu::JValue::of(1.);
    check(altered("short.glb", doc, original_bin).empty(), "GLB accessor bounds enforced");
    doc = original;
    field(field(doc, "buffers").array[0], "byteLength") = alu::JValue::of(1.);
    check(altered("declared-short.glb", doc, original_bin).empty(),
          "GLB declared buffer length enforced");
    doc = original;
    field(doc, "nodes").array[0].set("scale", array({0, 1, 1}));
    check(altered("singular.glb", doc, original_bin).empty(), "GLB singular transform rejected");
    std::string nan_bin = original_bin;
    uint32_t nan_bits = 0x7fc00000;
    std::memcpy(nan_bin.data(), &nan_bits, 4);
    check(altered("nan.glb", original, nan_bin).empty(), "GLB nonfinite position rejected");
    doc = original;
    constexpr size_t padding = 21 * 1024 * 1024;
    for (auto &view : field(doc, "bufferViews").array) {
        double offset = view.num("byteOffset");
        field(view, "byteOffset") = alu::JValue::of(double(padding) + offset);
    }
    field(field(doc, "buffers").array[0], "byteLength") =
        alu::JValue::of(double(padding + original_bin.size()));
    std::string padded_bin(padding, '\0');
    padded_bin += original_bin;
    check(!altered("large-buffer.glb", doc, std::move(padded_bin)).empty(),
          "GLB byte offsets over twenty megabytes supported");
    std::filesystem::create_symlink(dir / "absent", dir / "link.off");
    check(!save_exchange((dir / "link.off").string(), mesh, &error), "dangling symlink preserved");
    std::ofstream(dir / "huge.off") << "OFF\n3 1 0\n0 0 0\n1e30 0 0\n0 1e30 0\n3 0 1 2\n";
    auto huge = load_off((dir / "huge.off").string(), &error);
    bool finite_normals = !huge.empty();
    for (const auto &vertex : huge.verts)
        for (int axis = 0; axis < 3; ++axis)
            finite_normals &= std::isfinite(vertex.normal[axis]);
    check(finite_normals, "large finite coordinates retain finite normals");
    auto open = mesh;
    open.tris.pop_back();
    open.tri_solid.pop_back();
    open.tri_material.pop_back();
    check(!save_exchange((dir / "open.3mf").string(), open, &error),
          "3MF open geometry fails closed");
    check(!std::filesystem::exists(dir / "open.3mf"), "failed export leaves no document");
    std::cout << "format_io_test: " << checks << " checks, " << failures << " failures\n";
    if (argc < 2)
        std::filesystem::remove_all(dir);
    return failures ? 1 : 0;
}
