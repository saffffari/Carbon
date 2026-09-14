#pragma once

#include "document.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace photon::rechner {

enum class RouteAxis { X, Y, Z };
enum class RouteEndpointKind { WorldPoint, Port };

struct RouteEndpoint {
    RouteEndpointKind kind = RouteEndpointKind::WorldPoint;
    glm::dvec3 world_point{0.0};
    PortRef port;

    static RouteEndpoint world(const glm::dvec3& point);
    static RouteEndpoint component_port(const PortRef& ref);
};

enum class RoutePreviewError {
    None,
    InvalidRequest,
    InvalidAxisOrder,
    EndpointInstanceMissing,
    EndpointPortMissing,
    EndpointPoseInvalid,
    CoincidentEndpoints,
    SegmentTooShort,
    BendRadiusDoesNotFit,
};

struct RectilinearRouteRequest {
    RouteEndpoint start;
    RouteEndpoint finish;
    std::array<RouteAxis, 3> axis_order{RouteAxis::X, RouteAxis::Y, RouteAxis::Z};
    double minimum_segment_mm = 0.0;
    double bend_radius_mm = 0.0;
};

struct RectilinearRouteResult {
    RoutePreviewError error = RoutePreviewError::None;
    std::string detail;
    std::vector<RoutePoint> points; // sharp-corner control polyline, world space
    double length_mm = 0.0;
    std::size_t failing_segment = 0;

    bool ok() const { return error == RoutePreviewError::None; }
};

// Produces the shortest Manhattan path for the requested deterministic axis
// order.  Repeated points are removed.  Bend radii are validated as fillet
// clearance at corners but no curved/fabrication geometry is generated here.
RectilinearRouteResult preview_rectilinear_route(
    const AssemblyDocument& doc, const RectilinearRouteRequest& request);

enum class CablePreviewError {
    None,
    InvalidRequest,
    StartAnchorMissing,
    FinishAnchorMissing,
    AnchorPortKindMismatch,
    AnchorPoseInvalid,
    CoincidentAnchors,
    GravityParallelToSpan,
    GuidedCableUnsupported,
    StructuralAnalysisUnsupported,
};

enum class CableSagModel { Parabolic };

struct AestheticCablePreviewOptions {
    CableSagModel model = CableSagModel::Parabolic;
    double sag_mm = 0.0;
    glm::dvec3 gravity{0.0, 0.0, -1.0};
    std::uint32_t segment_count = 32; // polyline segments, points = count + 1
};

struct AestheticCablePreviewResult {
    CablePreviewError error = CablePreviewError::None;
    std::string detail;
    std::vector<glm::dvec3> points;
    double approximate_curve_length_mm = 0.0;
    double approximate_cut_length_mm = 0.0; // includes recorded cut allowance
    bool structural_result = false;          // always false by contract

    bool ok() const { return error == CablePreviewError::None; }
};

// A visual planning curve only.  It ignores pretension, mass, elasticity,
// hardware compliance, and load cases and therefore rejects structural cables.
AestheticCablePreviewResult preview_aesthetic_tension_cable(
    const AssemblyDocument& doc, const TensionCable& cable,
    const AestheticCablePreviewOptions& options = {});

const char* to_string(RoutePreviewError error);
const char* to_string(CablePreviewError error);

} // namespace photon::rechner
