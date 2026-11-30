#pragma once
#include "materials.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace photon {

// One mesh vertex, interleaved exactly as the mesh vertex shader consumes it:
//   location 0 = pos    (R32G32B32_SFLOAT)
//   location 1 = normal (R32G32B32_SFLOAT)
//   location 2 = rgba   (R8G8B8A8_UNORM)
struct MeshVertex {
    glm::vec3 pos;
    glm::vec3 normal;
    glm::u8vec4 color;
};

// A triangle mesh: an interleaved vertex buffer + a 32-bit index buffer
// (3 indices per triangle). Mirrors PointCloud's style/helpers.
struct Mesh {
    std::vector<MeshVertex> verts;
    std::vector<uint32_t> indices;
    glm::vec3 bmin{0.0f};
    glm::vec3 bmax{0.0f};
    // Imported materials (materials.hpp) that material ids >= kMaterialCount
    // address: per vertex in color.r for render meshes, per triangle in
    // tri_material for loader soups. Empty for sources without materials.
    // The renderers upload it beside the geometry.
    std::vector<ImportedMaterial> materials;
    // Loader soups only: one material id per triangle (empty = all DEFAULT).
    // EditMesh::from_mesh carries it through welding.
    std::vector<uint8_t> tri_material;

    size_t vertex_count() const { return verts.size(); }
    size_t triangle_count() const { return indices.size() / 3; }
    bool empty() const { return verts.empty() || indices.empty(); }
    glm::vec3 center() const { return 0.5f * (bmin + bmax); }
    float radius() const { return 0.5f * glm::length(bmax - bmin); }
};

} // namespace photon
