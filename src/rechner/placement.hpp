#pragma once

#include "document.hpp"

#include <limits>
#include <string>
#include <vector>

namespace photon::rechner {

// Placement is a local, deterministic seating operation.  It does not solve
// or propagate a graph of assembly constraints.
enum class PlacementError {
    None,
    InvalidRequest,
    ChildInstanceMissing,
    TargetInstanceMissing,
    ChildPortMissing,
    TargetPortMissing,
    SameInstance,
    TargetDependsOnChild,
    PortKindMismatch,
    InterfaceMismatch,
    GenderMismatch,
    ThreadMismatch,
    PoseResolutionFailed,
};

struct PortCompatibility {
    PlacementError error = PlacementError::None;
    std::string detail;
    int score = 0; // semantic score only; higher is a more specific match

    bool compatible() const { return error == PlacementError::None; }
};

// Compatibility is symmetric.  Empty interface/thread fields are wildcards;
// two populated fields must agree.  Neutral gender mates with any gender,
// while two equal non-neutral genders are rejected.
PortCompatibility evaluate_port_compatibility(const PortDefinition& a,
                                               const PortDefinition& b,
                                               MateKind kind);

struct MateCandidate {
    PortRef target;
    int compatibility_score = 0; // descending
    double distance_mm = 0.0;    // ascending after semantic score
};

struct MateCandidateResult {
    PlacementError error = PlacementError::None;
    std::string detail;
    std::vector<MateCandidate> candidates;

    bool ok() const { return error == PlacementError::None; }
};

// The returned order is independent of document insertion order: semantic
// score, distance, target instance ID, then port key.
MateCandidateResult find_mate_candidates(
    const AssemblyDocument& doc, const PortRef& child, MateKind kind,
    const glm::dvec3& query_world,
    double maximum_distance_mm = std::numeric_limits<double>::infinity());

struct SeatRequest {
    PortRef child;
    PortRef target;
    MateKind kind = MateKind::Coincident;
    double offset_mm = 0.0; // along target-port local +Z
    double angle_deg = 0.0; // roll around target-port local +Z
    bool flip = false;      // 180 degrees around target-port local +X
};

struct SeatResult {
    PlacementError error = PlacementError::None;
    std::string detail;
    Pose child_pose;       // local to the child's existing parent; assign here
    Pose child_world_pose; // same result resolved in world space

    bool ok() const { return error == PlacementError::None; }
};

// Seats exactly one component port.  The function is pure: callers choose
// whether to commit child_pose and whether to record a Mate.
SeatResult seat_component_port(const AssemblyDocument& doc, const SeatRequest& request);

const char* to_string(PlacementError error);

} // namespace photon::rechner
