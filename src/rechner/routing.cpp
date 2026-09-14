#include "routing.hpp"

#include <algorithm>
#include <cmath>

namespace photon::rechner {
namespace {

constexpr double kPositionToleranceMm = 1e-9;

bool finite(double value) { return std::isfinite(value); }

bool finite(const glm::dvec3& value) {
    return finite(value.x) && finite(value.y) && finite(value.z);
}

double coordinate(const glm::dvec3& value, RouteAxis axis) {
    switch (axis) {
        case RouteAxis::X: return value.x;
        case RouteAxis::Y: return value.y;
        case RouteAxis::Z: return value.z;
    }
    return 0.0;
}

void set_coordinate(glm::dvec3* value, RouteAxis axis, double coordinate_value) {
    switch (axis) {
        case RouteAxis::X: value->x = coordinate_value; break;
        case RouteAxis::Y: value->y = coordinate_value; break;
        case RouteAxis::Z: value->z = coordinate_value; break;
    }
}

bool same_point(const glm::dvec3& a, const glm::dvec3& b) {
    return glm::length(a - b) <= kPositionToleranceMm;
}

RoutePreviewError resolve_endpoint(const AssemblyDocument& doc,
                                   const RouteEndpoint& endpoint,
                                   glm::dvec3* out, std::string* detail) {
    if (endpoint.kind == RouteEndpointKind::WorldPoint) {
        if (!finite(endpoint.world_point)) {
            *detail = "world-space route endpoint is non-finite";
            return RoutePreviewError::InvalidRequest;
        }
        *out = endpoint.world_point;
        return RoutePreviewError::None;
    }
    if (!doc.instance(endpoint.port.instance)) {
        *detail = "route endpoint instance is missing";
        return RoutePreviewError::EndpointInstanceMissing;
    }
    if (!doc.port(endpoint.port)) {
        *detail = "route endpoint port is missing";
        return RoutePreviewError::EndpointPortMissing;
    }
    Pose pose;
    if (!doc.port_world_pose(endpoint.port, &pose, detail))
        return RoutePreviewError::EndpointPoseInvalid;
    *out = pose.origin;
    return RoutePreviewError::None;
}

RectilinearRouteResult route_failure(RoutePreviewError error, std::string detail,
                                     std::size_t segment = 0) {
    RectilinearRouteResult result;
    result.error = error;
    result.detail = std::move(detail);
    result.failing_segment = segment;
    return result;
}

AestheticCablePreviewResult cable_failure(CablePreviewError error,
                                           std::string detail) {
    AestheticCablePreviewResult result;
    result.error = error;
    result.detail = std::move(detail);
    return result;
}

} // namespace

RouteEndpoint RouteEndpoint::world(const glm::dvec3& point) {
    RouteEndpoint result;
    result.kind = RouteEndpointKind::WorldPoint;
    result.world_point = point;
    return result;
}

RouteEndpoint RouteEndpoint::component_port(const PortRef& ref) {
    RouteEndpoint result;
    result.kind = RouteEndpointKind::Port;
    result.port = ref;
    return result;
}

RectilinearRouteResult preview_rectilinear_route(
    const AssemblyDocument& doc, const RectilinearRouteRequest& request) {
    if (!finite(request.minimum_segment_mm) || request.minimum_segment_mm < 0.0 ||
        !finite(request.bend_radius_mm) || request.bend_radius_mm < 0.0)
        return route_failure(RoutePreviewError::InvalidRequest,
                             "minimum segment and bend radius must be finite and non-negative");

    bool seen[3] = {false, false, false};
    for (RouteAxis axis : request.axis_order) {
        const int index = static_cast<int>(axis);
        if (index < 0 || index > 2 || seen[index])
            return route_failure(RoutePreviewError::InvalidAxisOrder,
                                 "axis order must contain X, Y, and Z exactly once");
        seen[index] = true;
    }

    glm::dvec3 start, finish;
    std::string detail;
    RoutePreviewError error = resolve_endpoint(doc, request.start, &start, &detail);
    if (error != RoutePreviewError::None) return route_failure(error, std::move(detail));
    error = resolve_endpoint(doc, request.finish, &finish, &detail);
    if (error != RoutePreviewError::None) return route_failure(error, std::move(detail));
    if (same_point(start, finish))
        return route_failure(RoutePreviewError::CoincidentEndpoints,
                             "route endpoints are coincident");

    RectilinearRouteResult result;
    result.points.push_back({start, 0.0, true});
    glm::dvec3 cursor = start;
    for (RouteAxis axis : request.axis_order) {
        const double value = coordinate(finish, axis);
        if (std::abs(coordinate(cursor, axis) - value) <= kPositionToleranceMm) continue;
        set_coordinate(&cursor, axis, value);
        if (!same_point(result.points.back().position, cursor))
            result.points.push_back({cursor, request.bend_radius_mm, false});
    }
    if (!same_point(result.points.back().position, finish))
        result.points.push_back({finish, 0.0, true});
    result.points.front().bend_radius_mm = 0.0;
    result.points.front().locked = true;
    result.points.back().bend_radius_mm = 0.0;
    result.points.back().locked = true;

    for (std::size_t i = 0; i + 1 < result.points.size(); ++i) {
        const double length = glm::length(result.points[i + 1].position -
                                          result.points[i].position);
        if (length + kPositionToleranceMm < request.minimum_segment_mm)
            return route_failure(RoutePreviewError::SegmentTooShort,
                                 "a rectilinear segment is shorter than the requested minimum", i);
        const double start_radius = i == 0 ? 0.0 : request.bend_radius_mm;
        const double finish_radius = i + 1 == result.points.size() - 1
            ? 0.0 : request.bend_radius_mm;
        if (length + kPositionToleranceMm < start_radius + finish_radius)
            return route_failure(RoutePreviewError::BendRadiusDoesNotFit,
                                 "adjacent bend radii do not fit on a route segment", i);
        result.length_mm += length;
    }
    return result;
}

AestheticCablePreviewResult preview_aesthetic_tension_cable(
    const AssemblyDocument& doc, const TensionCable& cable,
    const AestheticCablePreviewOptions& options) {
    if (cable.structural)
        return cable_failure(CablePreviewError::StructuralAnalysisUnsupported,
                             "aesthetic sag preview is not structural analysis");
    if (cable.route != kInvalidId)
        return cable_failure(CablePreviewError::GuidedCableUnsupported,
                             "direct parabolic preview does not evaluate routed cable guides");
    if (!finite(options.sag_mm) || options.sag_mm < 0.0 || !finite(options.gravity) ||
        glm::dot(options.gravity, options.gravity) <= 1e-24 ||
        options.segment_count < 2 || options.segment_count > 4096)
        return cable_failure(CablePreviewError::InvalidRequest,
                             "sag, gravity, and segment count are invalid");

    const PortDefinition* start_port = doc.port(cable.start);
    if (!start_port)
        return cable_failure(CablePreviewError::StartAnchorMissing,
                             "start tension anchor is missing");
    const PortDefinition* finish_port = doc.port(cable.finish);
    if (!finish_port)
        return cable_failure(CablePreviewError::FinishAnchorMissing,
                             "finish tension anchor is missing");
    if (start_port->kind != PortKind::TensionAnchor ||
        finish_port->kind != PortKind::TensionAnchor)
        return cable_failure(CablePreviewError::AnchorPortKindMismatch,
                             "cable endpoints must be tension-anchor ports");

    Pose start_pose, finish_pose;
    std::string detail;
    if (!doc.port_world_pose(cable.start, &start_pose, &detail) ||
        !doc.port_world_pose(cable.finish, &finish_pose, &detail))
        return cable_failure(CablePreviewError::AnchorPoseInvalid, std::move(detail));
    const glm::dvec3 chord = finish_pose.origin - start_pose.origin;
    const double span = glm::length(chord);
    if (!finite(span) || span <= kPositionToleranceMm)
        return cable_failure(CablePreviewError::CoincidentAnchors,
                             "tension cable anchors are coincident");

    glm::dvec3 sag_direction(0.0);
    if (options.sag_mm > kPositionToleranceMm) {
        const glm::dvec3 chord_direction = chord / span;
        const glm::dvec3 gravity_direction = glm::normalize(options.gravity);
        const glm::dvec3 transverse = gravity_direction -
            glm::dot(gravity_direction, chord_direction) * chord_direction;
        const double transverse_length = glm::length(transverse);
        if (!finite(transverse_length) || transverse_length <= 1e-12)
            return cable_failure(CablePreviewError::GravityParallelToSpan,
                                 "gravity is parallel to the anchor span; sag direction is undefined");
        sag_direction = transverse / transverse_length;
    }

    AestheticCablePreviewResult result;
    result.points.reserve(static_cast<std::size_t>(options.segment_count) + 1);
    for (std::uint32_t i = 0; i <= options.segment_count; ++i) {
        const double t = static_cast<double>(i) / options.segment_count;
        const double parabolic_weight = 4.0 * t * (1.0 - t);
        result.points.push_back(start_pose.origin + chord * t +
                                sag_direction * (options.sag_mm * parabolic_weight));
        if (i)
            result.approximate_curve_length_mm +=
                glm::length(result.points[i] - result.points[i - 1]);
    }
    result.approximate_cut_length_mm = result.approximate_curve_length_mm +
                                       cable.cut_allowance_mm;
    result.detail = "non-structural parabolic visual preview";
    return result;
}

const char* to_string(RoutePreviewError error) {
    switch (error) {
        case RoutePreviewError::None: return "none";
        case RoutePreviewError::InvalidRequest: return "invalid_request";
        case RoutePreviewError::InvalidAxisOrder: return "invalid_axis_order";
        case RoutePreviewError::EndpointInstanceMissing: return "endpoint_instance_missing";
        case RoutePreviewError::EndpointPortMissing: return "endpoint_port_missing";
        case RoutePreviewError::EndpointPoseInvalid: return "endpoint_pose_invalid";
        case RoutePreviewError::CoincidentEndpoints: return "coincident_endpoints";
        case RoutePreviewError::SegmentTooShort: return "segment_too_short";
        case RoutePreviewError::BendRadiusDoesNotFit: return "bend_radius_does_not_fit";
    }
    return "unknown";
}

const char* to_string(CablePreviewError error) {
    switch (error) {
        case CablePreviewError::None: return "none";
        case CablePreviewError::InvalidRequest: return "invalid_request";
        case CablePreviewError::StartAnchorMissing: return "start_anchor_missing";
        case CablePreviewError::FinishAnchorMissing: return "finish_anchor_missing";
        case CablePreviewError::AnchorPortKindMismatch: return "anchor_port_kind_mismatch";
        case CablePreviewError::AnchorPoseInvalid: return "anchor_pose_invalid";
        case CablePreviewError::CoincidentAnchors: return "coincident_anchors";
        case CablePreviewError::GravityParallelToSpan: return "gravity_parallel_to_span";
        case CablePreviewError::GuidedCableUnsupported: return "guided_cable_unsupported";
        case CablePreviewError::StructuralAnalysisUnsupported: return "structural_analysis_unsupported";
    }
    return "unknown";
}

} // namespace photon::rechner
