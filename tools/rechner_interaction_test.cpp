// Headless contract tests for Rechner interaction geometry: deterministic
// one-port seating, rectilinear route control paths, non-structural cable sag,
// and kinematic pose evaluation without a constraint solver or physics.
#include "rechner/kinematics.hpp"
#include "rechner/placement.hpp"
#include "rechner/routing.hpp"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace photon::rechner;

static int checks = 0, failures = 0;
#define CHECK(condition, message)                                                \
    do {                                                                         \
        ++checks;                                                                \
        if (!(condition)) {                                                      \
            ++failures;                                                          \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", message, __FILE__,       \
                         __LINE__);                                               \
        }                                                                        \
    } while (0)

static bool near(double a, double b, double tolerance = 1e-8) {
    return std::abs(a - b) <= tolerance;
}

static bool near(const glm::dvec3& a, const glm::dvec3& b,
                 double tolerance = 1e-8) {
    return glm::length(a - b) <= tolerance;
}

static bool same_rotation(const glm::dquat& a, const glm::dquat& b,
                          double tolerance = 1e-8) {
    return std::abs(glm::dot(glm::normalize(a), glm::normalize(b))) >= 1.0 - tolerance;
}

static double rotation_angle_deg(glm::dquat orientation) {
    orientation = glm::normalize(orientation);
    return glm::degrees(2.0 * std::acos(std::clamp(std::abs(orientation.w), 0.0, 1.0)));
}

static PortDefinition port(const char* key, PortKind kind,
                           const glm::dvec3& origin = glm::dvec3(0.0),
                           const char* interface_key = "",
                           PortGender gender = PortGender::Neutral) {
    PortDefinition result;
    result.key = key;
    result.label = key;
    result.kind = kind;
    result.local_pose.origin = origin;
    result.interface_key = interface_key;
    result.gender = gender;
    return result;
}

struct Fixture {
    AssemblyDocument doc;
    Id frame = 0;
    Id frame_peer = 0;
    Id hierarchy_parent = 0;
    Id child = 0;
    Id child_descendant = 0;
    Id anchor_start = 0;
    Id anchor_finish = 0;
    Id anchor_coincident = 0;
};

static Fixture fixture() {
    Fixture f;
    ComponentDefinition frame;
    frame.key = "fixture:frame";
    frame.name = "FRAME";
    frame.purchasable = false;
    frame.ports = {
        port("mount_a", PortKind::Plane, {0, 0, 0}, "line8", PortGender::Female),
        port("mount_b", PortKind::Plane, {0, 0, 0}, "line8", PortGender::Female),
        port("weak_mount", PortKind::Plane, {0, 0, 0}),
        port("joint", PortKind::JointAxis),
        port("anchor", PortKind::TensionAnchor),
        port("power", PortKind::Electrical),
    };
    f.doc.definitions.push_back(frame);

    ComponentDefinition child;
    child.key = "fixture:child";
    child.name = "CHILD";
    child.purchasable = false;
    child.ports = {
        port("mount", PortKind::Plane, {0, 0, 5}, "line8", PortGender::Male),
        port("joint", PortKind::JointAxis, {2, 0, 0}),
        port("anchor", PortKind::TensionAnchor),
        port("power", PortKind::Electrical),
    };
    f.doc.definitions.push_back(child);

    ComponentDefinition anchor;
    anchor.key = "fixture:anchor";
    anchor.name = "ANCHOR";
    anchor.purchasable = false;
    anchor.ports = {port("eye", PortKind::TensionAnchor)};
    f.doc.definitions.push_back(anchor);

    ComponentInstance frame_instance;
    frame_instance.id = f.doc.take_id();
    f.frame = frame_instance.id;
    frame_instance.definition_key = frame.key;
    frame_instance.pose.origin = {100, 0, 0};
    frame_instance.pose.orientation = glm::angleAxis(glm::half_pi<double>(),
                                                     glm::dvec3(0, 0, 1));
    f.doc.instances.push_back(frame_instance);
    frame_instance.id = f.doc.take_id();
    f.frame_peer = frame_instance.id;
    f.doc.instances.push_back(frame_instance); // same pose: deterministic ID tie break

    ComponentInstance hierarchy;
    hierarchy.id = f.doc.take_id();
    f.hierarchy_parent = hierarchy.id;
    hierarchy.definition_key = frame.key;
    hierarchy.pose.origin = {10, 0, 0};
    f.doc.instances.push_back(hierarchy);

    ComponentInstance child_instance;
    child_instance.id = f.doc.take_id();
    f.child = child_instance.id;
    child_instance.definition_key = child.key;
    child_instance.parent_instance = f.hierarchy_parent;
    child_instance.pose.origin = {3, 0, 0};
    f.doc.instances.push_back(child_instance);

    ComponentInstance descendant;
    descendant.id = f.doc.take_id();
    f.child_descendant = descendant.id;
    descendant.definition_key = frame.key;
    descendant.parent_instance = f.child;
    f.doc.instances.push_back(descendant);

    ComponentInstance anchor_instance;
    anchor_instance.id = f.doc.take_id();
    f.anchor_start = anchor_instance.id;
    anchor_instance.definition_key = anchor.key;
    f.doc.instances.push_back(anchor_instance);
    anchor_instance.id = f.doc.take_id();
    f.anchor_finish = anchor_instance.id;
    anchor_instance.pose.origin = {100, 0, 0};
    f.doc.instances.push_back(anchor_instance);
    anchor_instance.id = f.doc.take_id();
    f.anchor_coincident = anchor_instance.id;
    anchor_instance.pose.origin = {0, 0, 0};
    f.doc.instances.push_back(anchor_instance);
    return f;
}

static void test_port_compatibility_and_seating() {
    Fixture f = fixture();
    const PortDefinition* child_port = f.doc.port({f.child, "mount"});
    const PortDefinition* target_port = f.doc.port({f.frame, "mount_a"});
    CHECK(child_port && target_port, "fixture ports resolve");
    PortCompatibility compatibility =
        evaluate_port_compatibility(*child_port, *target_port, MateKind::Coincident);
    CHECK(compatibility.compatible() && compatibility.score > 800,
          "matching interface and complementary gender score highly");
    PortDefinition mismatch = *target_port;
    mismatch.interface_key = "line6";
    compatibility = evaluate_port_compatibility(*child_port, mismatch,
                                                MateKind::Coincident);
    CHECK(compatibility.error == PlacementError::InterfaceMismatch,
          "different populated interfaces fail explicitly");
    mismatch = *target_port;
    mismatch.gender = PortGender::Male;
    compatibility = evaluate_port_compatibility(*child_port, mismatch,
                                                MateKind::Coincident);
    CHECK(compatibility.error == PlacementError::GenderMismatch,
          "equal non-neutral genders fail explicitly");
    compatibility = evaluate_port_compatibility(*child_port, *target_port,
                                                MateKind::ElectricalConnection);
    CHECK(compatibility.error == PlacementError::PortKindMismatch,
          "mate kind participates in compatibility");

    MateCandidateResult candidates = find_mate_candidates(
        f.doc, {f.child, "mount"}, MateKind::Coincident, {100, 0, 0}, 1.0);
    CHECK(candidates.ok() && candidates.candidates.size() == 6,
          "candidate search filters by compatibility and distance");
    CHECK(candidates.candidates[0].target == (PortRef{f.frame, "mount_a"}) &&
              candidates.candidates[1].target == (PortRef{f.frame, "mount_b"}) &&
              candidates.candidates[2].target == (PortRef{f.frame_peer, "mount_a"}),
          "candidate ties sort by instance ID then port key");
    CHECK(candidates.candidates[0].compatibility_score >
              candidates.candidates.back().compatibility_score,
          "specific interfaces rank above wildcard ports");

    SeatRequest request;
    request.child = {f.child, "mount"};
    request.target = {f.frame, "mount_a"};
    request.kind = MateKind::Coincident;
    request.offset_mm = 2.0;
    request.angle_deg = 90.0;
    request.flip = true;
    SeatResult seated = seat_component_port(f.doc, request);
    CHECK(seated.ok(), seated.detail.c_str());
    CHECK(near(seated.child_pose.origin, glm::dvec3(90, 0, 7)),
          "seat result is local to child's existing hierarchy parent");

    AssemblyDocument applied = f.doc;
    applied.instance(f.child)->pose = seated.child_pose;
    Pose actual_port, target_world;
    std::string error;
    CHECK(applied.port_world_pose(request.child, &actual_port, &error), error.c_str());
    CHECK(applied.port_world_pose(request.target, &target_world, &error), error.c_str());
    Pose adjustment;
    adjustment.origin = {0, 0, 2};
    adjustment.orientation = glm::angleAxis(glm::half_pi<double>(), glm::dvec3(0, 0, 1)) *
                             glm::angleAxis(glm::pi<double>(), glm::dvec3(1, 0, 0));
    const Pose expected_port = compose(target_world, adjustment);
    CHECK(near(actual_port.origin, expected_port.origin) &&
              same_rotation(actual_port.orientation, expected_port.orientation),
          "committing returned pose seats the requested child port exactly");

    request.target = {f.child_descendant, "mount_a"};
    seated = seat_component_port(f.doc, request);
    CHECK(seated.error == PlacementError::TargetDependsOnChild,
          "implicit descendant target dependency is rejected instead of solved");
    request.target = {f.frame, "missing"};
    seated = seat_component_port(f.doc, request);
    CHECK(seated.error == PlacementError::TargetPortMissing,
          "missing seat target port has a stable error");
    candidates = find_mate_candidates(f.doc, {999999, "mount"},
                                      MateKind::Coincident, {0, 0, 0});
    CHECK(candidates.error == PlacementError::ChildInstanceMissing,
          "candidate search reports a missing child instance");
}

static void test_rectilinear_routes() {
    Fixture f = fixture();
    RectilinearRouteRequest request;
    request.start = RouteEndpoint::component_port({f.anchor_start, "eye"});
    request.finish = RouteEndpoint::world({10, 5, 6});
    request.axis_order = {RouteAxis::Z, RouteAxis::X, RouteAxis::Y};
    request.minimum_segment_mm = 4.0;
    request.bend_radius_mm = 2.0;
    RectilinearRouteResult route = preview_rectilinear_route(f.doc, request);
    CHECK(route.ok(), route.detail.c_str());
    CHECK(route.points.size() == 4 && near(route.points[0].position, {0, 0, 0}) &&
              near(route.points[1].position, {0, 0, 6}) &&
              near(route.points[2].position, {10, 0, 6}) &&
              near(route.points[3].position, {10, 5, 6}),
          "axis order deterministically constructs a Manhattan path");
    CHECK(near(route.length_mm, 21.0), "rectilinear route length is exact");
    CHECK(route.points.front().locked && route.points.back().locked &&
              near(route.points[1].bend_radius_mm, 2.0),
          "route endpoints lock and internal corners carry requested radius");

    request.finish = RouteEndpoint::world({10, 0, 0});
    request.axis_order = {RouteAxis::Z, RouteAxis::Y, RouteAxis::X};
    request.minimum_segment_mm = 0.0;
    route = preview_rectilinear_route(f.doc, request);
    CHECK(route.ok() && route.points.size() == 2,
          "unchanged axes do not create duplicate route points");

    request.finish = RouteEndpoint::world({10, 5, 10});
    request.axis_order = {RouteAxis::X, RouteAxis::Y, RouteAxis::Z};
    request.bend_radius_mm = 3.0;
    route = preview_rectilinear_route(f.doc, request);
    CHECK(route.error == RoutePreviewError::BendRadiusDoesNotFit &&
              route.failing_segment == 1,
          "two corner radii must fit on their shared segment");
    request.finish = RouteEndpoint::world({1, 0, 0});
    request.bend_radius_mm = 0.0;
    request.minimum_segment_mm = 2.0;
    route = preview_rectilinear_route(f.doc, request);
    CHECK(route.error == RoutePreviewError::SegmentTooShort,
          "minimum route segment is validated");
    request.minimum_segment_mm = 0.0;
    request.axis_order = {RouteAxis::X, RouteAxis::X, RouteAxis::Z};
    route = preview_rectilinear_route(f.doc, request);
    CHECK(route.error == RoutePreviewError::InvalidAxisOrder,
          "axis order must be a full permutation");
    request.axis_order = {RouteAxis::X, RouteAxis::Y, RouteAxis::Z};
    request.start = RouteEndpoint::component_port({f.anchor_start, "missing"});
    route = preview_rectilinear_route(f.doc, request);
    CHECK(route.error == RoutePreviewError::EndpointPortMissing,
          "missing route endpoint port is explicit");
    request.start = RouteEndpoint::world({1, 0, 0});
    request.finish = RouteEndpoint::world({1, 0, 0});
    route = preview_rectilinear_route(f.doc, request);
    CHECK(route.error == RoutePreviewError::CoincidentEndpoints,
          "coincident route endpoints are rejected");
}

static void test_aesthetic_cables() {
    Fixture f = fixture();
    TensionCable cable;
    cable.start = {f.anchor_start, "eye"};
    cable.finish = {f.anchor_finish, "eye"};
    cable.cut_allowance_mm = 7.0;
    AestheticCablePreviewOptions options;
    options.sag_mm = 10.0;
    options.segment_count = 4;
    AestheticCablePreviewResult preview =
        preview_aesthetic_tension_cable(f.doc, cable, options);
    CHECK(preview.ok(), preview.detail.c_str());
    CHECK(!preview.structural_result && preview.points.size() == 5,
          "cable result is labeled non-structural with stable sampling");
    CHECK(near(preview.points.front(), {0, 0, 0}) &&
              near(preview.points[2], {50, 0, -10}) &&
              near(preview.points.back(), {100, 0, 0}),
          "parabolic aesthetic sag preserves anchors and midpoint sag");
    CHECK(preview.approximate_curve_length_mm > 100.0 &&
              near(preview.approximate_cut_length_mm,
                   preview.approximate_curve_length_mm + 7.0),
          "polyline curve and cut-allowance lengths remain distinct");

    cable.structural = true;
    preview = preview_aesthetic_tension_cable(f.doc, cable, options);
    CHECK(preview.error == CablePreviewError::StructuralAnalysisUnsupported,
          "structural cable cannot use aesthetic sag as analysis");
    cable.structural = false;
    cable.route = 99;
    preview = preview_aesthetic_tension_cable(f.doc, cable, options);
    CHECK(preview.error == CablePreviewError::GuidedCableUnsupported,
          "guided cable is not silently reduced to a direct curve");
    cable.route = 0;
    options.gravity = {1, 0, 0};
    preview = preview_aesthetic_tension_cable(f.doc, cable, options);
    CHECK(preview.error == CablePreviewError::GravityParallelToSpan,
          "parallel gravity/span degeneracy is explicit");
    options.gravity = {0, 0, -1};
    cable.finish = {f.anchor_coincident, "eye"};
    preview = preview_aesthetic_tension_cable(f.doc, cable, options);
    CHECK(preview.error == CablePreviewError::CoincidentAnchors,
          "coincident tension anchors are rejected");
    cable.finish = {f.frame, "mount_a"};
    preview = preview_aesthetic_tension_cable(f.doc, cable, options);
    CHECK(preview.error == CablePreviewError::AnchorPortKindMismatch,
          "non-anchor port cannot masquerade as cable hardware");
}

static KinematicJoint joint_fixture(const Fixture& f, JointKind kind) {
    KinematicJoint joint;
    joint.kind = kind;
    joint.parent_instance = f.frame;
    joint.child_instance = f.child;
    joint.parent_port = "joint";
    joint.child_port = "joint";
    joint.axis = {0, 0, 1};
    return joint;
}

static void test_kinematic_poses() {
    Fixture f = fixture();
    KinematicJoint joint = joint_fixture(f, JointKind::Fixed);
    JointPoseResult pose = evaluate_joint_pose(f.doc, joint);
    CHECK(pose.ok(), pose.detail.c_str());
    AssemblyDocument applied = f.doc;
    applied.instance(f.child)->pose = pose.child_pose;
    Pose parent_port, child_port;
    std::string error;
    CHECK(applied.port_world_pose({f.frame, "joint"}, &parent_port, &error), error.c_str());
    CHECK(applied.port_world_pose({f.child, "joint"}, &child_port, &error), error.c_str());
    CHECK(near(parent_port.origin, child_port.origin) &&
              same_rotation(parent_port.orientation, child_port.orientation),
          "fixed joint seats child frame onto parent frame");

    joint.kind = JointKind::Revolute;
    joint.limit = {true, -45.0, 45.0};
    JointCoordinates coordinates;
    coordinates.rotation_deg = 90.0;
    pose = evaluate_joint_pose(f.doc, joint, coordinates, JointLimitMode::Clamp);
    CHECK(pose.ok() && pose.limit_clamped && near(pose.coordinates.rotation_deg, 45.0),
          "revolute angle clamps to scalar limit");
    CHECK(near(pose.motion_pose.orientation * glm::dvec3(1, 0, 0),
               glm::dvec3(std::sqrt(0.5), std::sqrt(0.5), 0)),
          "revolute motion rotates about parent-frame axis");
    pose = evaluate_joint_pose(f.doc, joint, coordinates, JointLimitMode::Reject);
    CHECK(pose.error == JointPoseError::OutsideLimit,
          "revolute reject policy reports outside-limit input");

    joint.kind = JointKind::Prismatic;
    joint.axis = {1, 0, 0};
    joint.limit = {true, 0.0, 20.0};
    coordinates = {};
    coordinates.translation_mm = 8.0;
    pose = evaluate_joint_pose(f.doc, joint, coordinates);
    CHECK(pose.ok() && near(pose.motion_pose.origin, {8, 0, 0}),
          "prismatic motion translates on normalized axis");
    joint.kind = JointKind::Cylindrical;
    joint.axis = {0, 0, 1};
    coordinates.translation_mm = 8.0;
    coordinates.rotation_deg = 90.0;
    pose = evaluate_joint_pose(f.doc, joint, coordinates);
    CHECK(pose.ok() && near(pose.motion_pose.origin, {0, 0, 8}) &&
              near(pose.motion_pose.orientation * glm::dvec3(1, 0, 0), {0, 1, 0}),
          "cylindrical preview combines axial translation and rotation");

    joint.kind = JointKind::Ball;
    joint.limit = {true, 0.0, 30.0};
    coordinates = {};
    coordinates.ball_orientation = glm::angleAxis(glm::half_pi<double>(),
                                                   glm::dvec3(0, 1, 0));
    pose = evaluate_joint_pose(f.doc, joint, coordinates, JointLimitMode::Clamp);
    CHECK(pose.ok() && pose.limit_clamped &&
              near(rotation_angle_deg(pose.motion_pose.orientation), 30.0),
          "ball preview clamps shortest angular displacement without physics");

    joint.kind = JointKind::Planar;
    joint.limit = {true, -10.0, 10.0};
    coordinates = {};
    coordinates.planar_translation_mm = {3, 4};
    coordinates.rotation_deg = 20.0;
    pose = evaluate_joint_pose(f.doc, joint, coordinates, JointLimitMode::Clamp);
    CHECK(pose.ok() && pose.limit_clamped && near(pose.motion_pose.origin, {3, 4, 0}) &&
              near(pose.coordinates.rotation_deg, 10.0),
          "planar preview uses deterministic plane basis and scalar rotation limit");

    joint.kind = JointKind::Cylindrical;
    joint.position = 12.0;
    joint.limit = {true, 0.0, 20.0};
    pose = evaluate_joint_pose(f.doc, joint);
    CHECK(pose.ok() && near(pose.coordinates.translation_mm, 12.0) &&
              near(pose.coordinates.rotation_deg, 0.0),
          "persisted cylindrical scalar maps honestly to translation only");
    joint.enabled = false;
    pose = evaluate_joint_pose(f.doc, joint);
    CHECK(pose.error == JointPoseError::JointDisabled,
          "disabled joint has explicit pose-evaluation result");
    joint.enabled = true;
    joint.child_port = "missing";
    pose = evaluate_joint_pose(f.doc, joint);
    CHECK(pose.error == JointPoseError::ChildPortMissing,
          "missing joint child frame is explicit");
    joint.child_port = "joint";
    joint.axis = {0, 0, 0};
    pose = evaluate_joint_pose(f.doc, joint);
    CHECK(pose.error == JointPoseError::InvalidAxis,
          "zero joint axis is rejected");

    joint = joint_fixture(f, JointKind::Fixed);
    joint.parent_instance = f.child_descendant;
    pose = evaluate_joint_pose(f.doc, joint);
    CHECK(pose.error == JointPoseError::ParentDependsOnChild,
          "implicit child-to-descendant joint dependency is not solved");
    joint = joint_fixture(f, JointKind::Fixed);
    joint.limit = {true, 1.0, 2.0};
    pose = evaluate_joint_pose(f.doc, joint);
    CHECK(pose.error == JointPoseError::FixedLimitConflict,
          "fixed joint reports a limit that excludes its only pose");
}

int main() {
    test_port_compatibility_and_seating();
    test_rectilinear_routes();
    test_aesthetic_cables();
    test_kinematic_poses();
    std::printf("rechner_interaction_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
