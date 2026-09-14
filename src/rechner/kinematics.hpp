#pragma once

#include "document.hpp"

#include <string>

namespace photon::rechner {

enum class JointLimitMode { Reject, Clamp };

// Transient preview coordinates.  The persisted KinematicJoint::position is
// intentionally one scalar; coordinates_from_joint_position maps that scalar
// to the primary degree of freedom for simple animation.
struct JointCoordinates {
    double rotation_deg = 0.0;             // revolute/cylindrical/planar
    double translation_mm = 0.0;           // prismatic/cylindrical
    glm::dquat ball_orientation{1.0, 0.0, 0.0, 0.0};
    glm::dvec2 planar_translation_mm{0.0};  // deterministic plane basis
};

// Scalar JointLimit semantics by joint kind:
//   revolute -> rotation_deg; prismatic/cylindrical -> translation_mm;
//   ball -> shortest angular displacement from identity in degrees;
//   planar -> rotation_deg.  Cylindrical rotation and planar translation are
// currently unbounded because the persisted record owns only one limit pair.
JointCoordinates coordinates_from_joint_position(const KinematicJoint& joint);

enum class JointPoseError {
    None,
    JointDisabled,
    ParentInstanceMissing,
    ChildInstanceMissing,
    SameInstance,
    ParentPortMissing,
    ChildPortMissing,
    ParentDependsOnChild,
    InvalidAxis,
    InvalidCoordinates,
    InvalidLimit,
    OutsideLimit,
    FixedLimitConflict,
    PoseResolutionFailed,
};

struct JointPoseResult {
    JointPoseError error = JointPoseError::None;
    std::string detail;
    JointCoordinates coordinates;
    Pose motion_pose;      // relative to the parent joint frame
    Pose child_pose;       // local to child's existing hierarchy parent
    Pose child_world_pose;
    bool limit_clamped = false;

    bool ok() const { return error == JointPoseError::None; }
};

// Pure pose evaluation only: no collision detection, dynamics, forces,
// constraint propagation, or physics claims.
JointPoseResult evaluate_joint_pose(const AssemblyDocument& doc,
                                    const KinematicJoint& joint,
                                    const JointCoordinates& coordinates,
                                    JointLimitMode limit_mode = JointLimitMode::Clamp);

// Convenience overload for persisted one-scalar joint previews.
JointPoseResult evaluate_joint_pose(const AssemblyDocument& doc,
                                    const KinematicJoint& joint,
                                    JointLimitMode limit_mode = JointLimitMode::Clamp);

const char* to_string(JointPoseError error);

} // namespace photon::rechner
