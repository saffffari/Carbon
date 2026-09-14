#pragma once
// Lightweight planar profiles (GEOMETRY.md P1): closed 2D loops on a work
// plane. Double precision; loops live in frame-local coordinates. Outer loops
// wind CCW, holes CW (the classifier normalizes this). Offsets and 2D booleans
// run through manifold::CrossSection (Clipper2) inside profile.cpp — callers
// never see the third-party API.
#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace photon {
struct EditMesh;
}

namespace photon::geom {

// Right-handed orthonormal work-plane frame; z is the plane normal.
struct PlaneFrame {
    glm::dvec3 origin{0.0};
    glm::dvec3 x{1.0, 0.0, 0.0};
    glm::dvec3 y{0.0, 1.0, 0.0};
    glm::dvec3 z{0.0, 0.0, 1.0};

    static PlaneFrame from_normal(const glm::dvec3& origin, const glm::dvec3& normal);
    glm::dvec3 to_world(const glm::dvec2& p) const { return origin + x * p.x + y * p.y; }
    glm::dvec2 to_plane(const glm::dvec3& p) const {
        const glm::dvec3 d = p - origin;
        return {glm::dot(d, x), glm::dot(d, y)};
    }
};

struct Profile {
    std::vector<std::vector<glm::dvec2>> loops;
    bool empty() const;
    double signed_area() const; // sum over loops (holes negative once normalized)
};

enum class ProfileBool : uint32_t { Union = 0, Difference = 1, Intersection = 2 };

// --- validation / normalization ---------------------------------------------
// A profile is valid when every loop has >= 3 distinct points, loops do not
// self- or cross-intersect, and total area is positive. normalize() fixes
// winding (outers CCW, holes CW) and drops zero-area slivers; it returns false
// (and empties the profile) for self-intersecting or degenerate input.
bool normalize(Profile* p);
bool is_valid(const Profile& p);

// --- constructions -----------------------------------------------------------
Profile make_rect(const glm::dvec2& a, const glm::dvec2& b);
Profile make_circle(const glm::dvec2& center, double diameter, int segments = 0);
// Rounded-end slot: full-radius arcs capping a rect from a to b, width wide.
Profile make_slot(const glm::dvec2& a, const glm::dvec2& b, double width,
                  int segments_per_cap = 0);
// Circular arc polyline (OPEN — for polyline building, not a closed profile).
std::vector<glm::dvec2> arc_points(const glm::dvec2& center, double radius,
                                   double a0_rad, double a1_rad, int segments = 0);

// Chord-tolerance default segment count for a full circle of `radius`.
int circle_segments(double radius);

// --- 2D operations (Clipper2 via manifold::CrossSection) ---------------------
// delta > 0 grows, < 0 shrinks. Square joins keep CAD corners crisp; arcs stay
// round because they are already tessellated.
Profile offset(const Profile& p, double delta);
Profile profile_boolean(const Profile& a, const Profile& b, ProfileBool op);

// --- mesh bridge -------------------------------------------------------------
// Ordered boundary loops of a planar logical face, projected into *frame
// (built from the face plane). Returns an empty profile when the face is
// missing, non-planar, or its boundary cannot be chained into closed loops.
Profile face_profile(const EditMesh& em, uint32_t face, PlaneFrame* frame);

} // namespace photon::geom
