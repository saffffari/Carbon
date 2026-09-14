#include "kinematics.hpp"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace photon::rechner {
namespace {

bool finite(double value) { return std::isfinite(value); }

bool finite(const glm::dvec2& value) { return finite(value.x) && finite(value.y); }

bool finite(const glm::dvec3& value) {
    return finite(value.x) && finite(value.y) && finite(value.z);
}

bool finite(const glm::dquat& value) {
    return finite(value.w) && finite(value.x) && finite(value.y) && finite(value.z);
}

bool valid_pose(const Pose& pose) {
    return finite(pose.origin) && finite(pose.orientation) &&
           glm::dot(pose.orientation, pose.orientation) > 1e-24;
}

Pose inverse_pose(const Pose& pose) {
    const glm::dquat orientation = glm::normalize(pose.orientation);
    const glm::dquat inverse_orientation = glm::conjugate(orientation);
    return {-(inverse_orientation * pose.origin), inverse_orientation};
}

bool parent_depends_on_child(const AssemblyDocument& doc, Id parent, Id child) {
    std::unordered_set<Id> seen;
    for (Id current = parent; current != kInvalidId;) {
        if (current == child) return true;
        if (!seen.insert(current).second) return true;
        const ComponentInstance* item = doc.instance(current);
        if (!item) return false;
        current = item->parent_instance;
    }
    return false;
}

JointPoseResult failure(JointPoseError error, std::string detail) {
    JointPoseResult result;
    result.error = error;
    result.detail = std::move(detail);
    return result;
}

bool apply_scalar_limit(const JointLimit& limit, double* value,
                        JointLimitMode mode, bool* clamped,
                        JointPoseResult* error_result) {
    if (!finite(limit.lower) || !finite(limit.upper) || limit.lower > limit.upper) {
        *error_result = failure(JointPoseError::InvalidLimit,
                                "joint limit is non-finite or reversed");
        return false;
    }
    if (!limit.enabled) return true;
    if (*value >= limit.lower && *value <= limit.upper) return true;
    if (mode == JointLimitMode::Reject) {
        *error_result = failure(JointPoseError::OutsideLimit,
                                "joint coordinate is outside its recorded limit");
        return false;
    }
    *value = std::clamp(*value, limit.lower, limit.upper);
    *clamped = true;
    return true;
}

void plane_basis(const glm::dvec3& normal, glm::dvec3* x, glm::dvec3* y) {
    const glm::dvec3 reference = std::abs(glm::dot(normal, glm::dvec3(0.0, 1.0, 0.0))) < 0.9
        ? glm::dvec3(0.0, 1.0, 0.0)
        : glm::dvec3(1.0, 0.0, 0.0);
    *x = glm::normalize(glm::cross(reference, normal));
    *y = glm::normalize(glm::cross(normal, *x));
}

} // namespace

JointCoordinates coordinates_from_joint_position(const KinematicJoint& joint) {
    JointCoordinates result;
    switch (joint.kind) {
        case JointKind::Fixed:
            break;
        case JointKind::Revolute:
            result.rotation_deg = joint.position;
            break;
        case JointKind::Prismatic:
        case JointKind::Cylindrical:
            result.translation_mm = joint.position;
            break;
        case JointKind::Ball:
            if (finite(joint.axis) && glm::dot(joint.axis, joint.axis) > 1e-24)
                result.ball_orientation = glm::angleAxis(glm::radians(joint.position),
                                                         glm::normalize(joint.axis));
            break;
        case JointKind::Planar:
            result.rotation_deg = joint.position;
            break;
    }
    return result;
}

JointPoseResult evaluate_joint_pose(const AssemblyDocument& doc,
                                    const KinematicJoint& joint,
                                    const JointCoordinates& requested,
                                    JointLimitMode limit_mode) {
    if (!joint.enabled)
        return failure(JointPoseError::JointDisabled, "joint is disabled");
    const ComponentInstance* parent = doc.instance(joint.parent_instance);
    if (!parent)
        return failure(JointPoseError::ParentInstanceMissing,
                       "joint parent instance is missing");
    const ComponentInstance* child = doc.instance(joint.child_instance);
    if (!child)
        return failure(JointPoseError::ChildInstanceMissing,
                       "joint child instance is missing");
    if (joint.parent_instance == joint.child_instance)
        return failure(JointPoseError::SameInstance,
                       "joint cannot drive an instance relative to itself");
    if (parent_depends_on_child(doc, joint.parent_instance, joint.child_instance))
        return failure(JointPoseError::ParentDependsOnChild,
                       "joint parent pose depends on the child being driven");
    if (!finite(joint.axis) || glm::dot(joint.axis, joint.axis) <= 1e-24)
        return failure(JointPoseError::InvalidAxis,
                       "joint axis must be finite and non-zero");
    if (!finite(requested.rotation_deg) || !finite(requested.translation_mm) ||
        !finite(requested.planar_translation_mm) || !finite(requested.ball_orientation) ||
        glm::dot(requested.ball_orientation, requested.ball_orientation) <= 1e-24)
        return failure(JointPoseError::InvalidCoordinates,
                       "joint coordinates must be finite and ball orientation non-degenerate");

    JointPoseResult result;
    result.coordinates = requested;
    const glm::dvec3 axis = glm::normalize(joint.axis);

    if (joint.kind == JointKind::Fixed) {
        if (!finite(joint.limit.lower) || !finite(joint.limit.upper) ||
            joint.limit.lower > joint.limit.upper)
            return failure(JointPoseError::InvalidLimit,
                           "joint limit is non-finite or reversed");
        if (joint.limit.enabled && (0.0 < joint.limit.lower || 0.0 > joint.limit.upper))
            return failure(JointPoseError::FixedLimitConflict,
                           "a fixed joint cannot satisfy a limit that excludes zero");
    } else if (joint.kind == JointKind::Revolute || joint.kind == JointKind::Planar) {
        JointPoseResult error_result;
        if (!apply_scalar_limit(joint.limit, &result.coordinates.rotation_deg,
                                limit_mode, &result.limit_clamped, &error_result))
            return error_result;
    } else if (joint.kind == JointKind::Prismatic ||
               joint.kind == JointKind::Cylindrical) {
        JointPoseResult error_result;
        if (!apply_scalar_limit(joint.limit, &result.coordinates.translation_mm,
                                limit_mode, &result.limit_clamped, &error_result))
            return error_result;
    } else if (joint.kind == JointKind::Ball) {
        if (!finite(joint.limit.lower) || !finite(joint.limit.upper) ||
            joint.limit.lower > joint.limit.upper)
            return failure(JointPoseError::InvalidLimit,
                           "joint limit is non-finite or reversed");
        glm::dquat orientation = glm::normalize(result.coordinates.ball_orientation);
        if (orientation.w < 0.0) orientation = -orientation;
        const double w = std::clamp(orientation.w, -1.0, 1.0);
        double angle_deg = glm::degrees(2.0 * std::acos(w));
        if (joint.limit.enabled &&
            (angle_deg < joint.limit.lower || angle_deg > joint.limit.upper)) {
            if (limit_mode == JointLimitMode::Reject)
                return failure(JointPoseError::OutsideLimit,
                               "ball angular displacement is outside its recorded limit");
            const double clamped_angle = std::clamp(angle_deg, joint.limit.lower,
                                                     joint.limit.upper);
            glm::dvec3 rotation_axis = axis;
            const double sin_half = std::sqrt(std::max(0.0, 1.0 - w * w));
            if (sin_half > 1e-12)
                rotation_axis = glm::normalize(glm::dvec3(orientation.x, orientation.y,
                                                          orientation.z) / sin_half);
            orientation = glm::angleAxis(glm::radians(clamped_angle), rotation_axis);
            angle_deg = clamped_angle;
            result.limit_clamped = true;
        }
        result.coordinates.ball_orientation = orientation;
    }

    switch (joint.kind) {
        case JointKind::Fixed:
            break;
        case JointKind::Revolute:
            result.motion_pose.orientation = glm::angleAxis(
                glm::radians(result.coordinates.rotation_deg), axis);
            break;
        case JointKind::Prismatic:
            result.motion_pose.origin = axis * result.coordinates.translation_mm;
            break;
        case JointKind::Cylindrical:
            result.motion_pose.origin = axis * result.coordinates.translation_mm;
            result.motion_pose.orientation = glm::angleAxis(
                glm::radians(result.coordinates.rotation_deg), axis);
            break;
        case JointKind::Ball:
            result.motion_pose.orientation = result.coordinates.ball_orientation;
            break;
        case JointKind::Planar: {
            glm::dvec3 x, y;
            plane_basis(axis, &x, &y);
            result.motion_pose.origin = x * result.coordinates.planar_translation_mm.x +
                                        y * result.coordinates.planar_translation_mm.y;
            result.motion_pose.orientation = glm::angleAxis(
                glm::radians(result.coordinates.rotation_deg), axis);
            break;
        }
    }

    Pose parent_frame;
    std::string pose_error;
    if (joint.parent_port.empty()) {
        if (!doc.world_pose(parent->id, &parent_frame, &pose_error))
            return failure(JointPoseError::PoseResolutionFailed, std::move(pose_error));
    } else {
        if (!doc.port({parent->id, joint.parent_port}))
            return failure(JointPoseError::ParentPortMissing,
                           "joint parent port is missing");
        if (!doc.port_world_pose({parent->id, joint.parent_port}, &parent_frame, &pose_error))
            return failure(JointPoseError::PoseResolutionFailed, std::move(pose_error));
    }

    Pose child_frame;
    if (!joint.child_port.empty()) {
        const PortDefinition* port = doc.port({child->id, joint.child_port});
        if (!port)
            return failure(JointPoseError::ChildPortMissing,
                           "joint child port is missing");
        child_frame = port->local_pose;
        if (!valid_pose(child_frame))
            return failure(JointPoseError::PoseResolutionFailed,
                           "joint child port pose is invalid");
    }

    result.child_world_pose = compose(compose(parent_frame, result.motion_pose),
                                      inverse_pose(child_frame));
    Pose hierarchy_parent;
    if (child->parent_instance != kInvalidId) {
        if (!doc.world_pose(child->parent_instance, &hierarchy_parent, &pose_error))
            return failure(JointPoseError::PoseResolutionFailed, std::move(pose_error));
        result.child_pose = compose(inverse_pose(hierarchy_parent), result.child_world_pose);
    } else {
        result.child_pose = result.child_world_pose;
    }
    if (!valid_pose(result.motion_pose) || !valid_pose(result.child_world_pose) ||
        !valid_pose(result.child_pose))
        return failure(JointPoseError::PoseResolutionFailed,
                       "joint evaluation produced an invalid pose");
    return result;
}

JointPoseResult evaluate_joint_pose(const AssemblyDocument& doc,
                                    const KinematicJoint& joint,
                                    JointLimitMode limit_mode) {
    return evaluate_joint_pose(doc, joint, coordinates_from_joint_position(joint),
                               limit_mode);
}

const char* to_string(JointPoseError error) {
    switch (error) {
        case JointPoseError::None: return "none";
        case JointPoseError::JointDisabled: return "joint_disabled";
        case JointPoseError::ParentInstanceMissing: return "parent_instance_missing";
        case JointPoseError::ChildInstanceMissing: return "child_instance_missing";
        case JointPoseError::SameInstance: return "same_instance";
        case JointPoseError::ParentPortMissing: return "parent_port_missing";
        case JointPoseError::ChildPortMissing: return "child_port_missing";
        case JointPoseError::ParentDependsOnChild: return "parent_depends_on_child";
        case JointPoseError::InvalidAxis: return "invalid_axis";
        case JointPoseError::InvalidCoordinates: return "invalid_coordinates";
        case JointPoseError::InvalidLimit: return "invalid_limit";
        case JointPoseError::OutsideLimit: return "outside_limit";
        case JointPoseError::FixedLimitConflict: return "fixed_limit_conflict";
        case JointPoseError::PoseResolutionFailed: return "pose_resolution_failed";
    }
    return "unknown";
}

} // namespace photon::rechner
