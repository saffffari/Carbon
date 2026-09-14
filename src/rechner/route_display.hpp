#pragma once

#include "document.hpp"
#include "edit_mesh.hpp"

namespace photon::rechner {

struct FlattenedAssembly;

struct RouteDisplayRecord {
    Id route_id = kInvalidId;
    std::uint32_t solid = EditMesh::kNone;
    std::vector<Id> wires;
    std::vector<Id> nets;
    std::string color;
    double diameter_mm = 0.0;
    double centerline_length_mm = 0.0;
    bool bundle_envelope = false;
};

struct RouteDisplayResult {
    EditMesh mesh;
    std::vector<RouteDisplayRecord> records;
    std::vector<ValidationIssue> issues;
};

// Derived viewport tubes from recorded dimensions. Corners are circular
// centerline fillets. Shared routes are one bundle envelope, never invented
// conductor separation. No obstacle/packing/manufacturing certification.
// Invalid routes are omitted with explicit issues; valid routes still display.
RouteDisplayResult build_route_display(const AssemblyDocument& document);

// Append without changing component body identities or emitter ownership.
void append_route_display(const AssemblyDocument& document, FlattenedAssembly* assembly);

} // namespace photon::rechner
