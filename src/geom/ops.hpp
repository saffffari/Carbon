#pragma once
// Photon Geometry operation boundary (GEOMETRY.md — normative contract).
//
// Every committed edit is a typed, serializable operation with explicit
// parameters and target ids. UI and command code build a GeometryOp and call
// geom::evaluate(); they never touch Manifold/Clipper2 directly. evaluate()
// is pure: it takes an immutable input snapshot and either returns a fully
// validated result mesh or a stable failure code — never a partial mutation.
//
// Distances/positions here are DOUBLE precision document units (canonical
// operation intent). The float EditMesh is the current evaluation carrier;
// conversion happens once at this boundary.
#include "profile.hpp"

#include "../edit_mesh.hpp"

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace photon::geom {

// Stable failure codes. UI maps these to OP-1 status strings (DESIGN.md);
// numeric values are part of the .6p persistence contract — append only.
enum class OpStatus : uint32_t {
    Ok = 0,
    InvalidTargets = 1,     // referenced body/face/edge does not exist
    InvalidParams = 2,      // non-finite, zero, or negative where not allowed
    OpenProfile = 3,        // profile loop is not closed / degenerate
    SelfIntersecting = 4,   // profile loops self- or cross-intersect
    NotPlanar = 5,          // target face (or profile plane) is not planar
    Unsupported = 6,        // topology this operation does not handle
    EvaluatorFailure = 7,   // solid evaluator rejected the inputs
    NonManifoldResult = 8,  // output failed mandatory solid validation
    EmptyResult = 9,        // operation removed the entire body
    Cancelled = 10,
    NoEffect = 11,          // the operation would change nothing (a cut that misses)
};

// Short all-caps status text for the command line (DESIGN.md failure language).
const char* status_label(OpStatus s);

enum class BoolMode : uint32_t { Add = 0, Cut = 1, Intersect = 2 };
enum class BodyBool : uint32_t { Union = 0, Difference = 1, Intersection = 2 };

// ---------------------------------------------------------------------------
// Operations (GEOMETRY.md operation model)
// ---------------------------------------------------------------------------

struct TransformBodies {
    std::vector<uint32_t> bodies;
    glm::dmat4 matrix{1.0};
};

struct DeleteBodies {
    std::vector<uint32_t> bodies;
};

// Extrude a planar profile along frame.z by `distance` (may be negative).
// Add with no targets creates a standalone body; Add with targets unions into
// the first target's id. Cut/Intersect apply to `targets` (empty = all bodies).
struct ExtrudeProfile {
    Profile profile;
    PlaneFrame frame;
    double distance = 0.0;
    BoolMode mode = BoolMode::Add;
    std::vector<uint32_t> targets;
};

// Move a planar face along its normal (PushPull lowered to a solid op):
// positive = outward (adds material), negative = inward (removes).
struct OffsetFace {
    uint32_t face = 0;
    double distance = 0.0;
};

// Drill a round hole along -frame.z starting at frame.origin.
struct Hole {
    PlaneFrame frame;
    double diameter = 0.0;
    double depth = 0.0;      // ignored when through
    bool through = true;
    std::vector<uint32_t> targets; // empty = all bodies
};

// Sink a closed profile into the body along -frame.z.
struct Pocket {
    Profile profile;
    PlaneFrame frame;
    double depth = 0.0;
    std::vector<uint32_t> targets;
};

// Straight-edge chamfer: equal setback `distance` on both adjacent faces.
// Edges must be straight feature edges between two planar faces.
struct ChamferEdges {
    std::vector<uint32_t> edges;
    double distance = 0.0;
};

struct BooleanBodies {
    std::vector<uint32_t> lhs, rhs;
    BodyBool mode = BodyBool::Difference;
};

// Cut bodies with the plane (frame.z = plane normal). The half on +z keeps the
// original body id; the -z half becomes a new body.
struct SplitBodies {
    std::vector<uint32_t> bodies;
    PlaneFrame plane;
};

// Reflect bodies across the plane (frame.z = mirror normal).
struct MirrorBodies {
    std::vector<uint32_t> bodies;
    PlaneFrame plane;
    bool keep_original = true;
};

struct LinearPattern {
    std::vector<uint32_t> bodies;
    glm::dvec3 step{0.0};   // translation between instances
    uint32_t count = 2;     // total instances including the original
};

struct CircularPattern {
    std::vector<uint32_t> bodies;
    glm::dvec3 axis_origin{0.0};
    glm::dvec3 axis_dir{0.0, 0.0, 1.0};
    double step_deg = 0.0;  // angle between instances
    uint32_t count = 2;     // total instances including the original
};

using GeometryOp =
    std::variant<TransformBodies, DeleteBodies, ExtrudeProfile, OffsetFace, Hole,
                 Pocket, ChamferEdges, BooleanBodies, SplitBodies, MirrorBodies,
                 LinearPattern, CircularPattern>;

// ---------------------------------------------------------------------------
// Result
// ---------------------------------------------------------------------------

struct OpTiming {
    double prepare_ms = 0.0;
    double evaluate_ms = 0.0;
    double validate_ms = 0.0;
    double rebuild_ms = 0.0;
    double total_ms = 0.0;
};

struct OperationResult {
    OpStatus status = OpStatus::EvaluatorFailure;
    EditMesh mesh;                      // the new revision; valid only when ok()
    std::vector<uint32_t> new_bodies;   // solid ids created by this operation
    OpTiming timing;
    std::string detail;                 // diagnostics for logs/tests, not the HUD
    bool ok() const { return status == OpStatus::Ok; }
};

// Evaluate `op` against an immutable snapshot. Untouched bodies keep their
// solid ids, logical face seeds, and materials; affected geometry carries
// face/material provenance through the evaluator. The input is never mutated.
OperationResult evaluate(const EditMesh& in, const GeometryOp& op);

} // namespace photon::geom
