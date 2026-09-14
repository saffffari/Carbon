// Headless self-test of Carbon's Blender hand-off package: scene/material
// metadata, exact translated-instance sharing, compact mesh payloads, honest
// triangle/SubD policy, conservative render finishing, and non-destructive
// failure behavior.
#include "blender_export.hpp"
#include "primitives.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace photon;

static int checks = 0, fails = 0;
#define CHECK(cond, msg)                                                         \
    do {                                                                         \
        ++checks;                                                                \
        if (!(cond)) {                                                           \
            ++fails;                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
        }                                                                        \
    } while (0)

static std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in),
                       std::istreambuf_iterator<char>());
}

static size_t count_string(const std::string& text, const std::string& needle) {
    size_t count = 0, at = 0;
    while ((at = text.find(needle, at)) != std::string::npos) {
        ++count;
        at += needle.size();
    }
    return count;
}

static std::filesystem::path fresh_temp(const char* label) {
    const auto tick = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           (std::string("carbon-") + label + "-" + std::to_string(tick));
}

int main() {
    const std::filesystem::path temp_root = fresh_temp("blender-export-test");
    std::filesystem::create_directories(temp_root);

    // Two translated copies must become two objects sharing one mesh payload.
    EditMesh copies = EditMesh::from_mesh(make_box(20.0f, 10.0f, 5.0f));
    const std::vector<uint32_t> new_vertices = copies.duplicate_solids({0});
    copies.transform_verts(new_vertices,
                           glm::translate(glm::mat4(1.0f), glm::vec3(75, -12, 8)));
    copies.rebuild_topology();

    BlenderExportOptions options;
    options.source_path = "/work/frame \"alpha\".aluframe";
    options.hidden_solids = {0, 1};
    BlenderEntityMetadata first;
    first.solid_id = 0;
    first.entity_id = 42;
    first.name = "PROFILE 8 40X40\nA";
    first.kind = "profile";
    first.supplier = "item Industrietechnik (item24.com)";
    first.catalog_key = "item-8-4040";
    first.article_no = "0.0.026.03";
    first.article_verified = true;
    options.entities.push_back(first);
    BlenderEntityMetadata second = first;
    second.solid_id = 1;
    second.entity_id = 43;
    second.name = "PROFILE 8 40X40 B";
    options.entities.push_back(second);

    const std::filesystem::path package = temp_root / "frame-blender";
    BlenderExportStats stats;
    std::string err;
    const bool ok = save_blender_package(package.string(), copies, options, &stats, &err);
    CHECK(ok, "translated-copy package exports");
    CHECK(err.empty(), "successful export leaves no error");
    CHECK(stats.instance_count == 2, "two solids export as two instances");
    CHECK(stats.unique_geometry_count == 1, "translated copies share one geometry");
    CHECK(stats.vertex_count == 8 && stats.triangle_count == 12,
          "shared geometry is counted once");
    CHECK(std::filesystem::is_regular_file(package / "scene.json"),
          "package contains scene manifest");
    CHECK(std::filesystem::is_regular_file(package / "import_carbon.py"),
          "package contains Blender importer");

    const std::string manifest = read_text(package / "scene.json");
    CHECK(manifest.find("2photon.carbon-blender/v1") != std::string::npos,
          "manifest schema is versioned");
    CHECK(count_string(manifest, "\"solid_id\"") == 2,
          "manifest records both instances");
    CHECK(count_string(manifest, "\"file\": \"meshes/") == 1,
          "manifest records one shared payload");
    CHECK(manifest.find("0.0.026.03") != std::string::npos,
          "manifest retains real article number");
    CHECK(manifest.find("PROFILE 8 40X40\\nA") != std::string::npos,
          "manifest JSON-escapes metadata");
    CHECK(manifest.find("evaluated Carbon triangles preserved verbatim") != std::string::npos,
          "manifest states the triangle policy honestly");
    CHECK(manifest.find("no separately licensed Carbon texture maps embedded") !=
              std::string::npos,
          "manifest records portable imperfection provenance");
    CHECK(manifest.find("\"bevel_enabled\": true") != std::string::npos,
          "closed box receives conservative render-bevel recommendation");

    std::filesystem::path cmesh;
    for (const auto& entry : std::filesystem::directory_iterator(package / "meshes"))
        if (entry.path().extension() == ".cmesh") cmesh = entry.path();
    std::ifstream payload(cmesh, std::ios::binary);
    char magic[8] = {};
    uint32_t nv = 0, nt = 0, nf = 0;
    payload.read(magic, 8);
    payload.read(reinterpret_cast<char*>(&nv), 4);
    payload.read(reinterpret_cast<char*>(&nt), 4);
    payload.read(reinterpret_cast<char*>(&nf), 4);
    CHECK(std::string(magic, 8) == std::string("CBMESH1\0", 8),
          "mesh payload magic is stable");
    CHECK(nv == 8 && nt == 12 && nf == 6, "mesh payload header keeps box topology");
    const uintmax_t expected_bytes = 20 + nv * 12 + nt * 12 + nt + nt * 4 + nf;
    CHECK(std::filesystem::file_size(cmesh) == expected_bytes,
          "mesh payload length matches declared arrays");

    const std::string script = read_text(package / "import_carbon.py");
    CHECK(script.find("scene.render.engine = \"CYCLES\"") != std::string::npos,
          "importer configures Cycles");
    CHECK(script.find("bpy.data.scenes.new") != std::string::npos,
          "importer isolates each hand-off in a new Blender scene");
    CHECK(script.find("CARBON_RENDER_BEVEL") != std::string::npos,
          "importer applies eligible render-only bevels");
    CHECK(script.find("carbon_subdivision_policy") != std::string::npos,
          "importer labels disabled SubD policy");
    CHECK(script.find("metal_grain.png") == std::string::npos &&
              script.find("scratches.png") == std::string::npos,
          "importer does not redistribute licensed maps");

    // Different material provenance is a different shared mesh definition.
    EditMesh material_split = copies;
    material_split.set_material_solids({1}, 5); // BRASS
    const std::filesystem::path material_package = temp_root / "materials-blender";
    BlenderExportStats material_stats;
    err.clear();
    CHECK(save_blender_package(material_package.string(), material_split, {},
                               &material_stats, &err),
          "material-split package exports");
    CHECK(material_stats.unique_geometry_count == 2,
          "different material provenance prevents false instance sharing");

    // Open surfaces stay triangles with clean shading, but do not get an
    // unsafe bevel/weighted-normal stack.
    EditMesh plane = EditMesh::from_mesh(make_plane(20.0f, 10.0f));
    const std::filesystem::path plane_package = temp_root / "plane-blender";
    err.clear();
    CHECK(save_blender_package(plane_package.string(), plane, {}, nullptr, &err),
          "open-surface package exports");
    CHECK(read_text(plane_package / "scene.json").find("\"bevel_enabled\": false") !=
              std::string::npos,
          "open surface does not receive automatic bevel");

    // Existing output is sacred: the exporter must fail instead of replacing
    // or mixing with a prior hand-off directory.
    const std::filesystem::path occupied = temp_root / "occupied";
    std::filesystem::create_directories(occupied);
    {
        std::ofstream sentinel(occupied / "KEEP.txt");
        sentinel << "user data";
    }
    err.clear();
    CHECK(!save_blender_package(occupied.string(), copies, options, nullptr, &err),
          "existing target is refused");
    CHECK(read_text(occupied / "KEEP.txt") == "user data",
          "existing target remains untouched");

    EditMesh malformed = copies;
    malformed.tri_material.pop_back();
    const std::filesystem::path malformed_package = temp_root / "malformed";
    err.clear();
    CHECK(!save_blender_package(malformed_package.string(), malformed, {}, nullptr, &err),
          "malformed bookkeeping fails closed");
    CHECK(!std::filesystem::exists(malformed_package),
          "validation failure creates no partial package");

    std::error_code cleanup_error;
    if (std::getenv("SIXP_KEEP_BLENDER_TEST_OUTPUT")) {
        std::printf("blender_export_test: kept %s\n", temp_root.c_str());
    } else {
        std::filesystem::remove_all(temp_root, cleanup_error);
        CHECK(!cleanup_error, "test package cleanup succeeds");
    }
    std::printf("blender_export_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
