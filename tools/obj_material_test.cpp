// Headless OBJ + MTL import: an OBJ's materials arrive read-only beside the
// presets. Writes a cube whose two materials name a PNG the test writes and a
// texture that does not exist, then checks names, colours, per-face
// assignment and the missing-file fallbacks; then that imported ids survive
// the EditMesh topology ops, evaluated geometry ops, and the persistence paths
// (the table codec the recovery slot uses, .carpart snapshots, the Blender
// package manifest).
#include "alu/part_mesh.hpp"
#include "blender_export.hpp"
#include "edit_mesh.hpp"
#include "geom/ops.hpp"
#include "materials.hpp"
#include "mesh_loader.hpp"
#include "primitives.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <stb_image_write.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>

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

static void write_text(const fs::path& p, const std::string& s) {
    std::ofstream(p, std::ios::binary) << s;
}
static std::string read_text(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }
static bool near3(glm::vec3 a, glm::vec3 b, float eps = 1e-4f) {
    return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}
static bool has(const std::string& s, const std::string& part) {
    return s.find(part) != std::string::npos;
}
static size_t count_id(const EditMesh& m, uint8_t id) {
    size_t n = 0;
    for (uint8_t t : m.tri_material) n += t == id;
    return n;
}
static bool faces_uniform(const EditMesh& m) {
    for (const EditMesh::Face& f : m.faces)
        for (uint32_t t : f.tris)
            if (m.tri_material[t] != m.tri_material[f.tris[0]]) return false;
    return m.tri_material.size() == m.tris.size();
}
static uint32_t face_facing(const EditMesh& m, glm::vec3 n) {
    for (uint32_t f = 0; f < m.faces.size(); ++f)
        if (glm::dot(m.faces[f].normal, n) > 0.99f && m.faces[f].planar) return f;
    return EditMesh::kNone;
}

// A 2 x 2 x 2 cube, faces outward and counter-clockwise (1-based indices):
// bottom (-z), top (+z), front (-y), back (+y), left (-x), right (+x).
static const char* kCubeVerts =
    "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
    "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n";
static const char* kFaces[6] = {"f 1 4 3 2\n", "f 5 6 7 8\n", "f 1 2 6 5\n",
                                "f 3 4 8 7\n", "f 4 1 5 8\n", "f 2 3 7 6\n"};

int main() {
    const fs::path dir =
        fs::temp_directory_path() / ("carbon-obj-material-" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir / "maps");

    // A 2 x 2 texture: two pure red and two pure blue pixels. Its mean colour
    // in linear light is exactly (0.5, 0, 0.5).
    const unsigned char px[16] = {255, 0, 0, 255, 0, 0, 255, 255,
                                  0, 0, 255, 255, 255, 0, 0, 255};
    CHECK(stbi_write_png((dir / "maps" / "checker.png").string().c_str(), 2, 2, 4, px, 8),
          "test texture written");

    // The library: CRLF line endings, map options, a Windows separator, a
    // material name with a space, and a material no face uses.
    write_text(dir / "cube.mtl",
               "# two materials\r\n"
               "newmtl Painted Steel\r\n"
               "Kd 0.2 0.4 0.6\r\n"
               "Ks 0.5 0.5 0.5\r\n"
               "Ns 250\r\n"
               "illum 2\r\n"
               "map_Kd -s 1 1 1 -o 0 0 0 maps\\checker.png\r\n"
               "\r\n"
               "newmtl Wood\r\n"
               "Kd 0.6 0.3 0.1\r\n"
               "Ns 10\r\n"
               "d 0.75\r\n"
               "map_Kd -bm 0.5 textures/missing.png\r\n"
               "newmtl Unused\r\n"
               "Kd 1 0 0\r\n");
    std::string obj = "# cube\nmtllib cube.mtl\n" + std::string(kCubeVerts);
    obj += "usemtl Painted Steel\n";
    obj += kFaces[0];
    obj += kFaces[1];
    obj += "usemtl Wood\n";
    for (int f = 2; f < 6; ++f) obj += kFaces[f];
    write_text(dir / "cube.obj", obj);

    // --- the cube: names, colours, per-face assignment -----------------------
    std::string err, note;
    const Mesh soup = load_mesh((dir / "cube.obj").string(), &err, &note);
    CHECK(!soup.empty() && err.empty(), "an OBJ with an MTL loads");
    CHECK(soup.materials.size() == 2, "only the materials faces use are imported");
    CHECK(soup.tri_material.size() == soup.triangle_count() && soup.triangle_count() == 12,
          "one material id per triangle");
    const uint8_t kSteel = kMaterialCount, kWood = kMaterialCount + 1;
    if (soup.materials.size() == 2 && soup.tri_material.size() == 12) {
        const ImportedMaterial& steel = soup.materials[0];
        const ImportedMaterial& wood = soup.materials[1];
        CHECK(steel.name == "Painted Steel" && wood.name == "Wood", "material names as written");
        CHECK(steel.texture_state == ImportedTexture::Flattened &&
                  fs::path(steel.texture).filename() == "checker.png",
              "map_Kd after its options, relative to the MTL, is read");
        CHECK(near3(steel.albedo, {0.5f, 0.0f, 0.5f}, 2e-3f),
              "a read texture becomes its mean linear colour");
        CHECK(near(steel.roughness, 0.5f), "Ns 250 maps to roughness 0.5");
        CHECK(steel.metallic == 0.0f && steel.opacity == 1.0f &&
                  steel.emission == glm::vec3(0.0f),
              "defaults: dielectric, opaque, not emissive");
        CHECK(wood.texture_state == ImportedTexture::Missing &&
                  near3(wood.albedo, {0.6f, 0.3f, 0.1f}),
              "a missing texture keeps the material's Kd");
        CHECK(near(wood.opacity, 0.75f) && near(wood.roughness, 0.9f), "d and Ns are read");
        bool assigned = true;
        for (size_t t = 0; t < 12; ++t)
            assigned &= soup.tri_material[t] == (t < 4 ? kSteel : kWood);
        CHECK(assigned, "usemtl assigns every following face");
    }
    CHECK(has(note, "TEXTURE NOT READ: textures/missing.png"), "the note names the missing texture");
    CHECK(has(note, "TEXTURE SHOWN AS ITS AVERAGE COLOR"), "the note says textures are flattened");
    CHECK(!has(note, "DEFAULT MATERIAL"), "no material fell back to DEFAULT");

    EditMesh em = EditMesh::from_mesh(soup);
    CHECK(em.imported_materials == soup.materials, "the weld carries the table");
    CHECK(em.tris.size() == 12 && em.faces.size() == 6 && em.solid_count == 1,
          "the cube welds to one solid with six faces");
    CHECK(faces_uniform(em), "logical faces are material-uniform");
    bool per_face = true;
    for (const EditMesh::Face& f : em.faces) {
        const uint8_t id = em.tri_material[f.tris[0]];
        per_face &= std::string(em.material_name(id)) ==
                    (std::fabs(f.normal.z) > 0.9f ? "Painted Steel" : "Wood");
    }
    CHECK(per_face, "top and bottom are Painted Steel, the sides Wood");
    CHECK(std::string(em.material_name(0)) == "DEFAULT" &&
              std::string(em.material_name(200)) == "DEFAULT",
          "presets keep their names; ids past the table read DEFAULT");
    CHECK(near3(em.material_albedo_srgb(kWood),
                {material_linear_to_srgb(0.6f), material_linear_to_srgb(0.3f),
                 material_linear_to_srgb(0.1f)}),
          "display albedo is the imported colour in sRGB");

    const Mesh render = em.to_render_mesh();
    size_t steel_corners = 0, wood_corners = 0, other_corners = 0;
    for (const MeshVertex& v : render.verts)
        (v.color.r == kSteel ? steel_corners : v.color.r == kWood ? wood_corners : other_corners)++;
    CHECK(render.materials == em.imported_materials, "the render mesh carries the table");
    CHECK(steel_corners == 8 && wood_corners == 16 && other_corners == 0,
          "render corners carry the imported ids");

    GpuImportedMaterials gpu{};
    pack_imported_materials(em.imported_materials, &gpu);
    CHECK(gpu.count.x == 2 && near(gpu.m[1].albedo_rough.w, 0.9f) &&
              near(gpu.m[1].extra.x, 0.75f) && near(gpu.m[0].albedo_rough.r, 0.5f, 2e-3f),
          "the GPU table packs albedo, roughness and opacity");

    // --- boundaries: imported ids stay hard, presets merge as before ---------
    {
        EditMesh strip;
        strip.pos = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
        strip.tris = {{0, 1, 2}, {0, 2, 3}};
        strip.tri_material = {kSteel, kWood};
        strip.imported_materials = em.imported_materials;
        strip.rebuild_topology();
        CHECK(strip.faces.size() == 2 && strip.tri_material[0] == kSteel &&
                  strip.tri_material[1] == kWood,
              "two imported materials on one smooth surface stay two faces");
        EditMesh presets = strip;
        presets.tri_material = {2, 6};
        presets.tri_face.clear();
        presets.rebuild_topology();
        CHECK(presets.faces.size() == 1 && presets.tri_material[1] == 2,
              "preset ids still merge and harmonize across a smooth edge");
    }

    // --- topology ops keep ids >= kMaterialCount -----------------------------
    const uint32_t top = face_facing(em, {0, 0, 1});
    CHECK(top != EditMesh::kNone, "the cube has a top face");
    {
        EditMesh p = em;
        p.set_material_faces({top}, 4); // COPPER
        CHECK(p.tri_material[p.faces[top].tris[0]] == 4 && count_id(p, kSteel) == 2,
              "a preset on a face replaces its imported material");
        p.set_material_solids({0}, 3);
        CHECK(count_id(p, 3) == 12 && p.imported_materials == em.imported_materials,
              "a preset on the body replaces every imported id; the table stays");
    }
    {
        EditMesh p = em;
        auto moving = p.pushpull_prepare(top);
        CHECK(p.tri_material.size() == p.tris.size() && count_id(p, kSteel) == 12,
              "pushpull walls inherit the pulled face's imported material");
        p.transform_verts(moving, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 1)));
        p.rebuild_topology();
        const uint32_t top2 = face_facing(p, {0, 0, 1});
        CHECK(faces_uniform(p) && top2 != EditMesh::kNone &&
                  p.tri_material[p.faces[top2].tris[0]] == kSteel,
              "after the bake the pulled face keeps its imported material");
        CHECK(count_id(p, kSteel) == 12 && count_id(p, kWood) == 8 && p.faces.size() == 10,
              "walls stay their own imported faces beside the coplanar sides");
    }
    {
        EditMesh d = em;
        auto nv = d.duplicate_solids({0});
        d.transform_verts(nv, glm::translate(glm::mat4(1.0f), glm::vec3(5, 0, 0)));
        d.rebuild_topology();
        CHECK(d.solid_count == 2 && count_id(d, kSteel) == 8 && count_id(d, kWood) == 16,
              "a copy keeps its imported materials");
        d.delete_solids({0});
        d.rebuild_topology();
        CHECK(count_id(d, kSteel) == 4 && count_id(d, kWood) == 8 && faces_uniform(d),
              "compaction keeps the survivor's imported materials");
        const uint32_t side = face_facing(d, {1, 0, 0});
        d.delete_faces({side});
        d.rebuild_topology();
        CHECK(d.tris.size() == 10 && count_id(d, kWood) == 6 && count_id(d, kSteel) == 4,
              "face delete keeps the remaining imported ids");
    }
    {
        EditMesh a = em;
        a.append(em);
        CHECK(a.imported_materials.size() == 2 && count_id(a, kSteel) == 8 &&
                  count_id(a, kWood) == 16,
              "appending the same materials shares one table entry each");
        EditMesh glow = EditMesh::from_mesh(make_box(1, 1, 1));
        ImportedMaterial g;
        g.name = "Glow";
        g.albedo = glm::vec3(0.1f);
        g.emission = glm::vec3(2.0f, 1.5f, 1.0f);
        glow.imported_materials = {g};
        std::fill(glow.tri_material.begin(), glow.tri_material.end(), (uint8_t)kMaterialCount);
        a.append(glow);
        const uint8_t kGlow = kMaterialCount + 2;
        CHECK(a.imported_materials.size() == 3 && count_id(a, kGlow) == 12 &&
                  std::string(a.material_name(kGlow)) == "Glow" && count_id(a, kSteel) == 8,
              "another document's imported ids are renumbered into this table");
        EditMesh plain = EditMesh::from_mesh(make_box(1, 1, 1));
        plain.set_material_solids({0}, 5);
        a.append(plain);
        CHECK(a.imported_materials.size() == 3 && count_id(a, 5) == 12,
              "preset ids append unchanged");
        const auto remap = a.adopt_materials({g});
        CHECK(remap[kMaterialCount] == kGlow && remap[kMaterialCount + 1] == 0 && remap[7] == 7,
              "adopt maps known entries, presets to themselves, the rest to DEFAULT");
    }

    // --- evaluated geometry ops carry the table ------------------------------
    {
        EditMesh scene = em;
        EditMesh tool = EditMesh::from_mesh(make_box(1, 1, 1));
        std::vector<uint32_t> all(tool.pos.size());
        for (uint32_t i = 0; i < all.size(); ++i) all[i] = i;
        tool.transform_verts(all, glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, 0.5f)));
        tool.recompute_bounds();
        scene.append(tool);
        const auto cut = geom::evaluate(scene, geom::BooleanBodies{{0}, {1}, geom::BodyBool::Difference});
        CHECK(cut.ok(), "a boolean on the imported cube evaluates");
        if (cut.ok()) {
            CHECK(cut.mesh.imported_materials == em.imported_materials,
                  "the boolean result keeps the imported table");
            CHECK(count_id(cut.mesh, kSteel) > 0 && count_id(cut.mesh, kWood) > 0 &&
                      faces_uniform(cut.mesh),
                  "surviving faces keep their imported materials");
        }
        const auto row = geom::evaluate(em, geom::LinearPattern{{0}, {4.0, 0.0, 0.0}, 3});
        CHECK(row.ok() && row.mesh.imported_materials == em.imported_materials &&
                  count_id(row.mesh, kSteel) == 12 && count_id(row.mesh, kWood) == 24,
              "a pattern copies imported ids with the table");
    }

    // --- persistence -----------------------------------------------------------
    {
        const std::string blob = encode_imported_materials(em.imported_materials);
        std::vector<ImportedMaterial> back;
        CHECK(decode_imported_materials(blob.data(), blob.size(), &back) &&
                  back == em.imported_materials,
              "the table codec (recovery slot, .carpart) round-trips");
        std::vector<ImportedMaterial> untouched = {ImportedMaterial{}};
        CHECK(!decode_imported_materials(blob.data(), blob.size() - 1, &untouched) &&
                  untouched.size() == 1,
              "a truncated table is refused and leaves the output alone");
        std::string extra = blob + "x";
        CHECK(!decode_imported_materials(extra.data(), extra.size(), &untouched),
              "trailing bytes are refused");
        std::string magic = blob;
        magic[0] = 'X';
        CHECK(!decode_imported_materials(magic.data(), magic.size(), &untouched),
              "a wrong magic is refused");
        std::string state = blob;
        const size_t state_at = 4 + 4 + 4 + em.imported_materials[0].name.size() + 9 * 4;
        state[state_at] = 9;
        CHECK(!decode_imported_materials(state.data(), state.size(), &untouched),
              "an unknown texture state is refused");
        std::string nan = blob;
        const float bad = std::nanf("");
        std::memcpy(&nan[4 + 4 + 4 + em.imported_materials[0].name.size()], &bad, 4);
        CHECK(!decode_imported_materials(nan.data(), nan.size(), &untouched),
              "a non-finite value is refused");
        std::string empty = encode_imported_materials({});
        CHECK(decode_imported_materials(empty.data(), empty.size(), &back) && back.empty(),
              "an empty table round-trips");
    }
    {
        std::string perr;
        const fs::path part = dir / "cube.carpart";
        CHECK(alu::save_part_mesh(part.string(), alu::extract_part(em, {0}), &perr),
              "a part with imported materials saves");
        CHECK(read_text(part).rfind("CARPART2", 0) == 0, "it is written as CARPART2");
        EditMesh loaded;
        CHECK(alu::load_part_mesh(part.string(), &loaded, &perr) &&
                  loaded.imported_materials == em.imported_materials &&
                  loaded.tri_material == em.tri_material,
              "CARPART2 reloads ids and table");
        std::string bytes = read_text(part);
        bytes[bytes.size() - 2] ^= 0x5a; // inside the table
        write_text(dir / "damaged.carpart", bytes);
        CHECK(!alu::load_part_mesh((dir / "damaged.carpart").string(), &loaded, &perr),
              "a damaged table is refused");
        EditMesh preset_only = EditMesh::from_mesh(make_box(1, 1, 1));
        const fs::path plain = dir / "plain.carpart";
        CHECK(alu::save_part_mesh(plain.string(), preset_only, &perr) &&
                  read_text(plain).rfind("CARPART1", 0) == 0,
              "a part without imported materials stays CARPART1");
        CHECK(alu::load_part_mesh(plain.string(), &loaded, &perr) &&
                  loaded.imported_materials.empty(),
              "CARPART1 still loads");
    }
    {
        std::string berr;
        const fs::path pkg = dir / "cube-blender";
        CHECK(save_blender_package(pkg.string(), em, {}, nullptr, &berr),
              "the Blender package accepts imported materials");
        const std::string scene = read_text(pkg / "scene.json");
        CHECK(has(scene, "\"id\": 20, \"name\": \"Wood\"") && has(scene, "\"imported\": true"),
              "the manifest lists imported materials at their ids");
    }

    // --- fallbacks: nothing in an MTL fails the OBJ -----------------------------
    auto load = [&](const std::string& name, const std::string& text) {
        write_text(dir / name, text);
        err.clear();
        return load_mesh((dir / name).string(), &err, &note);
    };
    {
        const Mesh m = load("nomtl.obj", "mtllib nothere.mtl\n" + std::string(kCubeVerts) +
                                             "usemtl Wood\n" + kFaces[0] + kFaces[1]);
        CHECK(!m.empty() && m.materials.empty() && m.tri_material.empty(),
              "a missing MTL loads the geometry with DEFAULT materials");
        CHECK(has(note, "MTL NOT FOUND: nothere.mtl") && has(note, "DEFAULT MATERIAL"),
              "the note names the missing MTL and the fallback");
        const EditMesh e = EditMesh::from_mesh(m);
        CHECK(count_id(e, 0) == e.tris.size() && e.imported_materials.empty(),
              "everything is DEFAULT");
    }
    {
        write_text(dir / "extra.mtl",
                   "newmtl Glow\nKd 0.1 0.1 0.1\nKe 2 1.5 1\nPr 0.3\nPm 0.8\nTr 0.25\nillum 1\n"
                   "newmtl Matte\nKd 0.5\nNs 900\nillum 1\n"
                   "newmtl Dull\nKd 0.5 0.5 0.5\nKs 0 0 0\nNs 900\n");
        const Mesh m = load("partial.obj",
                            "mtllib extra.mtl\n" + std::string(kCubeVerts) + kFaces[0] +
                                "usemtl Ghost\n" + kFaces[1] + "usemtl Glow\n" + kFaces[2] +
                                "usemtl Matte\n" + kFaces[3] + "usemtl Dull\n" + kFaces[4] +
                                "usemtl\n" + kFaces[5]);
        CHECK(!m.empty() && m.materials.size() == 3, "defined materials import beside a ghost");
        CHECK(has(note, "NOT IN MTL: Ghost") && has(note, "DEFAULT MATERIAL"),
              "the note names the undefined material");
        if (m.materials.size() == 3 && m.tri_material.size() == 12) {
            const ImportedMaterial& glow = m.materials[0];
            CHECK(glow.name == "Glow" && near(glow.roughness, 0.3f) && near(glow.metallic, 0.8f) &&
                      near(glow.opacity, 0.75f) && near3(glow.emission, {2.0f, 1.5f, 1.0f}),
                  "Pr, Pm, Tr and Ke are read (Pr wins over illum 1)");
            CHECK(near3(m.materials[1].albedo, glm::vec3(0.5f)) && m.materials[1].roughness == 1.0f,
                  "Kd with one value is grey; illum 1 is fully rough");
            CHECK(m.materials[2].roughness == 1.0f, "a black Ks is fully rough");
            const uint8_t expect[6] = {0, 0, kMaterialCount, kMaterialCount + 1,
                                       kMaterialCount + 2, 0};
            bool ok = true;
            for (size_t t = 0; t < 12; ++t) ok &= m.tri_material[t] == expect[t / 2];
            CHECK(ok, "faces before usemtl, after a bare usemtl, or naming a ghost are DEFAULT");
        }
    }
    {
        const Mesh m = load("nolib.obj", std::string(kCubeVerts) + "usemtl Wood\n" + kFaces[0]);
        CHECK(!m.empty() && m.materials.empty() && has(note, "NO MTL FOR Wood"),
              "usemtl without mtllib loads DEFAULT and says so");
    }
    {
        std::string junk = "\x01\x02\xff garbage\nnewmtl Odd\nKd banana 1\nNs\nd\nmap_Kd\n";
        junk += std::string("\0\0\0", 3) + "\nKe nope\n";
        write_text(dir / "broken.mtl", junk);
        write_text(dir / "notimage.png", "this is not a png");
        write_text(dir / "badtex.mtl", "newmtl Bad\nKd 0.3 0.3 0.3\nmap_Kd notimage.png\n");
        const Mesh m = load("broken.obj", "mtllib broken.mtl badtex.mtl\n" +
                                              std::string(kCubeVerts) + "usemtl Odd\n" +
                                              kFaces[0] + "usemtl Bad\n" + kFaces[1]);
        CHECK(!m.empty() && m.materials.size() == 2, "a broken MTL still yields what it can");
        if (m.materials.size() == 2) {
            CHECK(m.materials[0].name == "Odd" && near3(m.materials[0].albedo, glm::vec3(0.8f)) &&
                      m.materials[0].texture_state == ImportedTexture::None,
                  "unreadable statements keep their defaults");
            CHECK(m.materials[1].texture_state == ImportedTexture::Missing &&
                      near3(m.materials[1].albedo, glm::vec3(0.3f)),
                  "a texture that is not an image keeps Kd");
        }
        CHECK(has(note, "TEXTURE NOT READ: notimage.png"), "the note names the unreadable texture");
    }
    {
        fs::create_directories(dir / "lib");
        write_text(dir / "lib" / "my materials.mtl", "newmtl Spaced\nKd 0.1 0.2 0.3\n");
        write_text(dir / "far.mtl", "newmtl Far\nKd 0.9 0.8 0.7\n");
        const Mesh spaced = load("spaced.obj", "mtllib lib/my materials.mtl\n" +
                                                   std::string(kCubeVerts) + "usemtl Spaced\n" +
                                                   kFaces[0]);
        CHECK(spaced.materials.size() == 1 && note.empty(), "an mtllib name may contain spaces");
        const Mesh windows = load("windows.obj", "mtllib C:\\Models\\far.mtl\r\n" +
                                                     std::string(kCubeVerts) + "usemtl Far\r\n" +
                                                     kFaces[0]);
        CHECK(windows.materials.size() == 1 && windows.materials[0].name == "Far" && note.empty(),
              "a foreign absolute path is found beside the OBJ by name (CRLF too)");
    }
    {
        const Mesh m = load("plain.obj", std::string(kCubeVerts) + kFaces[0] + kFaces[1]);
        CHECK(!m.empty() && m.materials.empty() && m.tri_material.empty() && note.empty(),
              "an OBJ without materials loads exactly as before");
    }
    {
        // More materials than ids: 240 distinct ones on 240 triangles.
        std::string mtl, body;
        for (int i = 0; i < 240; ++i) {
            mtl += "newmtl M" + std::to_string(i) + "\nKd " + std::to_string(i / 240.0) + " 0.5 0.5\n";
            body += "v " + std::to_string(i) + " 0 0\nv " + std::to_string(i) + " 1 0\nv " +
                    std::to_string(i) + " 0 1\nusemtl M" + std::to_string(i) + "\nf -3 -2 -1\n";
        }
        write_text(dir / "many.mtl", mtl);
        const Mesh m = load("many.obj", "mtllib many.mtl\n" + body);
        bool in_range = m.tri_material.size() == 240;
        for (uint8_t id : m.tri_material) in_range &= id >= kMaterialCount;
        CHECK(m.materials.size() == (size_t)kImportedMaterialMax && in_range,
              "past 237 materials the table is full and every face keeps an imported id");
        CHECK(has(note, "3 MATERIALS PAST 237 MERGED BY COLOR"), "the note says materials merged");
    }

    fs::remove_all(dir);
    std::printf("obj_material_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
