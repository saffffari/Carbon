#include "inspection.hpp"
#include "primitives.hpp"
#include <iostream>
int main() {
    using namespace photon;
    int checks = 0, failures = 0;
    auto check = [&](bool good, const char *text) {
        ++checks;
        if (!good) {
            ++failures;
            std::cerr << text << '\n';
        }
    };
    auto mesh = EditMesh::from_mesh(make_box(10, 20, 30));
    auto result = inspect_selection(mesh, 0, {0});
    check(result.valid, "body");
    check(glm::length((result.maximum - result.minimum) - glm::dvec3(10, 20, 30)) < 1e-8,
          "dimensions");
    check(std::abs(result.area - 2200) < 1e-6, "surface area");
    auto edges = inspect_selection(mesh, 2, {0});
    check(edges.valid && edges.distance > 0, "edge length");
    check(!inspect_selection(mesh, 3, {99999}).valid, "missing face");
    check(!inspect_selection(mesh, 0, {}).valid, "empty selection");
    for (uint32_t f = 0; f < mesh.faces.size(); ++f) {
        auto axes = face_axes(mesh, f);
        check(glm::length(axes[2] - mesh.faces[f].normal) < 1e-5, "local face normal");
        check(std::abs(glm::dot(axes[0], axes[2])) < 1e-5, "orthogonal tangent");
        check(glm::length(glm::cross(axes[0], axes[1]) - axes[2]) < 1e-5, "right handed");
    }
    std::cout << "inspection_test: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
