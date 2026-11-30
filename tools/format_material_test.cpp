// Headless scene import with materials. Writes small fixtures of every
// format that carries materials and checks what arrives: triangle and
// material counts, linear albedo / metallic / roughness / emission values,
// per-triangle assignment, one object per node, unit scale and up axis, the
// load notes, malformed inputs, and the speed of a large file.
//
//   glTF 2.0  .gltf (base64 buffer + data-URI texture), .glb (embedded image)
//   COLLADA   .dae (centimetres, Y up, lambert / phong / texture, polylist)
//   USD       .usda (metersPerUnit 0.01, Z up, UsdPreviewSurface, GeomSubset,
//             displayColor)
//   3MF       .3mf (inch, basematerials, colorgroup, components, build items)
//   PLY       face colours and vertex colours, the 237-material cap
//   FBX       ASCII 7.4 (centimetres, Y up, lambert / phong)
//   3DM       written with openNURBS (inches, a render material, a layer colour)
#include "edit_mesh.hpp"
#include "format_io.hpp"
#include "materials.hpp"
#include "mesh_import.hpp"
#include "mesh_loader.hpp"
#include "primitives.hpp"
#include "rich_loader.hpp"

#include <miniz.h>
#include <stb_image_write.h>

#ifdef SIXP_HAS_OPENNURBS
#include <opennurbs_public.h>
#endif

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <unistd.h>
#include <vector>

using namespace photon;
namespace fs = std::filesystem;

static int checks = 0, fails = 0;
#define CHECK(cond, msg)                                                         \
    do {                                                                         \
        ++checks;                                                                \
        if (!(cond)) {                                                           \
            ++fails;                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
        }                                                                        \
    } while (0)

static void write_file(const fs::path& p, const std::string& s) {
    std::ofstream(p, std::ios::binary) << s;
}
static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }
static bool near3(glm::vec3 a, glm::vec3 b, float eps = 1e-4f) {
    return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}
static bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }
static float lin(int srgb8) { return srgb8_to_linear((uint8_t)srgb8); }

static std::string base64(const std::string& in) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8) | (uint8_t)in[i + 2];
        out += {t[v >> 18], t[(v >> 12) & 63], t[(v >> 6) & 63], t[v & 63]};
    }
    if (i + 1 == in.size()) {
        const uint32_t v = (uint8_t)in[i] << 16;
        out += {t[v >> 18], t[(v >> 12) & 63], '=', '='};
    } else if (i + 2 == in.size()) {
        const uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8);
        out += {t[v >> 18], t[(v >> 12) & 63], t[(v >> 6) & 63], '='};
    }
    return out;
}

static std::string png_bytes(int w, int h, const std::vector<uint8_t>& rgba) {
    std::string out;
    stbi_write_png_to_func(
        [](void* ctx, void* data, int size) { static_cast<std::string*>(ctx)->append((const char*)data, (size_t)size); },
        &out, w, h, 4, rgba.data(), w * 4);
    return out;
}

template <class T>
static void put(std::string& buf, T v) {
    buf.append(reinterpret_cast<const char*>(&v), sizeof v);
}

// A cube [0, s]^3, outward counter-clockwise: 8 corners, 12 triangles.
static const uint32_t kCubeTris[36] = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
                                       3, 7, 6, 3, 6, 2, 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5};
static glm::vec3 cube_corner(int i, float s) {
    static const int c[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
    return glm::vec3((float)c[i][0], (float)c[i][1], (float)c[i][2]) * s;
}

// Bounds of the triangles of one object of a welded mesh.
static void solid_bounds(const EditMesh& m, uint32_t solid, glm::vec3* lo, glm::vec3* hi) {
    *lo = glm::vec3(1e30f);
    *hi = glm::vec3(-1e30f);
    for (size_t t = 0; t < m.tris.size(); ++t)
        if (m.tri_solid[t] == solid)
            for (int k = 0; k < 3; ++k) {
                *lo = glm::min(*lo, m.pos[m.tris[t][k]]);
                *hi = glm::max(*hi, m.pos[m.tris[t][k]]);
            }
}
static std::map<uint8_t, size_t> material_histogram(const EditMesh& m) {
    std::map<uint8_t, size_t> h;
    for (uint8_t id : m.tri_material) ++h[id];
    return h;
}
static const ImportedMaterial* named(const std::vector<ImportedMaterial>& table, const std::string& name) {
    for (const ImportedMaterial& m : table)
        if (m.name == name) return &m;
    return nullptr;
}
static uint8_t id_of(const std::vector<ImportedMaterial>& table, const std::string& name) {
    for (size_t i = 0; i < table.size(); ++i)
        if (table[i].name == name) return (uint8_t)(kMaterialCount + i);
    return 0;
}
// The material every triangle of a solid wears, or 255 when mixed.
static uint8_t solid_material(const EditMesh& m, uint32_t solid) {
    int id = -1;
    for (size_t t = 0; t < m.tris.size(); ++t)
        if (m.tri_solid[t] == solid) {
            if (id < 0) id = m.tri_material[t];
            else if (id != m.tri_material[t]) return 255;
        }
    return id < 0 ? 255 : (uint8_t)id;
}
// The solid whose bounds start at `lo` (within 1e-2).
static int solid_at(const EditMesh& m, glm::vec3 lo_want) {
    for (uint32_t s = 0; s < m.solid_count; ++s) {
        glm::vec3 lo, hi;
        solid_bounds(m, s, &lo, &hi);
        if (near3(lo, lo_want, 1e-2f)) return (int)s;
    }
    return -1;
}

// ---------------------------------------------------------------------------
// glTF: a JSON document over one buffer (cube positions + indices, then
// optional images), as .gltf with data URIs or as .glb with a BIN chunk.
struct GltfFixture {
    std::string bin;   // the buffer
    size_t pos_off = 0, idx_off = 96, img_off = 0, img_len = 0, mr_off = 0, mr_len = 0;
};

static GltfFixture gltf_buffer(const std::string& png, const std::string& mr_png) {
    GltfFixture f;
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 p = cube_corner(i, 0.1f); // 100 mm
        put(f.bin, p.x);
        put(f.bin, p.y);
        put(f.bin, p.z);
    }
    for (uint32_t i : kCubeTris) put(f.bin, (uint16_t)i);
    while (f.bin.size() % 4) f.bin.push_back('\0');
    f.img_off = f.bin.size();
    f.bin += png;
    f.img_len = png.size();
    while (f.bin.size() % 4) f.bin.push_back('\0');
    f.mr_off = f.bin.size();
    f.bin += mr_png;
    f.mr_len = mr_png.size();
    while (f.bin.size() % 4) f.bin.push_back('\0');
    return f;
}

// Three nodes: "red" (a dielectric), "blue" (a metal glowing through
// KHR_materials_emissive_strength) under a scaled, translated parent, and
// "tex" (a base-colour texture times its factor, and a metallic-roughness
// texture). Images come from data URIs (.gltf) or buffer views (.glb).
static std::string gltf_json(const GltfFixture& f, bool glb, const std::string& png, const std::string& mr_png) {
    const std::string buffer_uri =
        glb ? std::string() : ",\"uri\":\"data:application/octet-stream;base64," + base64(f.bin) + "\"";
    std::string images;
    if (glb)
        images = "{\"bufferView\":2,\"mimeType\":\"image/png\"},{\"bufferView\":3,\"mimeType\":\"image/png\"}";
    else
        images = "{\"uri\":\"data:image/png;base64," + base64(png) + "\"},{\"uri\":\"data:image/png;base64," +
                 base64(mr_png) + "\"}";
    char views[512];
    std::snprintf(views, sizeof views,
                  "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":96},"
                  "{\"buffer\":0,\"byteOffset\":96,\"byteLength\":72},"
                  "{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu},"
                  "{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu}",
                  f.img_off, f.img_len, f.mr_off, f.mr_len);
    return std::string("{\"asset\":{\"version\":\"2.0\",\"generator\":\"carbon test\"},") +
           "\"extensionsUsed\":[\"KHR_materials_emissive_strength\"],"
           "\"scene\":0,\"scenes\":[{\"nodes\":[0,1,3]}],"
           "\"nodes\":["
           "{\"name\":\"red\",\"mesh\":0},"
           "{\"name\":\"parent\",\"translation\":[0.5,0,0],\"scale\":[2,2,2],\"children\":[2]},"
           "{\"name\":\"blue\",\"mesh\":1,\"translation\":[0,0.1,0]},"
           "{\"name\":\"tex\",\"mesh\":2,\"translation\":[-0.5,0,0]}],"
           "\"meshes\":["
           "{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"material\":0}]},"
           "{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"material\":1}]},"
           "{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"material\":2}]}],"
           "\"materials\":["
           "{\"name\":\"Red Paint\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.8,0.1,0.05,1],"
           "\"metallicFactor\":0,\"roughnessFactor\":0.4}},"
           "{\"name\":\"Blue Metal\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.1,0.2,0.9,1],"
           "\"metallicFactor\":1,\"roughnessFactor\":0.25},\"emissiveFactor\":[0.5,0.25,0],"
           "\"extensions\":{\"KHR_materials_emissive_strength\":{\"emissiveStrength\":2}}},"
           "{\"name\":\"Textured\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.5,1,0.8,1],"
           "\"baseColorTexture\":{\"index\":0},\"metallicRoughnessTexture\":{\"index\":1}}}],"
           "\"textures\":[{\"source\":0},{\"source\":1}],"
           "\"images\":[" + images + "],"
           "\"accessors\":["
           "{\"bufferView\":0,\"componentType\":5126,\"count\":8,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[0.1,0.1,0.1]},"
           "{\"bufferView\":1,\"componentType\":5123,\"count\":36,\"type\":\"SCALAR\"}],"
           "\"bufferViews\":[" + views + "],"
           "\"buffers\":[{\"byteLength\":" + std::to_string(f.bin.size()) + buffer_uri + "}]}";
}

// A stored (uncompressed) ZIP whose file data start on 64-byte boundaries,
// as USDZ requires: the padding rides in an extra field.
static std::string usdz_package(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string out, central;
    for (const auto& [name, data] : files) {
        const uint32_t crc = (uint32_t)mz_crc32(MZ_CRC32_INIT, (const unsigned char*)data.data(), data.size());
        const uint32_t at = (uint32_t)out.size();
        const size_t bare = at + 30 + name.size() + 4;
        const uint16_t pad = (uint16_t)((64 - bare % 64) % 64);
        put(out, (uint32_t)0x04034b50);
        put(out, (uint16_t)20);
        put(out, (uint16_t)0);
        put(out, (uint16_t)0); // stored
        put(out, (uint16_t)0);
        put(out, (uint16_t)0);
        put(out, crc);
        put(out, (uint32_t)data.size());
        put(out, (uint32_t)data.size());
        put(out, (uint16_t)name.size());
        put(out, (uint16_t)(4 + pad));
        out += name;
        put(out, (uint16_t)0x1986);
        put(out, pad);
        out.append(pad, '\0');
        out += data;
        put(central, (uint32_t)0x02014b50);
        put(central, (uint16_t)20);
        put(central, (uint16_t)20);
        put(central, (uint16_t)0);
        put(central, (uint16_t)0);
        put(central, (uint16_t)0);
        put(central, (uint16_t)0);
        put(central, crc);
        put(central, (uint32_t)data.size());
        put(central, (uint32_t)data.size());
        put(central, (uint16_t)name.size());
        put(central, (uint16_t)0);
        put(central, (uint16_t)0);
        put(central, (uint16_t)0);
        put(central, (uint16_t)0);
        put(central, (uint32_t)0);
        put(central, at);
        central += name;
    }
    const uint32_t cd_at = (uint32_t)out.size();
    out += central;
    put(out, (uint32_t)0x06054b50);
    put(out, (uint16_t)0);
    put(out, (uint16_t)0);
    put(out, (uint16_t)files.size());
    put(out, (uint16_t)files.size());
    put(out, (uint32_t)central.size());
    put(out, cd_at);
    put(out, (uint16_t)0);
    return out;
}

static std::string glb_file(std::string json, const std::string& bin) {
    while (json.size() % 4) json += ' ';
    std::string out;
    put(out, (uint32_t)0x46546c67);
    put(out, (uint32_t)2);
    put(out, (uint32_t)(28 + json.size() + bin.size()));
    put(out, (uint32_t)json.size());
    put(out, (uint32_t)0x4e4f534a);
    out += json;
    put(out, (uint32_t)bin.size());
    put(out, (uint32_t)0x004e4942);
    out += bin;
    return out;
}

static void check_gltf(const fs::path& file, const char* label) {
    std::string err, note;
    EditMesh m;
    const bool ok = load_rich(file.string(), &m, &err, &note);
    std::string what = std::string(label) + " loads";
    CHECK(ok && err.empty(), what.c_str());
    if (!ok) {
        std::fprintf(stderr, "  %s: %s\n", label, err.c_str());
        return;
    }
    CHECK(m.tris.size() == 36, "three cubes of twelve triangles");
    CHECK(m.solid_count == 3, "one object per mesh node");
    CHECK(m.imported_materials.size() == 3, "three materials imported");
    const ImportedMaterial* red = named(m.imported_materials, "Red Paint");
    const ImportedMaterial* blue = named(m.imported_materials, "Blue Metal");
    const ImportedMaterial* tex = named(m.imported_materials, "Textured");
    CHECK(red && blue && tex, "material names as written");
    if (!red || !blue || !tex) return;
    CHECK(near3(red->albedo, {0.8f, 0.1f, 0.05f}) && near(red->metallic, 0.0f) && near(red->roughness, 0.4f),
          "baseColorFactor is linear albedo; metallic and roughness factors");
    CHECK(near3(blue->albedo, {0.1f, 0.2f, 0.9f}) && near(blue->metallic, 1.0f) && near(blue->roughness, 0.25f),
          "a metal keeps its factors");
    CHECK(near3(blue->emission, {1.0f, 0.5f, 0.0f}), "emissiveFactor times KHR_materials_emissive_strength");
    // Texture: two white and two red pixels, mean linear (1, 0.5, 0.5), times
    // the factor (0.5, 1, 0.8). Metallic-roughness: green 255/0, blue 0/255
    // (raw data, not sRGB-decoded): roughness 0.5, metallic 0.5.
    CHECK(tex->texture_state == ImportedTexture::Flattened && near3(tex->albedo, {0.5f, 0.5f, 0.4f}, 2e-3f),
          "baseColorTexture mean times baseColorFactor");
    CHECK(near(tex->roughness, 0.5f, 2e-3f) && near(tex->metallic, 0.5f, 2e-3f),
          "metallicRoughnessTexture means (raw green / blue) times the factors");
    CHECK(has(note, "2 TEXTURES SHOWN AS AVERAGE COLOR"), "the note names the flattened textures");
    // Placement: metres -> mm, +Y up -> +Z up: (x, y, z) -> (1000x, -1000z, 1000y).
    const int s_red = solid_at(m, {0.0f, -100.0f, 0.0f});
    const int s_blue = solid_at(m, {500.0f, -200.0f, 200.0f});
    const int s_tex = solid_at(m, {-500.0f, -100.0f, 0.0f});
    CHECK(s_red >= 0 && s_blue >= 0 && s_tex >= 0, "metres to millimetres, +Y up to +Z up, node hierarchy");
    if (s_blue >= 0) {
        glm::vec3 lo, hi;
        solid_bounds(m, (uint32_t)s_blue, &lo, &hi);
        CHECK(near3(hi - lo, glm::vec3(200.0f), 1e-2f), "the parent's scale reaches the child");
    }
    if (s_red >= 0 && s_blue >= 0 && s_tex >= 0) {
        CHECK(solid_material(m, (uint32_t)s_red) == id_of(m.imported_materials, "Red Paint") &&
                  solid_material(m, (uint32_t)s_blue) == id_of(m.imported_materials, "Blue Metal") &&
                  solid_material(m, (uint32_t)s_tex) == id_of(m.imported_materials, "Textured"),
              "every triangle wears its primitive's material");
    }
}

// ---------------------------------------------------------------------------

int main() {
    const fs::path dir = fs::temp_directory_path() / ("carbon-format-material-" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir / "maps");

    // Textures shared by the fixtures.
    const std::string checker = png_bytes(2, 2, {255, 255, 255, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 255, 255, 255});
    const std::string mr = png_bytes(2, 2, {0, 255, 0, 255, 0, 0, 255, 255, 0, 255, 0, 255, 0, 0, 255, 255});
    write_file(dir / "maps" / "checker.png", checker);

    // --- glTF ---------------------------------------------------------------
    {
        const GltfFixture f = gltf_buffer(checker, mr);
        write_file(dir / "parts.gltf", gltf_json(f, false, checker, mr));
        write_file(dir / "parts.glb", glb_file(gltf_json(f, true, checker, mr), f.bin));
        check_gltf(dir / "parts.gltf", ".gltf with a base64 buffer and data-URI images");
        check_gltf(dir / "parts.glb", ".glb with buffer-view images");
        // The soup path (load_mesh) keeps the materials too.
        std::string err, note;
        const Mesh soup = load_mesh((dir / "parts.glb").string(), &err, &note);
        CHECK(soup.triangle_count() == 36 && soup.materials.size() == 3 && soup.tri_material.size() == 36,
              "load_mesh keeps glTF materials per triangle");
        // An external .bin beside the .gltf, and a missing one.
        write_file(dir / "split.bin", f.bin);
        std::string json = gltf_json(f, true, checker, mr);
        const std::string key = "{\"byteLength\":" + std::to_string(f.bin.size());
        json.replace(json.find(key), key.size(), key + ",\"uri\":\"split.bin\"");
        write_file(dir / "split.gltf", json);
        EditMesh m;
        CHECK(load_rich((dir / "split.gltf").string(), &m, &err, &note) && m.tris.size() == 36,
              ".gltf with an external .bin");
        fs::remove(dir / "split.bin");
        CHECK(!load_rich((dir / "split.gltf").string(), &m, &err, &note) && !err.empty(),
              "a missing .bin fails with a reason");
        // Draco is refused by name.
        std::string draco = gltf_json(f, true, checker, mr);
        draco.insert(1, "\"extensionsRequired\":[\"KHR_draco_mesh_compression\"],");
        write_file(dir / "draco.glb", glb_file(draco, f.bin));
        CHECK(!load_rich((dir / "draco.glb").string(), &m, &err, &note) && has(err, "Draco"),
              "Draco-compressed glTF is refused by name");
        // A missing texture falls back to the factor and is named.
        std::string missing = gltf_json(f, false, checker, mr);
        const size_t img = missing.find("{\"uri\":\"data:image/png");
        missing.replace(img, missing.find('}', img) - img + 1, "{\"uri\":\"nowhere.png\"}");
        write_file(dir / "missing.gltf", missing);
        CHECK(load_rich((dir / "missing.gltf").string(), &m, &err, &note), "a missing texture never fails a load");
        const ImportedMaterial* t = named(m.imported_materials, "Textured");
        CHECK(t && t->texture_state == ImportedTexture::Missing && near3(t->albedo, {0.5f, 1.0f, 0.8f}),
              "a missing base colour texture leaves the factor");
        CHECK(has(note, "TEXTURE NOT READ: nowhere.png"), "the note names the missing texture");
    }

    // Cube corners as text in source units and the six outward quads.
    auto corners_text = [](float s, const char* sep, const char* open, const char* close) {
        std::string out;
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 p = cube_corner(i, s);
            char b[96];
            std::snprintf(b, sizeof b, "%s%s%g%s%g%s%g%s", i ? sep : "", open, p.x, open[0] == '(' ? ", " : " ",
                          p.y, open[0] == '(' ? ", " : " ", p.z, close);
            out += b;
        }
        return out;
    };
    static const int kQuads[6][4] = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4},
                                     {3, 7, 6, 2}, {0, 4, 7, 3}, {1, 2, 6, 5}};

    // --- COLLADA --------------------------------------------------------------
    {
        // Centimetres, Y up. Node A wears two materials through bind_material
        // (bottom and top as <triangles>, the sides as a quad <polylist>);
        // node C (a matrix-translated parent, then rotate and scale) wears a
        // texture.
        std::string tris, quads;
        for (int i = 0; i < 12; ++i) tris += std::to_string(kCubeTris[i]) + " ";
        for (int f = 2; f < 6; ++f)
            for (int k = 0; k < 4; ++k) quads += std::to_string(kQuads[f][k]) + " ";
        const std::string dae =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<COLLADA xmlns=\"http://www.collada.org/2005/11/COLLADASchema\" version=\"1.4.1\">\n"
            "<asset><unit name=\"centimeter\" meter=\"0.01\"/><up_axis>Y_UP</up_axis></asset>\n"
            "<library_images><image id=\"checker-img\"><init_from>maps/checker.png</init_from></image></library_images>\n"
            "<library_effects>\n"
            "<effect id=\"red-fx\"><profile_COMMON><technique sid=\"common\"><lambert>"
            "<diffuse><color>0.8 0.1 0.05 1</color></diffuse></lambert></technique></profile_COMMON></effect>\n"
            "<effect id=\"glow-fx\"><profile_COMMON><technique sid=\"common\"><phong>"
            "<emission><color>1 0.5 0 1</color></emission><diffuse><color>0.1 0.2 0.9 1</color></diffuse>"
            "<specular><color>0.5 0.5 0.5 1</color></specular><shininess><float>50</float></shininess>"
            "</phong></technique></profile_COMMON></effect>\n"
            "<effect id=\"tex-fx\"><profile_COMMON>"
            "<newparam sid=\"checker-surface\"><surface type=\"2D\"><init_from>checker-img</init_from></surface></newparam>"
            "<newparam sid=\"checker-sampler\"><sampler2D><source>checker-surface</source></sampler2D></newparam>"
            "<technique sid=\"common\"><blinn><diffuse><texture texture=\"checker-sampler\" texcoord=\"UVMap\"/></diffuse>"
            "<transparent opaque=\"A_ONE\"><color>0 0 0 1</color></transparent><transparency><float>0.5</float></transparency>"
            "</blinn></technique></profile_COMMON></effect>\n"
            "</library_effects>\n"
            "<library_materials>"
            "<material id=\"red-mat\" name=\"Red Paint\"><instance_effect url=\"#red-fx\"/></material>"
            "<material id=\"glow-mat\" name=\"Glow\"><instance_effect url=\"#glow-fx\"/></material>"
            "<material id=\"tex-mat\" name=\"Checker\"><instance_effect url=\"#tex-fx\"/></material>"
            "</library_materials>\n"
            "<library_geometries><geometry id=\"cube-geom\" name=\"cube\"><mesh>\n"
            "<source id=\"cube-pos\"><float_array id=\"cube-pos-array\" count=\"24\">" + corners_text(10.0f, " ", "", "") +
            "</float_array><technique_common><accessor source=\"#cube-pos-array\" count=\"8\" stride=\"3\">"
            "<param name=\"X\" type=\"float\"/><param name=\"Y\" type=\"float\"/><param name=\"Z\" type=\"float\"/>"
            "</accessor></technique_common></source>\n"
            "<vertices id=\"cube-verts\"><input semantic=\"POSITION\" source=\"#cube-pos\"/></vertices>\n"
            "<triangles material=\"sym-a\" count=\"4\"><input semantic=\"VERTEX\" source=\"#cube-verts\" offset=\"0\"/>"
            "<p>" + tris + "</p></triangles>\n"
            "<polylist material=\"sym-b\" count=\"4\"><input semantic=\"VERTEX\" source=\"#cube-verts\" offset=\"0\"/>"
            "<vcount>4 4 4 4</vcount><p>" + quads + "</p></polylist>\n"
            "</mesh></geometry></library_geometries>\n"
            "<library_visual_scenes><visual_scene id=\"scene\">\n"
            "<node id=\"A\" name=\"A\"><translate>0 0 0</translate>"
            "<instance_geometry url=\"#cube-geom\"><bind_material><technique_common>"
            "<instance_material symbol=\"sym-a\" target=\"#red-mat\"/><instance_material symbol=\"sym-b\" target=\"#glow-mat\"/>"
            "</technique_common></bind_material></instance_geometry></node>\n"
            "<node id=\"B\" name=\"B\"><matrix>1 0 0 20 0 1 0 0 0 0 1 0 0 0 0 1</matrix>"
            "<node id=\"C\" name=\"C\"><rotate>0 0 1 90</rotate><scale>2 2 2</scale>"
            "<instance_geometry url=\"#cube-geom\"><bind_material><technique_common>"
            "<instance_material symbol=\"sym-a\" target=\"#tex-mat\"/><instance_material symbol=\"sym-b\" target=\"#tex-mat\"/>"
            "</technique_common></bind_material></instance_geometry></node></node>\n"
            "</visual_scene></library_visual_scenes>\n"
            "<scene><instance_visual_scene url=\"#scene\"/></scene>\n"
            "</COLLADA>\n";
        write_file(dir / "parts.dae", dae);
        std::string err, note;
        EditMesh m;
        const bool ok = load_rich((dir / "parts.dae").string(), &m, &err, &note);
        CHECK(ok, "a COLLADA document loads");
        if (!ok) std::fprintf(stderr, "  dae: %s\n", err.c_str());
        CHECK(m.tris.size() == 24 && m.solid_count == 2, "two cubes: one object per node instance");
        CHECK(m.imported_materials.size() == 3, "three bound materials imported");
        const ImportedMaterial* red = named(m.imported_materials, "Red Paint");
        const ImportedMaterial* glow = named(m.imported_materials, "Glow");
        const ImportedMaterial* tex = named(m.imported_materials, "Checker");
        CHECK(red && glow && tex, "COLLADA material names");
        if (red && glow && tex) {
            CHECK(near3(red->albedo, {0.8f, 0.1f, 0.05f}) && near(red->roughness, 1.0f) && red->metallic == 0.0f,
                  "lambert: diffuse colour, fully rough");
            CHECK(near3(glow->albedo, {0.1f, 0.2f, 0.9f}) && near3(glow->emission, {1.0f, 0.5f, 0.0f}),
                  "phong: diffuse and emission colours");
            CHECK(near(glow->roughness, std::sqrt(2.0f / 52.0f)), "shininess 50 as roughness");
            CHECK(tex->texture_state == ImportedTexture::Flattened && near3(tex->albedo, {1.0f, 0.5f, 0.5f}, 2e-3f),
                  "a diffuse texture through sampler and surface becomes its mean");
            CHECK(near(tex->opacity, 0.5f), "transparent A_ONE times transparency");
        }
        // Centimetres -> mm, Y up -> Z up: (x, y, z) -> (10x, -10z, 10y).
        const int a = solid_at(m, {0.0f, -100.0f, 0.0f});
        const int c = solid_at(m, {0.0f, -200.0f, 0.0f});
        CHECK(a >= 0 && c >= 0, "unit meter and up_axis convert; matrix, rotate and scale compose");
        if (a >= 0 && c >= 0) {
            glm::vec3 lo, hi;
            solid_bounds(m, (uint32_t)c, &lo, &hi);
            CHECK(near3(hi, {200.0f, 0.0f, 200.0f}, 1e-2f), "the rotated, scaled instance lands where COLLADA puts it");
            size_t n_red = 0, n_glow = 0;
            for (size_t t = 0; t < m.tris.size(); ++t)
                if (m.tri_solid[t] == (uint32_t)a) {
                    n_red += m.tri_material[t] == id_of(m.imported_materials, "Red Paint");
                    n_glow += m.tri_material[t] == id_of(m.imported_materials, "Glow");
                }
            CHECK(n_red == 4 && n_glow == 8, "per-primitive materials: triangles red, polylist glowing");
            CHECK(solid_material(m, (uint32_t)c) == id_of(m.imported_materials, "Checker"),
                  "the second instance binds its own material");
        }
        CHECK(has(note, "TEXTURE SHOWN AS ITS AVERAGE COLOR"), "the note names the flattened texture");
        // instance_node (SketchUp components): one library node placed twice,
        // in inches with Z up.
        std::string inst = dae;
        inst.replace(inst.find("<unit name=\"centimeter\" meter=\"0.01\"/><up_axis>Y_UP</up_axis>"),
                     std::strlen("<unit name=\"centimeter\" meter=\"0.01\"/><up_axis>Y_UP</up_axis>"),
                     "<unit name=\"inch\" meter=\"0.0254\"/><up_axis>Z_UP</up_axis>");
        const size_t vs0 = inst.find("<library_visual_scenes>");
        const size_t vs1 = inst.find("</library_visual_scenes>") + std::strlen("</library_visual_scenes>");
        inst.replace(vs0, vs1 - vs0,
                     "<library_nodes><node id=\"part\"><instance_geometry url=\"#cube-geom\"><bind_material>"
                     "<technique_common><instance_material symbol=\"sym-a\" target=\"#red-mat\"/>"
                     "<instance_material symbol=\"sym-b\" target=\"#red-mat\"/></technique_common></bind_material>"
                     "</instance_geometry></node></library_nodes>"
                     "<library_visual_scenes><visual_scene id=\"scene\">"
                     "<node id=\"p1\"><instance_node url=\"#part\"/></node>"
                     "<node id=\"p2\"><translate>20 0 0</translate><instance_node url=\"#part\"/></node>"
                     "</visual_scene></library_visual_scenes>");
        write_file(dir / "inst.dae", inst);
        CHECK(load_rich((dir / "inst.dae").string(), &m, &err, &note) && m.solid_count == 2 && m.tris.size() == 24 &&
                  solid_at(m, {0.0f, 0.0f, 0.0f}) >= 0 && solid_at(m, {508.0f, 0.0f, 0.0f}) >= 0 &&
                  near3(m.bmax, {508.0f + 254.0f, 254.0f, 254.0f}, 1e-2f),
              "instance_node places a library node twice; inches with Z up");
        write_file(dir / "broken.dae", "<COLLADA><library_geometries>");
        CHECK(!load_rich((dir / "broken.dae").string(), &m, &err, &note) && !err.empty(),
              "malformed COLLADA fails with a reason");
    }

    // --- USD ------------------------------------------------------------------
    {
        std::string fvi;
        for (int f = 0; f < 6; ++f)
            for (int k = 0; k < 4; ++k) fvi += (fvi.empty() ? "" : ", ") + std::to_string(kQuads[f][k]);
        const std::string points = corners_text(10.0f, ", ", "(", ")");
        const std::string usda =
            "#usda 1.0\n"
            "(\n    defaultPrim = \"World\"\n    metersPerUnit = 0.01\n    upAxis = \"Z\"\n)\n\n"
            "def Xform \"World\"\n{\n"
            "    def Xform \"Left\"\n    {\n"
            "        double3 xformOp:translate = (0, 0, 0)\n"
            "        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n"
            "        def Mesh \"Box\" (\n            prepend apiSchemas = [\"MaterialBindingAPI\"]\n        )\n        {\n"
            "            int[] faceVertexCounts = [4, 4, 4, 4, 4, 4]\n"
            "            int[] faceVertexIndices = [" + fvi + "]\n"
            "            point3f[] points = [" + points + "]\n"
            "            rel material:binding = </World/Looks/Red>\n"
            "            uniform token subsetFamily:materialBind:familyType = \"nonOverlapping\"\n"
            "            def GeomSubset \"Top\" (\n                prepend apiSchemas = [\"MaterialBindingAPI\"]\n            )\n            {\n"
            "                uniform token elementType = \"face\"\n"
            "                uniform token familyName = \"materialBind\"\n"
            "                int[] indices = [1]\n"
            "                rel material:binding = </World/Looks/Glow>\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "    def Xform \"Right\"\n    {\n"
            "        double3 xformOp:translate = (20, 0, 0)\n"
            "        double3 xformOp:scale = (2, 2, 2)\n"
            "        uniform token[] xformOpOrder = [\"xformOp:translate\", \"xformOp:scale\"]\n"
            "        def Mesh \"Box\"\n        {\n"
            "            int[] faceVertexCounts = [4, 4, 4, 4, 4, 4]\n"
            "            int[] faceVertexIndices = [" + fvi + "]\n"
            "            point3f[] points = [" + points + "]\n"
            "            color3f[] primvars:displayColor = [(0.2, 0.6, 0.1)] (\n                interpolation = \"constant\"\n            )\n"
            "        }\n"
            "    }\n"
            "    def Scope \"Looks\"\n    {\n"
            "        def Material \"Red\"\n        {\n"
            "            token outputs:surface.connect = </World/Looks/Red/Surface.outputs:surface>\n"
            "            def Shader \"Surface\"\n            {\n"
            "                uniform token info:id = \"UsdPreviewSurface\"\n"
            "                color3f inputs:diffuseColor = (0.8, 0.1, 0.05)\n"
            "                float inputs:metallic = 0.3\n"
            "                float inputs:roughness = 0.6\n"
            "                float inputs:opacity = 0.9\n"
            "                token outputs:surface\n"
            "            }\n"
            "        }\n"
            "        def Material \"Glow\"\n        {\n"
            "            token outputs:surface.connect = </World/Looks/Glow/Surface.outputs:surface>\n"
            "            def Shader \"Surface\"\n            {\n"
            "                uniform token info:id = \"UsdPreviewSurface\"\n"
            "                color3f inputs:diffuseColor = (0.1, 0.2, 0.9)\n"
            "                color3f inputs:emissiveColor = (1, 0.5, 0)\n"
            "                float inputs:metallic = 1\n"
            "                float inputs:roughness = 0.25\n"
            "                token outputs:surface\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n";
        write_file(dir / "parts.usda", usda);
        std::string err, note;
        EditMesh m;
        const bool ok = load_rich((dir / "parts.usda").string(), &m, &err, &note);
        CHECK(ok, "a USDA stage loads");
        if (!ok) std::fprintf(stderr, "  usda: %s\n", err.c_str());
        CHECK(m.tris.size() == 24 && m.solid_count == 2, "two triangulated boxes, one object per mesh prim");
        CHECK(m.imported_materials.size() == 3, "two UsdPreviewSurface materials and one displayColor");
        const ImportedMaterial* red = named(m.imported_materials, "Red");
        const ImportedMaterial* glow = named(m.imported_materials, "Glow");
        CHECK(red && glow, "USD material names");
        if (red && glow) {
            CHECK(near3(red->albedo, {0.8f, 0.1f, 0.05f}) && near(red->metallic, 0.3f) &&
                      near(red->roughness, 0.6f) && near(red->opacity, 0.9f),
                  "UsdPreviewSurface diffuseColor, metallic, roughness, opacity");
            CHECK(near3(glow->emission, {1.0f, 0.5f, 0.0f}) && near(glow->metallic, 1.0f) && near(glow->roughness, 0.25f),
                  "UsdPreviewSurface emissiveColor");
        }
        const int left = solid_at(m, {0.0f, 0.0f, 0.0f});
        const int right = solid_at(m, {200.0f, 0.0f, 0.0f});
        CHECK(left >= 0 && right >= 0, "metersPerUnit 0.01 to millimetres, Z up kept, xformOps applied");
        if (left >= 0 && right >= 0) {
            glm::vec3 lo, hi;
            solid_bounds(m, (uint32_t)right, &lo, &hi);
            CHECK(near3(hi, {400.0f, 200.0f, 200.0f}, 1e-2f), "translate then scale");
            size_t n_red = 0, n_glow = 0;
            for (size_t t = 0; t < m.tris.size(); ++t)
                if (m.tri_solid[t] == (uint32_t)left) {
                    n_red += m.tri_material[t] == id_of(m.imported_materials, "Red");
                    n_glow += m.tri_material[t] == id_of(m.imported_materials, "Glow");
                }
            CHECK(n_red == 10 && n_glow == 2, "a GeomSubset binds its face's material");
            const uint8_t rid = solid_material(m, (uint32_t)right);
            const ImportedMaterial* dc = imported_material(m.imported_materials, rid);
            CHECK(dc && near3(dc->albedo, {0.2f, 0.6f, 0.1f}, 1e-3f), "displayColor where no material is bound");
        }
        // No metersPerUnit: the USD fallback (centimetres), named in the note.
        std::string bare = usda;
        bare.erase(bare.find("    metersPerUnit = 0.01\n"), std::strlen("    metersPerUnit = 0.01\n"));
        write_file(dir / "bare.usda", bare);
        CHECK(load_rich((dir / "bare.usda").string(), &m, &err, &note) && solid_at(m, {200.0f, 0.0f, 0.0f}) >= 0 &&
                  has(note, "metersPerUnit"),
              "unauthored metersPerUnit reads as centimetres and says so");
        // A reference to a prim of another layer is composed (the referencing
        // prim adds its own translate).
        const std::string lib =
            "#usda 1.0\n(\n    defaultPrim = \"Box\"\n)\n"
            "def Mesh \"Box\"\n{\n"
            "    int[] faceVertexCounts = [4, 4, 4, 4, 4, 4]\n"
            "    int[] faceVertexIndices = [" + fvi + "]\n"
            "    point3f[] points = [" + points + "]\n"
            "    color3f[] primvars:displayColor = [(0.9, 0.3, 0.1)]\n"
            "}\n";
        write_file(dir / "lib.usda", lib);
        write_file(dir / "ref.usda",
                   "#usda 1.0\n(\n    metersPerUnit = 0.001\n    upAxis = \"Z\"\n)\n"
                   "def \"Placed\" (\n    prepend references = @./lib.usda@</Box>\n)\n{\n"
                   "    double3 xformOp:translate = (50, 0, 0)\n"
                   "    uniform token[] xformOpOrder = [\"xformOp:translate\"]\n}\n");
        const bool rok = load_rich((dir / "ref.usda").string(), &m, &err, &note);
        CHECK(rok && m.tris.size() == 12 && near3(m.bmin, {50.0f, 0.0f, 0.0f}, 1e-2f) &&
                  near3(m.bmax, {60.0f, 10.0f, 10.0f}, 1e-2f),
              "a USD reference to another layer is composed and placed");
        if (!rok) std::fprintf(stderr, "  ref.usda: %s\n", err.c_str());
        // A .usdz package (metres, Y up) whose material reads a texture held
        // inside the package.
        std::string st;
        for (int i = 0; i < 6; ++i) st += std::string(i ? ", " : "") + "(0, 0), (1, 0), (1, 1), (0, 1)";
        const std::string tex_usda =
            "#usda 1.0\n(\n    defaultPrim = \"Root\"\n    metersPerUnit = 1\n    upAxis = \"Y\"\n)\n"
            "def Xform \"Root\"\n{\n"
            "    def Mesh \"Box\" (\n        prepend apiSchemas = [\"MaterialBindingAPI\"]\n    )\n    {\n"
            "        int[] faceVertexCounts = [4, 4, 4, 4, 4, 4]\n"
            "        int[] faceVertexIndices = [" + fvi + "]\n"
            "        point3f[] points = [" + corners_text(0.1f, ", ", "(", ")") + "]\n"
            "        texCoord2f[] primvars:st = [" + st + "] (\n            interpolation = \"faceVarying\"\n        )\n"
            "        rel material:binding = </Root/Looks/Tex>\n"
            "    }\n"
            "    def Scope \"Looks\"\n    {\n"
            "        def Material \"Tex\"\n        {\n"
            "            token outputs:surface.connect = </Root/Looks/Tex/Surface.outputs:surface>\n"
            "            def Shader \"Surface\"\n            {\n"
            "                uniform token info:id = \"UsdPreviewSurface\"\n"
            "                color3f inputs:diffuseColor.connect = </Root/Looks/Tex/Image.outputs:rgb>\n"
            "                float inputs:roughness = 0.7\n"
            "                token outputs:surface\n"
            "            }\n"
            "            def Shader \"Image\"\n            {\n"
            "                uniform token info:id = \"UsdUVTexture\"\n"
            "                asset inputs:file = @checker.png@\n"
            "                float2 inputs:st.connect = </Root/Looks/Tex/Reader.outputs:result>\n"
            "                float3 outputs:rgb\n"
            "            }\n"
            "            def Shader \"Reader\"\n            {\n"
            "                uniform token info:id = \"UsdPrimvarReader_float2\"\n"
            "                string inputs:varname = \"st\"\n"
            "                float2 outputs:result\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n";
        write_file(dir / "tex.usdz", usdz_package({{"tex.usda", tex_usda}, {"checker.png", checker}}));
        const bool zok = load_rich((dir / "tex.usdz").string(), &m, &err, &note);
        CHECK(zok, "a .usdz package loads");
        if (!zok) std::fprintf(stderr, "  usdz: %s\n", err.c_str());
        const ImportedMaterial* zt = named(m.imported_materials, "Tex");
        CHECK(zt && zt->texture_state == ImportedTexture::Flattened && near3(zt->albedo, {1.0f, 0.5f, 0.5f}, 2e-3f) &&
                  near(zt->roughness, 0.7f),
              "a texture inside the .usdz becomes the diffuse mean");
        CHECK(near3(m.bmin, {0.0f, -100.0f, 0.0f}, 1e-2f) && near3(m.bmax, {100.0f, 0.0f, 100.0f}, 1e-2f),
              "USD metres to millimetres, upAxis Y to +Z up");
        write_file(dir / "broken.usda", "#usda 1.0\ndef Mesh \"x\" { int[] faceVertexCounts = [3\n");
        CHECK(!load_rich((dir / "broken.usda").string(), &m, &err, &note) && !err.empty(),
              "malformed USD fails with a reason");
    }

    // --- 3MF ------------------------------------------------------------------
    {
        // Inches. Object 3: base material 0 (red), its first two triangles
        // base material 1 (blue). Object 4: colour group green, placed by a
        // component of object 5; build items carry transforms.
        std::string verts, tris_a, tris_b;
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 p = cube_corner(i, 1.0f);
            char b[96];
            std::snprintf(b, sizeof b, "<vertex x=\"%g\" y=\"%g\" z=\"%g\"/>", p.x, p.y, p.z);
            verts += b;
        }
        for (int t = 0; t < 12; ++t) {
            char b[128];
            std::snprintf(b, sizeof b, "<triangle v1=\"%u\" v2=\"%u\" v3=\"%u\"%s/>", kCubeTris[3 * t],
                          kCubeTris[3 * t + 1], kCubeTris[3 * t + 2], t < 2 ? " pid=\"1\" p1=\"1\"" : "");
            tris_a += b;
            std::snprintf(b, sizeof b, "<triangle v1=\"%u\" v2=\"%u\" v3=\"%u\" pid=\"2\" p1=\"0\" p2=\"0\" p3=\"0\"/>",
                          kCubeTris[3 * t], kCubeTris[3 * t + 1], kCubeTris[3 * t + 2]);
            tris_b += b;
        }
        const std::string model =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<model unit=\"inch\" xml:lang=\"en-US\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\" "
            "xmlns:m=\"http://schemas.microsoft.com/3dmanufacturing/material/2015/02\">\n<resources>\n"
            "<basematerials id=\"1\"><base name=\"Red PLA\" displaycolor=\"#CC1A0DFF\"/><base name=\"Blue PLA\" displaycolor=\"#1A33E6\"/></basematerials>\n"
            "<m:colorgroup id=\"2\"><m:color color=\"#33CC33FF\"/><m:color color=\"#FFFFFFFF\"/></m:colorgroup>\n"
            "<object id=\"3\" type=\"model\" pid=\"1\" pindex=\"0\" name=\"cube\"><mesh><vertices>" + verts +
            "</vertices><triangles>" + tris_a + "</triangles></mesh></object>\n"
            "<object id=\"4\" type=\"model\" name=\"green\"><mesh><vertices>" + verts + "</vertices><triangles>" + tris_b +
            "</triangles></mesh></object>\n"
            "<object id=\"5\" type=\"model\" name=\"assembly\"><components><component objectid=\"4\" transform=\"1 0 0 0 1 0 0 0 1 2 0 0\"/></components></object>\n"
            "</resources>\n<build><item objectid=\"3\"/><item objectid=\"5\" transform=\"1 0 0 0 1 0 0 0 1 0 0 1\"/></build>\n</model>\n";
        const std::string types =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
            "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
            "<Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/></Types>";
        const std::string rels =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
            "<Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/></Relationships>";
        const std::string path = (dir / "parts.3mf").string();
        bool zipped = true;
        for (const auto& [name, data] : std::vector<std::pair<std::string, std::string>>{
                 {"[Content_Types].xml", types}, {"_rels/.rels", rels}, {"3D/3dmodel.model", model}})
            zipped = zipped && mz_zip_add_mem_to_archive_file_in_place(path.c_str(), name.c_str(), data.data(), data.size(),
                                                                       nullptr, 0, MZ_DEFAULT_COMPRESSION);
        CHECK(zipped, "3MF package written (deflated)");
        std::string err, note;
        EditMesh m;
        const bool ok = load_rich(path, &m, &err, &note);
        CHECK(ok, "a 3MF package loads");
        if (!ok) std::fprintf(stderr, "  3mf: %s\n", err.c_str());
        CHECK(m.tris.size() == 24 && m.solid_count == 2, "one object per build item, components included");
        CHECK(m.imported_materials.size() == 3, "two base materials and one colour");
        const ImportedMaterial* red = named(m.imported_materials, "Red PLA");
        const ImportedMaterial* blue = named(m.imported_materials, "Blue PLA");
        CHECK(red && blue && near3(red->albedo, {lin(0xCC), lin(0x1A), lin(0x0D)}) &&
                  near3(blue->albedo, {lin(0x1A), lin(0x33), lin(0xE6)}),
              "basematerials displaycolor (sRGB) to linear albedo");
        const int cube = solid_at(m, {0.0f, 0.0f, 0.0f});
        const int green = solid_at(m, {50.8f, 0.0f, 25.4f});
        CHECK(cube >= 0 && green >= 0, "inches to millimetres; component and item transforms compose");
        if (cube >= 0 && green >= 0) {
            size_t n_red = 0, n_blue = 0;
            for (size_t t = 0; t < m.tris.size(); ++t)
                if (m.tri_solid[t] == (uint32_t)cube) {
                    n_red += m.tri_material[t] == id_of(m.imported_materials, "Red PLA");
                    n_blue += m.tri_material[t] == id_of(m.imported_materials, "Blue PLA");
                }
            CHECK(n_red == 10 && n_blue == 2, "triangle pid / p1 override the object's default property");
            const ImportedMaterial* g = imported_material(m.imported_materials, solid_material(m, (uint32_t)green));
            CHECK(g && near3(g->albedo, {lin(0x33), lin(0xCC), lin(0x33)}, 1e-3f), "colorgroup colours bin to a material");
        }
        // Production extension (Bambu / Orca projects): the build's component
        // names an object of another model part of the package.
        const std::string part_model =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<model unit=\"millimeter\" "
            "xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\"><resources>"
            "<basematerials id=\"1\"><base name=\"Orca Green\" displaycolor=\"#33CC33\"/></basematerials>"
            "<object id=\"7\" type=\"model\" pid=\"1\" pindex=\"0\"><mesh><vertices>" + verts +
            "</vertices><triangles>" + tris_a + "</triangles></mesh></object></resources><build/></model>";
        const std::string root_model =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<model unit=\"millimeter\" "
            "xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\" "
            "xmlns:p=\"http://schemas.microsoft.com/3dmanufacturing/production/2015/06\"><resources>"
            "<object id=\"2\" type=\"model\"><components><component p:path=\"/3D/Objects/part.model\" objectid=\"7\" "
            "transform=\"10 0 0 0 10 0 0 0 10 0 0 0\"/></components></object></resources>"
            "<build><item objectid=\"2\" transform=\"1 0 0 0 1 0 0 0 1 5 0 0\"/></build></model>";
        const std::string prod = (dir / "prod.3mf").string();
        for (const auto& [name, data] : std::vector<std::pair<std::string, std::string>>{
                 {"[Content_Types].xml", types}, {"_rels/.rels", rels}, {"3D/3dmodel.model", root_model},
                 {"3D/Objects/part.model", part_model}})
            mz_zip_add_mem_to_archive_file_in_place(prod.c_str(), name.c_str(), data.data(), data.size(), nullptr, 0,
                                                    MZ_DEFAULT_COMPRESSION);
        const bool pok = load_rich(prod, &m, &err, &note);
        CHECK(pok && m.tris.size() == 12 && near3(m.bmin, {5.0f, 0.0f, 0.0f}, 1e-3f) &&
                  near3(m.bmax, {15.0f, 10.0f, 10.0f}, 1e-3f) && named(m.imported_materials, "Orca Green"),
              "a production-extension component reads its object from another model part");
        if (!pok) std::fprintf(stderr, "  prod.3mf: %s\n", err.c_str());
        // Carbon's own 3MF export comes back at the same size.
        EditMesh box = EditMesh::from_mesh(make_box(10, 20, 30));
        CHECK(save_exchange((dir / "carbon.3mf").string(), box, &err), "Carbon writes a 3MF");
        CHECK(load_rich((dir / "carbon.3mf").string(), &m, &err, &note) && m.tris.size() == box.tris.size() &&
                  near3(m.bmin, box.bmin, 1e-3f) && near3(m.bmax, box.bmax, 1e-3f),
              "Carbon's 3MF (stored zip, millimetres) round-trips");
        write_file(dir / "broken.3mf", "PK not a zip");
        CHECK(!load_rich((dir / "broken.3mf").string(), &m, &err, &note) && !err.empty(),
              "a broken 3MF fails with a reason");
    }

    // --- PLY colours ------------------------------------------------------------
    {
        auto header = [](size_t nv, size_t nf, bool vcol, bool fcol) {
            std::string h = "ply\nformat ascii 1.0\nelement vertex " + std::to_string(nv) +
                            "\nproperty float x\nproperty float y\nproperty float z\n";
            if (vcol) h += "property uchar red\nproperty uchar green\nproperty uchar blue\n";
            h += "element face " + std::to_string(nf) + "\nproperty list uchar int vertex_indices\n";
            if (fcol) h += "property uchar red\nproperty uchar green\nproperty uchar blue\n";
            return h + "end_header\n";
        };
        // Face colours: bottom red, the rest blue.
        std::string ply = header(8, 12, false, true);
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 p = cube_corner(i, 10.0f);
            ply += std::to_string(p.x) + " " + std::to_string(p.y) + " " + std::to_string(p.z) + "\n";
        }
        for (int t = 0; t < 12; ++t)
            ply += "3 " + std::to_string(kCubeTris[3 * t]) + " " + std::to_string(kCubeTris[3 * t + 1]) + " " +
                   std::to_string(kCubeTris[3 * t + 2]) + (t < 2 ? " 255 0 0\n" : " 0 0 255\n");
        write_file(dir / "faces.ply", ply);
        std::string err, note;
        Mesh soup = load_mesh((dir / "faces.ply").string(), &err, &note);
        CHECK(soup.triangle_count() == 12 && soup.materials.size() == 2 && soup.tri_material.size() == 12,
              "PLY face colours become two materials");
        if (soup.materials.size() == 2 && soup.tri_material.size() == 12) {
            CHECK(soup.tri_material[0] == soup.tri_material[1] && soup.tri_material[0] != soup.tri_material[2],
                  "per-face assignment");
            const ImportedMaterial* r = imported_material(soup.materials, soup.tri_material[0]);
            const ImportedMaterial* b = imported_material(soup.materials, soup.tri_material[5]);
            CHECK(r && b && near3(r->albedo, {1, 0, 0}) && near3(b->albedo, {0, 0, 1}) && r->name == "COLOR #FF0000",
                  "face colours are exact sRGB-decoded albedo");
        }
        EditMesh welded = EditMesh::from_mesh(soup);
        CHECK(welded.imported_materials.size() == 2 && material_histogram(welded).size() == 2,
              "the colours survive the weld");
        // Vertex colours (one colour on every vertex).
        ply = header(8, 12, true, false);
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 p = cube_corner(i, 10.0f);
            ply += std::to_string(p.x) + " " + std::to_string(p.y) + " " + std::to_string(p.z) + " 0 128 255\n";
        }
        for (int t = 0; t < 12; ++t)
            ply += "3 " + std::to_string(kCubeTris[3 * t]) + " " + std::to_string(kCubeTris[3 * t + 1]) + " " +
                   std::to_string(kCubeTris[3 * t + 2]) + "\n";
        write_file(dir / "verts.ply", ply);
        soup = load_mesh((dir / "verts.ply").string(), &err, &note);
        CHECK(soup.materials.size() == 1 && near3(soup.materials[0].albedo, {0.0f, lin(128), 1.0f}) &&
                  soup.materials[0].name == "COLOR #0080FF",
              "PLY vertex colours become a material");
        // 343 distinct face colours: the table holds 237, the rest merge by
        // colour and the note says so.
        ply = header(343 * 3, 343, false, true);
        for (int i = 0; i < 343; ++i)
            ply += std::to_string(i) + " 0 0\n" + std::to_string(i + 1) + " 0 0\n" + std::to_string(i) + " 1 0\n";
        for (int i = 0; i < 343; ++i)
            ply += "3 " + std::to_string(3 * i) + " " + std::to_string(3 * i + 1) + " " + std::to_string(3 * i + 2) + " " +
                   std::to_string(i % 7 * 40) + " " + std::to_string(i / 7 % 7 * 40) + " " + std::to_string(i / 49 * 40) + "\n";
        write_file(dir / "many.ply", ply);
        soup = load_mesh((dir / "many.ply").string(), &err, &note);
        CHECK(soup.materials.size() == (size_t)kImportedMaterialMax, "237 colour materials at most");
        CHECK(has(note, "106 MATERIALS PAST 237 MERGED BY COLOR"), "the merge-by-colour note counts the rest");
        bool all_valid = soup.tri_material.size() == 343;
        for (uint8_t id : soup.tri_material) all_valid = all_valid && material_is_imported(id);
        CHECK(all_valid, "every triangle keeps a colour material");
        // A PLY without colours stays DEFAULT.
        soup = load_mesh((dir / "faces.ply").string(), &err, &note);
        ply = header(8, 12, false, false);
        for (int i = 0; i < 8; ++i) ply += "0 0 0\n";
        for (int t = 0; t < 12; ++t) ply += "3 0 1 2\n";
        write_file(dir / "plain.ply", ply);
        soup = load_mesh((dir / "plain.ply").string(), &err, &note);
        CHECK(soup.materials.empty() && soup.tri_material.empty(), "a colourless PLY imports no material");
    }

    // --- FBX (ASCII) -------------------------------------------------------------
    {
        // Centimetres (UnitScaleFactor 1), Y up. Polygons 0-1 lambert red,
        // 2-5 phong glowing.
        std::string verts, poly;
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 p = cube_corner(i, 10.0f);
            verts += (i ? "," : "") + std::to_string((int)p.x) + "," + std::to_string((int)p.y) + "," +
                     std::to_string((int)p.z);
        }
        for (int f = 0; f < 6; ++f)
            for (int k = 0; k < 4; ++k)
                poly += std::string(poly.empty() ? "" : ",") + std::to_string(k == 3 ? -kQuads[f][k] - 1 : kQuads[f][k]);
        const std::string fbx =
            "; FBX 7.4.0 project file\n"
            "FBXHeaderExtension:  {\n\tFBXHeaderVersion: 1003\n\tFBXVersion: 7400\n}\n"
            "GlobalSettings:  {\n\tVersion: 1000\n\tProperties70:  {\n"
            "\t\tP: \"UpAxis\", \"int\", \"Integer\", \"\",1\n"
            "\t\tP: \"UpAxisSign\", \"int\", \"Integer\", \"\",1\n"
            "\t\tP: \"FrontAxis\", \"int\", \"Integer\", \"\",2\n"
            "\t\tP: \"FrontAxisSign\", \"int\", \"Integer\", \"\",1\n"
            "\t\tP: \"CoordAxis\", \"int\", \"Integer\", \"\",0\n"
            "\t\tP: \"CoordAxisSign\", \"int\", \"Integer\", \"\",1\n"
            "\t\tP: \"UnitScaleFactor\", \"double\", \"Number\", \"\",1\n"
            "\t}\n}\n"
            "Objects:  {\n"
            "\tGeometry: 1000, \"Geometry::Cube\", \"Mesh\" {\n"
            "\t\tVertices: *24 {\n\t\t\ta: " + verts + "\n\t\t}\n"
            "\t\tPolygonVertexIndex: *24 {\n\t\t\ta: " + poly + "\n\t\t}\n"
            "\t\tLayerElementMaterial: 0 {\n\t\t\tVersion: 101\n\t\t\tName: \"\"\n"
            "\t\t\tMappingInformationType: \"ByPolygon\"\n\t\t\tReferenceInformationType: \"IndexToDirect\"\n"
            "\t\t\tMaterials: *6 {\n\t\t\t\ta: 0,0,1,1,1,1\n\t\t\t}\n\t\t}\n"
            "\t\tLayer: 0 {\n\t\t\tVersion: 100\n\t\t\tLayerElement:  {\n\t\t\t\tType: \"LayerElementMaterial\"\n"
            "\t\t\t\tTypedIndex: 0\n\t\t\t}\n\t\t}\n"
            "\t}\n"
            "\tModel: 2000, \"Model::Cube\", \"Mesh\" {\n\t\tVersion: 232\n\t\tProperties70:  {\n"
            "\t\t\tP: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\",0,0,0\n\t\t}\n\t}\n"
            "\tMaterial: 3000, \"Material::Red\", \"\" {\n\t\tVersion: 102\n\t\tShadingModel: \"lambert\"\n"
            "\t\tProperties70:  {\n\t\t\tP: \"DiffuseColor\", \"Color\", \"\", \"A\",0.8,0.1,0.05\n\t\t}\n\t}\n"
            "\tMaterial: 3001, \"Material::Glow\", \"\" {\n\t\tVersion: 102\n\t\tShadingModel: \"phong\"\n"
            "\t\tProperties70:  {\n"
            "\t\t\tP: \"DiffuseColor\", \"Color\", \"\", \"A\",0.1,0.2,0.9\n"
            "\t\t\tP: \"EmissiveColor\", \"Color\", \"\", \"A\",1,0.5,0\n"
            "\t\t\tP: \"EmissiveFactor\", \"Number\", \"\", \"A\",1\n"
            "\t\t\tP: \"Shininess\", \"Number\", \"\", \"A\",20\n"
            "\t\t}\n\t}\n"
            "}\n"
            "Connections:  {\n"
            "\tC: \"OO\",2000,0\n\tC: \"OO\",1000,2000\n\tC: \"OO\",3000,2000\n\tC: \"OO\",3001,2000\n"
            "}\n";
        write_file(dir / "cube.fbx", fbx);
        std::string err, note;
        EditMesh m;
        const bool ok = load_rich((dir / "cube.fbx").string(), &m, &err, &note);
        CHECK(ok, "an ASCII FBX loads");
        if (!ok) std::fprintf(stderr, "  fbx: %s\n", err.c_str());
        CHECK(m.tris.size() == 12 && m.imported_materials.size() == 2, "FBX keeps its two materials");
        const ImportedMaterial* red = named(m.imported_materials, "Red");
        const ImportedMaterial* glow = named(m.imported_materials, "Glow");
        CHECK(red && glow, "FBX material names");
        if (red && glow) {
            CHECK(near3(red->albedo, {0.8f, 0.1f, 0.05f}) && near(red->roughness, 1.0f), "lambert diffuse, fully rough");
            CHECK(near3(glow->albedo, {0.1f, 0.2f, 0.9f}) && near3(glow->emission, {1.0f, 0.5f, 0.0f}) &&
                      glow->roughness < 1.0f,
                  "phong diffuse, emission and a highlight");
            size_t n_red = 0;
            for (uint8_t id : m.tri_material) n_red += id == id_of(m.imported_materials, "Red");
            CHECK(n_red == 4, "ByPolygon material indices per face");
        }
        CHECK(near3(m.bmin, {0.0f, -100.0f, 0.0f}, 1e-2f) && near3(m.bmax, {100.0f, 0.0f, 100.0f}, 1e-2f),
              "FBX centimetres to millimetres, Y up to Z up");
    }

#ifdef SIXP_HAS_OPENNURBS
    // --- 3DM ----------------------------------------------------------------------
    {
        // Inches. Object 1 wears a render material; object 2 has none and
        // shows its layer's display colour.
        ONX_Model model;
        model.m_settings.m_ModelUnitsAndTolerances.m_unit_system = ON_UnitSystem(ON::LengthUnitSystem::Inches);
        ON_Material mat;
        mat.SetName(L"Painted Steel");
        mat.SetDiffuse(ON_Color(204, 26, 13));
        const ON_Material* added = ON_Material::FromModelComponentRef(model.AddModelComponent(mat), nullptr);
        const int layer = model.AddLayer(L"Parts", ON_Color(26, 179, 51));
        auto cube = [&](double x0) {
            ON_Mesh* mesh = new ON_Mesh(6, 8, false, false);
            for (int i = 0; i < 8; ++i) {
                const glm::vec3 p = cube_corner(i, 1.0f);
                mesh->SetVertex(i, ON_3dPoint(p.x + x0, p.y, p.z));
            }
            for (int f = 0; f < 6; ++f) mesh->SetQuad(f, kQuads[f][0], kQuads[f][1], kQuads[f][2], kQuads[f][3]);
            return mesh;
        };
        ON_3dmObjectAttributes* a1 = new ON_3dmObjectAttributes();
        a1->m_layer_index = layer;
        a1->SetMaterialSource(ON::material_from_object);
        a1->m_material_index = added ? added->Index() : -1;
        model.AddManagedModelGeometryComponent(cube(0.0), a1);
        ON_3dmObjectAttributes* a2 = new ON_3dmObjectAttributes();
        a2->m_layer_index = layer;
        a2->SetColorSource(ON::color_from_layer);
        model.AddManagedModelGeometryComponent(cube(2.0), a2);
        const std::string path = (dir / "parts.3dm").string();
        CHECK(model.Write(path.c_str(), 0), "openNURBS writes the 3DM fixture");
        std::string err, note;
        EditMesh m;
        const bool ok = load_rich(path, &m, &err, &note);
        CHECK(ok, "a 3DM model loads");
        if (!ok) std::fprintf(stderr, "  3dm: %s\n", err.c_str());
        CHECK(m.tris.size() == 24 && m.solid_count == 2, "one object per 3DM object");
        const ImportedMaterial* steel = named(m.imported_materials, "Painted Steel");
        CHECK(steel && near3(steel->albedo, {lin(204), lin(26), lin(13)}), "the render material's diffuse colour");
        const int s1 = solid_at(m, {0.0f, 0.0f, 0.0f}), s2 = solid_at(m, {50.8f, 0.0f, 0.0f});
        CHECK(s1 >= 0 && s2 >= 0, "inches to millimetres");
        if (s1 >= 0 && s2 >= 0) {
            CHECK(solid_material(m, (uint32_t)s1) == id_of(m.imported_materials, "Painted Steel"),
                  "the object wears its material");
            const ImportedMaterial* d = imported_material(m.imported_materials, solid_material(m, (uint32_t)s2));
            CHECK(d && near3(d->albedo, {lin(26), lin(179), lin(51)}), "no material: the layer's display colour");
        }
    }
#endif

    // --- speed -----------------------------------------------------------------
    {
        // A 1M-triangle GLB (a 708 x 708 grid, one material) and a 500k-triangle
        // vertex-coloured PLY: linear-time import, timed.
        const int n = 708;
        std::string bin;
        for (int y = 0; y <= n; ++y)
            for (int x = 0; x <= n; ++x) {
                put(bin, x * 0.001f);
                put(bin, 0.0f);
                put(bin, y * 0.001f);
            }
        const size_t pos_bytes = bin.size();
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const uint32_t a = (uint32_t)(y * (n + 1) + x), b = a + 1, c = a + (uint32_t)n + 1, d = c + 1;
                for (uint32_t v : {a, c, b, b, c, d}) put(bin, v);
            }
        const size_t idx_bytes = bin.size() - pos_bytes;
        const std::string json =
            "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1,\"material\":0}]}],"
            "\"materials\":[{\"name\":\"grid\",\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.2,0.4,0.6,1]}}],"
            "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":" + std::to_string((n + 1) * (n + 1)) +
            ",\"type\":\"VEC3\"},{\"bufferView\":1,\"componentType\":5125,\"count\":" + std::to_string(n * n * 6) +
            ",\"type\":\"SCALAR\"}],\"bufferViews\":[{\"buffer\":0,\"byteLength\":" + std::to_string(pos_bytes) +
            "},{\"buffer\":0,\"byteOffset\":" + std::to_string(pos_bytes) + ",\"byteLength\":" + std::to_string(idx_bytes) +
            "}],\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + "}]}";
        write_file(dir / "big.glb", glb_file(json, bin));
        std::string err, note;
        EditMesh m;
        auto t0 = std::chrono::steady_clock::now();
        const bool ok = load_rich((dir / "big.glb").string(), &m, &err, &note);
        const double glb_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(ok && m.tris.size() == (size_t)n * n * 2 && m.imported_materials.size() == 1, "a 1M-triangle GLB loads");
        std::fprintf(stdout, "  1M-triangle GLB: %.2f s (parse, materials, weld, topology)\n", glb_s);
        CHECK(glb_s < 20.0, "a 1M-triangle GLB imports in linear time");

        std::string ply = "ply\nformat binary_little_endian 1.0\nelement vertex " + std::to_string((n + 1) * (n / 2 + 1)) +
                          "\nproperty float x\nproperty float y\nproperty float z\nproperty uchar red\n"
                          "property uchar green\nproperty uchar blue\nelement face " + std::to_string(n * (n / 2) * 2) +
                          "\nproperty list uchar int vertex_indices\nend_header\n";
        for (int y = 0; y <= n / 2; ++y)
            for (int x = 0; x <= n; ++x) {
                put(ply, (float)x);
                put(ply, (float)y);
                put(ply, 0.0f);
                put(ply, (uint8_t)(x % 256));
                put(ply, (uint8_t)(y % 256));
                put(ply, (uint8_t)128);
            }
        for (int y = 0; y < n / 2; ++y)
            for (int x = 0; x < n; ++x) {
                const int32_t a = y * (n + 1) + x, b = a + 1, c = a + n + 1, d = c + 1;
                put(ply, (uint8_t)3); put(ply, a); put(ply, b); put(ply, c);
                put(ply, (uint8_t)3); put(ply, b); put(ply, d); put(ply, c);
            }
        write_file(dir / "big.ply", ply);
        t0 = std::chrono::steady_clock::now();
        const Mesh soup = load_mesh((dir / "big.ply").string(), &err, &note);
        const double ply_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(soup.triangle_count() == (size_t)n * (n / 2) * 2 && soup.materials.size() == (size_t)kImportedMaterialMax,
              "a 500k-triangle vertex-coloured PLY bins its colours into 237 materials");
        std::fprintf(stdout, "  500k-triangle coloured PLY: %.2f s (parse, palette)\n", ply_s);
        CHECK(ply_s < 10.0, "colour binning is linear time");
    }

    std::fprintf(stdout, "format_material_test: %d checks, %d failures\n", checks, fails);
    fs::remove_all(dir);
    return fails ? 1 : 0;
}
