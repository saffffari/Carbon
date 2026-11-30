#pragma once
#include "edit_mesh.hpp"
#include "ray_bvh.hpp"

#include <glm/glm.hpp>

#include <vector>

namespace photon {

// Zero-config object snapping. Queries resolve in priority tiers within one
// screen-space tolerance, so the strongest nearby snap always wins without
// any setup:
//   END > MID > CEN > QUAD          points on the bodies
//   > INT > X / Y / Z               tracking lines through anchor points
//   > ON-EDGE > ON-FACE             anywhere on a body
//   > GRID (or PLANE)               the construction plane: a grid point when
//                                   the pointer is near one, free in between
// Exact documents hand in their B-rep points (vertices, true midpoints, circle
// centres and quadrants, planar face centroids) instead of the tessellation's,
// so a hole snaps to its centre, not to every facet of its rim. The last two
// tiers guarantee a pick always lands SOMEWHERE sensible.
enum class SnapType { None, End, Mid, Cen, OnEdge, OnFace, Plane, Intersection, Quad, Grid, Track };
inline const char* snap_name(SnapType t) {
    switch (t) {
        case SnapType::End: return "END";
        case SnapType::Mid: return "MID";
        case SnapType::Cen: return "CEN";
        case SnapType::Quad: return "QUAD";
        case SnapType::OnEdge: return "EDGE";
        case SnapType::OnFace: return "FACE";
        case SnapType::Plane: return "PLANE";
        case SnapType::Grid: return "GRID";
        case SnapType::Intersection: return "INT";
        case SnapType::Track: return "TRACK";
        default: return "";
    }
}

struct SnapHit {
    SnapType type = SnapType::None;
    glm::vec3 point{0.0f}; // world
    glm::vec2 px{0.0f};    // projected screen position (glyph anchor)
    uint32_t solid = EditMesh::kNone; // source body for ownership-aware tools
    // Tracking (TRACK / INT): the anchor the line runs from and which axis of
    // the construction frame it follows (0 x, 1 y, 2 normal); a second one for
    // an intersection of two tracking lines.
    glm::vec3 from{0.0f}, from2{0.0f};
    int axis = -1, axis2 = -1;
    bool valid() const { return type != SnapType::None; }
};

// A B-rep point handed in by an exact document.
struct ExactSnapPoint {
    glm::vec3 p;
    SnapType type; // End, Mid, Cen or Quad
    uint32_t solid;
};

// What a query snaps to besides the bodies.
struct SnapContext {
    // Construction frame: the plane the grid is drawn on (origin, in-plane x
    // and y, normal n). Tracking lines run along x, y and n.
    glm::vec3 origin{0.0f}, x{1.0f, 0.0f, 0.0f}, y{0.0f, 1.0f, 0.0f}, n{0.0f, 0.0f, 1.0f};
    bool objects = true;  // END .. ON-EDGE
    bool edges = true;    // the ON-EDGE tier (a drop sits on faces, not edges)
    bool grid = true;     // plane hits land on the visible grid
    float grid_base = 10.0f;   // finest real pitch, scene units (decades above it)
    float grid_cell_px = 12.0f; // snap to the finest decade at least this far apart on screen
    float grid_snap_px = 8.0f;  // ...when within this (and a third of a cell) of a grid point
    std::vector<glm::vec3> anchors; // tracking anchors, most important first
    const RayBvh* bvh = nullptr;    // the mesh's ray accelerator, when built
};

class SnapEngine {
public:
    // Re-harvest candidates after any topology/geometry change. With `exact`,
    // its points replace the tessellation's vertices and midpoints.
    void rebuild(const EditMesh& em, const std::vector<ExactSnapPoint>* exact = nullptr);
    // Best snap near the cursor. vp = proj*view, viewport in px, cursor in px.
    // moving (optional, size == em.pos.size()): verts to ignore (a dragged face
    // never snaps to itself).
    SnapHit query(const EditMesh& em, const glm::vec2& cursor, const glm::mat4& vp,
                  const glm::vec2& viewport, const glm::vec3& ray_origin,
                  const glm::vec3& ray_dir, const SnapContext& ctx, float tol_px = 12.0f,
                  const std::vector<uint8_t>* moving = nullptr) const;
    // The grid pitch a query snaps to at world point p (the finest drawn
    // decade at least ctx.grid_cell_px apart on screen there); *spacing_px
    // receives that pitch's size on screen.
    static float grid_pitch(const SnapContext& ctx, const glm::mat4& vp, const glm::vec2& viewport,
                            const glm::vec3& p, float* spacing_px = nullptr);

private:
    struct Cand {
        glm::vec3 p;
        SnapType t;
        uint32_t v0 = EditMesh::kNone, v1 = EditMesh::kNone; // source verts (skip-if-moving)
        uint32_t solid = EditMesh::kNone;
    };
    std::vector<Cand> cands_;
    struct EdgeCand { uint32_t v0, v1, solid; };
    std::vector<EdgeCand> feat_edges_; // source edge and body, for ON-EDGE
};

} // namespace photon
