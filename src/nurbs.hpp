#pragma once

#include "mesh.hpp"

#include <string>

namespace photon::nurbs {

struct Pole {
    glm::dvec3 position{};
    double weight = 1.0;
};

struct Curve {
    uint32_t degree = 3;
    std::vector<double> knots;
    std::vector<Pole> poles;
};

// Canonical authoring data is double precision. Display/export triangles are
// derived from this untrimmed rational B-spline patch, never its source of truth.
struct Surface {
    std::string name = "NURBS PATCH";
    std::string units = "mm";
    uint32_t degree_u = 3, degree_v = 3;
    uint32_t count_u = 4, count_v = 4;
    std::vector<double> knots_u, knots_v;
    std::vector<Pole> poles; // v-major: pole(v,u) = poles[v * count_u + u]
};

struct SurfaceSample {
    glm::dvec3 position{}, du{}, dv{};
};

bool validate(const Curve& curve, std::string* error = nullptr);
bool validate(const Surface& surface, std::string* error = nullptr);
bool evaluate(const Curve& curve, double u, glm::dvec3* point, std::string* error = nullptr);
bool evaluate(const Surface& surface, double u, double v, SurfaceSample* sample,
              std::string* error = nullptr);
Surface planar_patch(double width_mm = 100, double height_mm = 100);
bool tessellate(const Surface& surface, uint32_t segments_u, uint32_t segments_v,
                Mesh* mesh, std::string* error = nullptr);
bool save(const Surface& surface, const std::string& path, std::string* error = nullptr);
bool load(const std::string& path, Surface* surface, std::string* error = nullptr);

} // namespace photon::nurbs
