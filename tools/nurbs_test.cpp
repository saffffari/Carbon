#include "nurbs.hpp"
#include "alu/jsonio.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>

using namespace photon;
static int passed = 0, failed = 0;
#define CHECK(x, name) do { if (x) ++passed; else { ++failed; std::printf("FAIL: %s\n", name); } } while (0)

int main() {
    auto patch = nurbs::planar_patch(100, 80);
    std::string error;
    nurbs::SurfaceSample sample;
    CHECK(nurbs::validate(patch, &error), "bicubic patch validates");
    CHECK(nurbs::evaluate(patch, 0, 0, &sample) && glm::length(sample.position) < 1e-12,
          "clamped patch begins at corner pole");
    CHECK(nurbs::evaluate(patch, 1, 1, &sample) &&
          glm::length(sample.position - glm::dvec3(100, 80, 0)) < 1e-12,
          "clamped patch includes right endpoint");
    CHECK(nurbs::evaluate(patch, .3, .7, &sample) &&
          glm::length(sample.position - glm::dvec3(30, 56, 0)) < 1e-11,
          "affine reproduction at interior parameter");
    CHECK(glm::length(sample.du - glm::dvec3(100, 0, 0)) < 1e-11 &&
          glm::length(sample.dv - glm::dvec3(0, 80, 0)) < 1e-11,
          "analytic derivatives reproduce planar tangent frame");
    const auto previous = sample;
    CHECK(!nurbs::evaluate(patch, -.01, .5, &sample) && sample.position == previous.position,
          "out-of-domain evaluation leaves output untouched");

    nurbs::Curve arc;
    arc.degree = 2; arc.knots = {0, 0, 0, 1, 1, 1};
    arc.poles = {{{1,0,0},1}, {{1,1,0},std::sqrt(.5)}, {{0,1,0},1}};
    bool unit_circle = true;
    for (int i = 0; i <= 100; ++i) {
        glm::dvec3 p;
        unit_circle &= nurbs::evaluate(arc, i / 100.0, &p) && std::abs(glm::length(p) - 1.0) < 2e-14;
    }
    CHECK(unit_circle, "rational quadratic represents exact quarter circle");
    nurbs::Surface cylinder;
    cylinder.degree_u = 2; cylinder.degree_v = 1;
    cylinder.count_u = 3; cylinder.count_v = 2;
    cylinder.knots_u = arc.knots; cylinder.knots_v = {0, 0, 1, 1};
    cylinder.poles = arc.poles;
    for (auto p : arc.poles) { p.position.z = 5; cylinder.poles.push_back(p); }
    CHECK(nurbs::evaluate(cylinder, .5, .4, &sample) &&
          std::abs(glm::length(glm::dvec2(sample.position)) - 1) < 1e-14 &&
          std::abs(sample.position.z - 2) < 1e-14, "rational tensor product gives quarter cylinder");
    CHECK(std::abs(glm::dot(sample.position * glm::dvec3(1,1,0), sample.du)) < 1e-12 &&
          glm::length(sample.dv - glm::dvec3(0,0,5)) < 1e-12, "rational surface derivatives tangent to cylinder");
    Mesh mesh;
    CHECK(nurbs::tessellate(cylinder, 24, 8, &mesh, &error) &&
          mesh.verts.size() == 225 && mesh.indices.size() == 1152,
          "bounded derived mesh uses requested resolution");
    bool winding = true;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto& a = mesh.verts[mesh.indices[i]];
        const auto& b = mesh.verts[mesh.indices[i+1]];
        const auto& c = mesh.verts[mesh.indices[i+2]];
        winding &= glm::dot(glm::cross(b.pos - a.pos, c.pos - a.pos), a.normal) > 0;
    }
    CHECK(winding, "derived triangle winding agrees with analytic normals");
    const auto base_mesh = mesh;
    CHECK(!nurbs::tessellate(cylinder, 0, 8, &mesh) && mesh.indices == base_mesh.indices,
          "invalid tessellation is atomic");
    auto bad = patch;
    bad.poles[3].weight = 0;
    CHECK(!nurbs::validate(bad), "zero rational weight rejected");
    bad = patch; bad.poles[3].position.x = std::numeric_limits<double>::quiet_NaN();
    CHECK(!nurbs::validate(bad), "nonfinite pole rejected");
    bad = patch; bad.knots_u[4] = -.5;
    CHECK(!nurbs::validate(bad), "decreasing knot vector rejected");
    bad = patch; bad.units = "inch";
    CHECK(!nurbs::validate(bad), "ambiguous or unsupported unit conversion rejected");
    bad = patch; bad.poles.pop_back();
    CHECK(!nurbs::validate(bad), "control-grid size mismatch rejected");
    bad = patch; for (auto& p : bad.poles) p.position = glm::dvec3(0);
    CHECK(!nurbs::tessellate(bad, 8, 8, &mesh), "collapsed patch cannot publish a mesh");

    std::string directory = (std::filesystem::temp_directory_path() / "carbon-nurbs-test-XXXXXX").string();
    if (!mkdtemp(directory.data())) { std::printf("Cannot create test directory\n"); return 1; }
    struct Cleanup { std::string path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{directory};
    const auto path = (std::filesystem::path(directory) / "source.carbon-surface").string();
    const auto contents = [](const std::string& file) {
        std::ifstream stream(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    cylinder.name = "Quarter cylinder";
    CHECK(nurbs::save(cylinder, path, &error), "native surface save");
    nurbs::Surface loaded;
    CHECK(nurbs::load(path, &loaded, &error) && loaded.name == cylinder.name &&
          loaded.knots_u == cylinder.knots_u && loaded.poles[1].weight == cylinder.poles[1].weight,
          "native save/load preserves doubles and metadata");
    CHECK(nurbs::evaluate(loaded, .35, .8, &sample) && std::abs(sample.position.z - 4) < 1e-14,
          "restored surface remains editable/evaluable");
    const std::string original = contents(path);
    auto edited = loaded; edited.poles[1].position.z += 1;
    CHECK(!nurbs::save(edited, path, &error) && contents(path) == original,
          "saving an opened source preserves its exact bytes");
    const auto copy = (std::filesystem::path(directory) / "copy.carbon-surface").string();
    CHECK(nurbs::save(edited, copy, &error) && nurbs::load(copy, &loaded, &error) &&
          loaded.poles[1].position.z == edited.poles[1].position.z && contents(path) == original,
          "new copy atomically publishes complete edited data without changing source");
    const auto link = (std::filesystem::path(directory) / "link.carbon-surface").string();
    std::filesystem::create_symlink(path, link);
    CHECK(!nurbs::save(edited, link, &error) && std::filesystem::is_symlink(link) &&
          std::filesystem::read_symlink(link) == path && contents(path) == original,
          "existing source symlink and its target are preserved");
    const auto dangling = (std::filesystem::path(directory) / "dangling.carbon-surface").string();
    const auto absent = (std::filesystem::path(directory) / "absent.carbon-surface").string();
    std::filesystem::create_symlink(absent, dangling);
    CHECK(!nurbs::save(edited, dangling, &error) && std::filesystem::is_symlink(dangling) &&
          !std::filesystem::exists(absent), "dangling symlink is neither followed nor replaced");
    auto invalid = edited; invalid.poles[0].weight = 0;
    CHECK(!nurbs::save(invalid, absent, &error) && !std::filesystem::exists(absent),
          "failed validation publishes no destination");
    bool clean = true;
    for (const auto& entry : std::filesystem::directory_iterator(directory))
        clean &= entry.path().filename().string().find(".carbon-surface.carbon-") == std::string::npos;
    CHECK(clean, "no incomplete publication files remain");
    auto malformed = alu::JValue::make_object();
    malformed.set("schema", alu::JValue::of("carbon.surface/v1"));
    const auto malformed_path = (std::filesystem::path(directory) / "malformed.carbon-surface").string();
    alu::json_save_file(malformed_path, malformed, &error);
    const auto name_before = loaded.name;
    CHECK(!nurbs::load(malformed_path, &loaded, &error) && loaded.name == name_before, "malformed native load is atomic");
    CHECK(!nurbs::save(cylinder, path + ".step", &error), "native save cannot overwrite STEP source format");
    std::printf("nurbs_test: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
