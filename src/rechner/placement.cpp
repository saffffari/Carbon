#include "placement.hpp"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace photon::rechner {
namespace {

bool finite(double value) { return std::isfinite(value); }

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

bool axial(PortKind kind) {
    return kind == PortKind::Axis || kind == PortKind::JointAxis ||
           kind == PortKind::ThreadedHole || kind == PortKind::Fastener;
}

bool coincident(PortKind kind) {
    return kind == PortKind::Generic || kind == PortKind::Plane ||
           kind == PortKind::Point;
}

bool fastener_pair(PortKind a, PortKind b) {
    const auto receiver = [](PortKind kind) {
        return kind == PortKind::ThreadedHole || kind == PortKind::Slot ||
               kind == PortKind::Fastener;
    };
    return (a == PortKind::Fastener && receiver(b)) ||
           (b == PortKind::Fastener && receiver(a));
}

bool compatible_kinds(PortKind a, PortKind b, MateKind mate) {
    switch (mate) {
        case MateKind::Coincident:
            return coincident(a) && coincident(b) &&
                   (a == b || a == PortKind::Generic || b == PortKind::Generic);
        case MateKind::Concentric:
            return axial(a) && axial(b);
        case MateKind::Insert:
        case MateKind::Fastened:
            return fastener_pair(a, b);
        case MateKind::Slot:
            return (a == PortKind::Slot && axial(b)) ||
                   (b == PortKind::Slot && axial(a));
        case MateKind::CableAnchor:
            return a == PortKind::TensionAnchor && b == PortKind::TensionAnchor;
        case MateKind::ElectricalConnection:
            return a == PortKind::Electrical && b == PortKind::Electrical;
    }
    return false;
}

bool target_depends_on_child(const AssemblyDocument& doc, Id target, Id child) {
    std::unordered_set<Id> seen;
    for (Id current = target; current != kInvalidId;) {
        if (current == child) return true;
        if (!seen.insert(current).second) return true;
        const ComponentInstance* instance = doc.instance(current);
        if (!instance) return false;
        current = instance->parent_instance;
    }
    return false;
}

SeatResult failure(PlacementError error, std::string detail) {
    SeatResult result;
    result.error = error;
    result.detail = std::move(detail);
    return result;
}

} // namespace

PortCompatibility evaluate_port_compatibility(const PortDefinition& a,
                                               const PortDefinition& b,
                                               MateKind kind) {
    PortCompatibility result;
    if (!compatible_kinds(a.kind, b.kind, kind)) {
        result.error = PlacementError::PortKindMismatch;
        result.detail = "port kinds are incompatible with the requested mate";
        return result;
    }
    if (!a.interface_key.empty() && !b.interface_key.empty() &&
        a.interface_key != b.interface_key) {
        result.error = PlacementError::InterfaceMismatch;
        result.detail = "populated interface keys do not match";
        return result;
    }
    if (a.gender != PortGender::Neutral && b.gender != PortGender::Neutral &&
        a.gender == b.gender) {
        result.error = PlacementError::GenderMismatch;
        result.detail = "two equal non-neutral port genders cannot mate";
        return result;
    }
    if (!a.thread.empty() && !b.thread.empty() && a.thread != b.thread) {
        result.error = PlacementError::ThreadMismatch;
        result.detail = "populated thread designations do not match";
        return result;
    }

    result.score = a.kind == b.kind ? 400 : 300;
    if (!a.interface_key.empty() && a.interface_key == b.interface_key)
        result.score += 300;
    else if (!a.interface_key.empty() || !b.interface_key.empty())
        result.score += 40;
    if (a.gender != PortGender::Neutral && b.gender != PortGender::Neutral)
        result.score += 160;
    else
        result.score += 20;
    if (!a.thread.empty() && a.thread == b.thread) result.score += 120;
    if (a.diameter_mm > 0.0 && b.diameter_mm > 0.0 && finite(a.diameter_mm) &&
        finite(b.diameter_mm)) {
        const int penalty = static_cast<int>(std::min(100.0,
            std::floor(std::abs(a.diameter_mm - b.diameter_mm) * 20.0 + 0.5)));
        result.score += 100 - penalty;
    }
    return result;
}

MateCandidateResult find_mate_candidates(const AssemblyDocument& doc,
                                         const PortRef& child, MateKind kind,
                                         const glm::dvec3& query_world,
                                         double maximum_distance_mm) {
    MateCandidateResult result;
    if (!finite(query_world) || std::isnan(maximum_distance_mm) ||
        maximum_distance_mm < 0.0) {
        result.error = PlacementError::InvalidRequest;
        result.detail = "query position and maximum distance must be valid";
        return result;
    }
    if (!doc.instance(child.instance)) {
        result.error = PlacementError::ChildInstanceMissing;
        result.detail = "child instance is missing";
        return result;
    }
    const PortDefinition* child_port = doc.port(child);
    if (!child_port) {
        result.error = PlacementError::ChildPortMissing;
        result.detail = "child port is missing";
        return result;
    }

    for (const ComponentInstance& instance : doc.instances) {
        if (instance.id == child.instance || target_depends_on_child(doc, instance.id, child.instance))
            continue;
        const ComponentDefinition* definition = doc.definition(instance.definition_key);
        if (!definition) continue;
        for (const PortDefinition& port : definition->ports) {
            const PortCompatibility compatibility =
                evaluate_port_compatibility(*child_port, port, kind);
            if (!compatibility.compatible()) continue;
            Pose world;
            std::string error;
            PortRef target{instance.id, port.key};
            if (!doc.port_world_pose(target, &world, &error)) continue;
            const double distance = glm::length(world.origin - query_world);
            if (!finite(distance) || distance > maximum_distance_mm) continue;
            result.candidates.push_back({std::move(target), compatibility.score, distance});
        }
    }
    std::sort(result.candidates.begin(), result.candidates.end(),
              [](const MateCandidate& a, const MateCandidate& b) {
                  if (a.compatibility_score != b.compatibility_score)
                      return a.compatibility_score > b.compatibility_score;
                  if (a.distance_mm != b.distance_mm) return a.distance_mm < b.distance_mm;
                  if (a.target.instance != b.target.instance)
                      return a.target.instance < b.target.instance;
                  return a.target.port < b.target.port;
              });
    return result;
}

SeatResult seat_component_port(const AssemblyDocument& doc, const SeatRequest& request) {
    if (!finite(request.offset_mm) || !finite(request.angle_deg))
        return failure(PlacementError::InvalidRequest,
                       "mate offset and angle must be finite");
    const ComponentInstance* child = doc.instance(request.child.instance);
    if (!child)
        return failure(PlacementError::ChildInstanceMissing, "child instance is missing");
    if (!doc.instance(request.target.instance))
        return failure(PlacementError::TargetInstanceMissing, "target instance is missing");
    if (request.child.instance == request.target.instance)
        return failure(PlacementError::SameInstance,
                       "a component cannot be seated onto its own port");
    const PortDefinition* child_port = doc.port(request.child);
    if (!child_port)
        return failure(PlacementError::ChildPortMissing, "child port is missing");
    const PortDefinition* target_port = doc.port(request.target);
    if (!target_port)
        return failure(PlacementError::TargetPortMissing, "target port is missing");
    const PortCompatibility compatibility =
        evaluate_port_compatibility(*child_port, *target_port, request.kind);
    if (!compatibility.compatible()) return failure(compatibility.error, compatibility.detail);
    if (target_depends_on_child(doc, request.target.instance, request.child.instance))
        return failure(PlacementError::TargetDependsOnChild,
                       "target pose depends on the child being moved");

    Pose target_world;
    std::string pose_error;
    if (!doc.port_world_pose(request.target, &target_world, &pose_error))
        return failure(PlacementError::PoseResolutionFailed, std::move(pose_error));

    Pose adjustment;
    adjustment.origin = {0.0, 0.0, request.offset_mm};
    const glm::dquat roll = glm::angleAxis(glm::radians(request.angle_deg),
                                           glm::dvec3(0.0, 0.0, 1.0));
    const glm::dquat flip = request.flip
        ? glm::angleAxis(glm::pi<double>(), glm::dvec3(1.0, 0.0, 0.0))
        : glm::dquat(1.0, 0.0, 0.0, 0.0);
    adjustment.orientation = glm::normalize(roll * flip);

    const Pose desired_port_world = compose(target_world, adjustment);
    const Pose child_world = compose(desired_port_world, inverse_pose(child_port->local_pose));
    if (!valid_pose(child_world))
        return failure(PlacementError::PoseResolutionFailed,
                       "seating produced an invalid child pose");

    Pose parent_world;
    if (child->parent_instance != kInvalidId) {
        if (!doc.world_pose(child->parent_instance, &parent_world, &pose_error))
            return failure(PlacementError::PoseResolutionFailed, std::move(pose_error));
    }
    SeatResult result;
    result.child_world_pose = child_world;
    result.child_pose = child->parent_instance == kInvalidId
        ? child_world
        : compose(inverse_pose(parent_world), child_world);
    if (!valid_pose(result.child_pose))
        return failure(PlacementError::PoseResolutionFailed,
                       "seating produced an invalid parent-local pose");
    return result;
}

const char* to_string(PlacementError error) {
    switch (error) {
        case PlacementError::None: return "none";
        case PlacementError::InvalidRequest: return "invalid_request";
        case PlacementError::ChildInstanceMissing: return "child_instance_missing";
        case PlacementError::TargetInstanceMissing: return "target_instance_missing";
        case PlacementError::ChildPortMissing: return "child_port_missing";
        case PlacementError::TargetPortMissing: return "target_port_missing";
        case PlacementError::SameInstance: return "same_instance";
        case PlacementError::TargetDependsOnChild: return "target_depends_on_child";
        case PlacementError::PortKindMismatch: return "port_kind_mismatch";
        case PlacementError::InterfaceMismatch: return "interface_mismatch";
        case PlacementError::GenderMismatch: return "gender_mismatch";
        case PlacementError::ThreadMismatch: return "thread_mismatch";
        case PlacementError::PoseResolutionFailed: return "pose_resolution_failed";
    }
    return "unknown";
}

} // namespace photon::rechner
