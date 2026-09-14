#include "inspection.hpp"
#include "geom/profile.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace photon {
std::array<glm::vec3, 3> face_axes(const EditMesh &mesh, uint32_t face) {
    std::array<glm::vec3, 3> axes = {glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)};
    if (face >= mesh.faces.size() || !mesh.faces[face].planar)
        return axes;
    glm::dvec3 normal(mesh.faces[face].normal);
    if (!std::isfinite(glm::length(normal)) || glm::length(normal) < 1e-12)
        return axes;
    normal = glm::normalize(normal);
    glm::dvec3 tangent{};
    double longest = 0;
    for (const auto &edge : mesh.edges) {
        auto owned = [&](uint32_t triangle) {
            return triangle < mesh.tri_face.size() && mesh.tri_face[triangle] == face;
        };
        if (owned(edge.t0) == owned(edge.t1))
            continue;
        auto d = glm::dvec3(mesh.pos[edge.v1]) - glm::dvec3(mesh.pos[edge.v0]);
        d -= normal * glm::dot(d, normal);
        if (glm::dot(d, d) > longest) {
            longest = glm::dot(d, d);
            tangent = d;
        }
    }
    if (longest > 1e-20) {
        tangent = glm::normalize(tangent);
        int largest = 0;
        for (int i = 1; i < 3; ++i)
            if (std::abs(tangent[i]) > std::abs(tangent[largest]))
                largest = i;
        if (tangent[largest] < 0)
            tangent = -tangent;
        axes = {glm::vec3(tangent), glm::vec3(glm::cross(normal, tangent)), glm::vec3(normal)};
    } else {
        const auto frame = geom::PlaneFrame::from_normal({}, normal);
        axes = {glm::vec3(frame.x), glm::vec3(frame.y), glm::vec3(frame.z)};
    }
    return axes;
}
Inspection inspect_selection(const EditMesh &mesh, int kind, const std::vector<uint32_t> &ids) {
    Inspection result;
    if (ids.empty())
        return result;
    std::set<uint32_t> selected(ids.begin(), ids.end()), vertices, triangles;
    if (kind == 0) {
        for (uint32_t t = 0; t < mesh.tris.size(); ++t)
            if (t < mesh.tri_solid.size() && selected.contains(mesh.tri_solid[t]))
                triangles.insert(t);
    } else if (kind == 1) {
        for (auto id : ids) {
            if (id >= mesh.pos.size())
                return result;
            vertices.insert(id);
        }
    } else if (kind == 2) {
        result.distance = 0;
        for (auto id : ids) {
            if (id >= mesh.edges.size())
                return Inspection{};
            const auto &e = mesh.edges[id];
            vertices.insert(e.v0);
            vertices.insert(e.v1);
            result.distance += glm::length(glm::dvec3(mesh.pos[e.v1]) - glm::dvec3(mesh.pos[e.v0]));
        }
    } else if (kind == 3) {
        for (auto id : ids) {
            if (id >= mesh.faces.size())
                return result;
            triangles.insert(mesh.faces[id].tris.begin(), mesh.faces[id].tris.end());
        }
    } else
        return result;
    if (!triangles.empty())
        result.area = 0;
    for (auto t : triangles) {
        if (t >= mesh.tris.size())
            return Inspection{};
        const auto tri = mesh.tris[t];
        vertices.insert(tri.x);
        vertices.insert(tri.y);
        vertices.insert(tri.z);
        if (tri.x >= mesh.pos.size() || tri.y >= mesh.pos.size() || tri.z >= mesh.pos.size())
            return Inspection{};
        auto a = glm::dvec3(mesh.pos[tri.x]), b = glm::dvec3(mesh.pos[tri.y]),
             c = glm::dvec3(mesh.pos[tri.z]);
        result.area += .5 * glm::length(glm::cross(b - a, c - a));
    }
    if (vertices.empty())
        return result;
    result.minimum = glm::dvec3(std::numeric_limits<double>::max());
    result.maximum = -result.minimum;
    for (auto v : vertices) {
        if (v >= mesh.pos.size())
            return Inspection{};
        auto p = glm::dvec3(mesh.pos[v]);
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(p[i]))
                return Inspection{};
        result.minimum = glm::min(result.minimum, p);
        result.maximum = glm::max(result.maximum, p);
    }
    if (kind == 1 && ids.size() == 2)
        result.distance = glm::length(glm::dvec3(mesh.pos[ids[1]]) - glm::dvec3(mesh.pos[ids[0]]));
    if (kind == 3 && ids.size() == 2) {
        auto a = glm::dvec3(mesh.faces[ids[0]].normal), b = glm::dvec3(mesh.faces[ids[1]].normal);
        if (glm::length(a) > 1e-12 && glm::length(b) > 1e-12)
            result.angle_degrees = glm::degrees(
                std::acos(std::clamp(glm::dot(glm::normalize(a), glm::normalize(b)), -1.0, 1.0)));
    }
    result.valid = true;
    return result;
}
} // namespace photon
