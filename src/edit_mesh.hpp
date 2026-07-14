#pragma once
#include "mesh.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace photon {

// The CAD-side source of truth: a WELDED triangle mesh with logical topology on
// top — logical faces (what a user means by "face": one side of a box, the
// barrel of a cylinder), unique edges classified as feature/smooth, and solid
// ids (connected components / imported B-rep solids). The render Mesh (soup
// with crease-aware normals) is DERIVED from this via to_render_mesh(); all
// edits mutate EditMesh and re-derive.
//
// Logical faces come from region-growing across smooth edges (dihedral below
// the crease angle). For STEP imports the tessellator assigns exact B-rep face
// ids instead and rebuild_topology() respects them (seed_face_ids).
struct EditMesh {
    static constexpr uint32_t kNone = 0xffffffffu;

    // --- geometry -----------------------------------------------------------
    std::vector<glm::vec3> pos;      // welded vertex positions
    std::vector<glm::uvec3> tris;    // triangles (indices into pos)

    // --- topology (derived by rebuild_topology) ------------------------------
    std::vector<uint32_t> tri_face;  // tri -> logical face id
    struct Face {
        std::vector<uint32_t> tris;  // member triangles
        glm::vec3 normal{0.0f};      // area-weighted average (unit)
        glm::vec3 center{0.0f};      // area-weighted centroid
        uint32_t solid = 0;          // owning solid (connected component)
        bool planar = false;         // true if all member tris are coplanar-ish
    };
    std::vector<Face> faces;

    struct Edge {
        uint32_t v0 = 0, v1 = 0;     // v0 < v1
        uint32_t t0 = kNone, t1 = kNone; // adjacent triangles (t1 == kNone: boundary)
        bool feature = false;        // boundary OR between two different logical faces
    };
    std::vector<Edge> edges;
    uint32_t solid_count = 0;

    glm::vec3 bmin{0.0f}, bmax{0.0f};

    // --- build / derive ------------------------------------------------------
    // Weld a render-mesh soup (STL/OBJ/PLY) into shared vertices, drop
    // degenerates, then rebuild topology. weld_eps is RELATIVE to the bbox
    // diagonal (1e-6 is a good default).
    static EditMesh from_mesh(const Mesh& soup, float rel_weld_eps = 1e-6f,
                              float crease_deg = 30.0f);

    // Recompute faces/edges/solids/bounds from pos+tris. If seed_face_ids is
    // non-null (size == tris.size(), from a STEP tessellation) logical faces
    // follow it verbatim; otherwise faces grow across smooth edges.
    void rebuild_topology(float crease_deg = 30.0f,
                          const std::vector<uint32_t>* seed_face_ids = nullptr);

    // Derive the drawable soup: verts duplicated per (vertex, face) with
    // normals smoothed WITHIN a logical face and hard across faces.
    // out_tri_src (optional) maps each render triangle back to the EditMesh
    // triangle index (for picking).
    Mesh to_render_mesh(std::vector<uint32_t>* out_tri_src = nullptr) const;

    // Unique feature-edge line list (world space, 2 verts per line) for the
    // wireframe / edge-overlay renderer.
    std::vector<glm::vec3> feature_edge_lines() const;

    // --- queries -------------------------------------------------------------
    bool empty() const { return pos.empty() || tris.empty(); }
    glm::vec3 center() const { return 0.5f * (bmin + bmax); }
    float radius() const { return 0.5f * glm::length(bmax - bmin); }
    glm::vec3 tri_normal(uint32_t t) const;
    float tri_area(uint32_t t) const;

    // Vertices used by a face / a solid / an edge (unique, ascending).
    std::vector<uint32_t> face_verts(uint32_t face) const;
    std::vector<uint32_t> solid_verts(uint32_t solid) const;

    // --- edits (geometry only; caller re-derives render data) ----------------
    void transform_verts(const std::vector<uint32_t>& verts, const glm::mat4& M);
    void recompute_bounds();
};

} // namespace photon
