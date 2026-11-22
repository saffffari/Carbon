#pragma once
// Sketch features and replay (GEOMETRY.md "Parametric sketch features").
//
// A Part is a flat, ordered list of features. Each feature is one sketch on
// one work plane, extruded as a new body or added to / cut from / intersected
// with bodies earlier features made. Replay evaluates the list from the
// document seed through geom::evaluate and either returns a complete mesh or
// names the feature that refused; it never returns a partial result.
//
// Pure and headless. The app (editor_part.cpp) owns publication and undo.
#include "sketch.hpp"

#include "../geom/ops.hpp"

#include <string>
#include <vector>

namespace photon::sketch {

// Numeric values are part of the .carbon-part contract: append only.
enum class PlaneKind : uint32_t {
    Origin = 0,      // XY / XZ / YZ through the document origin
    FeatureCap = 1,  // the sketch plane (start) or far cap (end) of a feature
    FeatureSide = 2, // the face swept from one sketch line of a feature
    Fixed = 3,       // captured numbers; does not follow later edits
};

struct PlaneRef {
    PlaneKind kind = PlaneKind::Origin;
    int axis = 0;            // Origin: 0 XY, 1 XZ, 2 YZ
    uint32_t feature = 0;    // FeatureCap / FeatureSide: the source feature
    bool end = true;         // FeatureCap: far cap (true) or sketch plane (false)
    uint32_t entity = 0;     // FeatureSide: line entity id in the source sketch
    bool flip = false;       // normal reversed against the derived one
    double offset = 0.0;     // along the resolved normal, millimetres
    geom::PlaneFrame fixed;  // Fixed: the captured frame
};

enum class FeatureMode : uint32_t { NewBody = 0, Add = 1, Cut = 2, Intersect = 3 };
const char* mode_word(FeatureMode mode); // "NEW BODY", "ADD", "CUT", "INTERSECT"

// A body is named by the feature that created it, never by a raw solid id of
// something another feature made. Seed bodies (present before the first
// feature) keep their solid id.
struct BodyRef {
    uint32_t feature = 0;        // 0: a seed body
    uint32_t seed_solid = kNone; // meaningful when feature == 0
    friend bool operator==(const BodyRef&, const BodyRef&) = default;
};

struct Feature {
    uint32_t id = 0;
    std::string name;
    PlaneRef plane;
    Sketch sketch;
    // Closed loops the solver does not own (arc polylines, Offset/Trim
    // results), in the same plane coordinates.
    std::vector<std::vector<glm::dvec2>> fixed_loops;
    FeatureMode mode = FeatureMode::NewBody;
    double distance = 0.0; // signed along the plane normal
    // Cut / Intersect only: span the targets completely along the plane
    // normal, both ways; resolved at replay, so it stays through when a
    // target grows. `distance` is kept but not used while this is set.
    bool through = false;
    std::vector<BodyRef> targets; // Add: one; Cut / Intersect: one or more
    int material = -1;            // NewBody: material preset for the body
};

struct Part {
    std::string name;
    std::vector<Feature> features;
    uint32_t next_feature = 1;

    bool empty() const { return features.empty(); }
    const Feature* feature(uint32_t id) const;
    Feature* feature(uint32_t id);
    // Append with a fresh id; returns the id.
    uint32_t add(Feature f);
    // Remove a feature. Refused (false) while a later feature sketches on it
    // or targets its body.
    bool remove(uint32_t id, std::string* error = nullptr);
};

struct FeatureState {
    uint32_t feature = 0;
    geom::PlaneFrame frame;        // resolved work plane
    double distance = 0.0;         // resolved signed distance (through: the span)
    uint32_t created = kNone;      // solid id of the body this feature created
    std::vector<uint32_t> bodies;  // solids this feature created or changed
    double ms = 0.0;
};

struct ReplayResult {
    bool ok = false;
    EditMesh mesh;
    std::vector<FeatureState> states; // evaluated features, in order
    uint32_t failed_feature = 0;
    geom::OpStatus status = geom::OpStatus::Ok;
    std::string message; // status-line text naming the feature that refused
    double total_ms = 0.0;
};

geom::PlaneFrame origin_plane(int axis);

// Resolve a plane reference against features already evaluated.
bool resolve_plane(const Part& part, const PlaneRef& ref,
                   const std::vector<FeatureState>& states, geom::PlaneFrame* out,
                   std::string* error = nullptr);

// Evaluate every feature in order from `seed`.
ReplayResult replay(const EditMesh& seed, const Part& part);

// Which plane reference does a picked planar face stand for? A face that
// coincides with a cap or a swept side of a feature that owns `solid` gets a
// semantic reference; any other face becomes a Fixed plane through `center`.
// `tolerance` is in millimetres.
PlaneRef match_face(const Part& part, const std::vector<FeatureState>& states,
                    const glm::dvec3& center, const glm::dvec3& normal, uint32_t solid,
                    double tolerance);

// The evaluated mesh of a part: every body, or (feature != 0) only the body
// that feature created, renumbered to solid 0. Used where a part is read as
// a geometry asset (Workshop components name one body with "#F<id>").
bool part_mesh(const Part& part, uint32_t feature, EditMesh* out, std::string* error = nullptr);

// The feature that created `solid`, or 0.
uint32_t body_feature(const std::vector<FeatureState>& states, uint32_t solid);

// "XY", "XZ +20.00", "F2 TOP", "F3 SIDE L4", "FIXED".
std::string plane_label(const Part& part, const PlaneRef& ref, double unit_scale = 1.0);

} // namespace photon::sketch
