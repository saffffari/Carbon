#pragma once
#include "edit_mesh.hpp"

#include <glm/glm.hpp>

#include <vector>

namespace photon {

// Zero-config object snapping. Candidates are harvested from the EditMesh
// (feature verts = END, feature-edge midpoints = MID, face centroids = CEN);
// queries resolve in priority tiers within one screen-space tolerance, so the
// strongest nearby snap always wins without any setup:
//   END > MID > CEN > ON-EDGE > ON-FACE > construction plane (z = 0).
// The last two tiers guarantee a drag always lands SOMEWHERE sensible.
enum class SnapType { None, End, Mid, Cen, OnEdge, OnFace, Plane, Intersection };

inline const char* snap_name(SnapType t) {
    switch (t) {
        case SnapType::End: return "END";
        case SnapType::Mid: return "MID";
        case SnapType::Cen: return "CEN";
        case SnapType::OnEdge: return "EDGE";
        case SnapType::OnFace: return "FACE";
        case SnapType::Plane: return "PLANE";
        case SnapType::Intersection: return "INT";
        default: return "";
    }
}

struct SnapHit {
    SnapType type = SnapType::None;
    glm::vec3 point{0.0f}; // world
    glm::vec2 px{0.0f};    // projected screen position (glyph anchor)
    uint32_t solid = EditMesh::kNone; // source body for ownership-aware tools
    bool valid() const { return type != SnapType::None; }
};

class SnapEngine {
public:
    // Re-harvest candidates after any topology/geometry change. `moving` marks
    // verts under live edit — their candidates are skipped during a drag (you
    // never want to snap the dragged face to itself).
    void rebuild(const EditMesh& em);

    // Best snap near the cursor. vp = proj*view, viewport in px, cursor in px.
    // fallback_plane_z: the construction plane used when nothing else is near
    // (typically the drag's base-point height for Move, 0 otherwise).
    // moving (optional, size == em.pos.size()): verts to ignore.
    SnapHit query(const EditMesh& em, const glm::vec2& cursor, const glm::mat4& vp,
                  const glm::vec2& viewport, const glm::vec3& ray_origin,
                  const glm::vec3& ray_dir, float tol_px = 12.0f,
                  float fallback_plane_z = 0.0f,
                  const std::vector<uint8_t>* moving = nullptr) const;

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
