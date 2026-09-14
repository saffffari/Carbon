#pragma once

#include "bom.hpp"
#include "electrical.hpp"
#include "materialize.hpp"

namespace photon::rechner {

// Evidence checks over recorded component data. Missing datasheets and
// manufacturing information remain visible; this is not a simulation engine.
struct WorkshopReport {
    ValidationResult document;
    ElectricalRuntimeResult electrical;
    BomReport bom;
    std::vector<ValidationIssue> issues;
};

WorkshopReport audit_workshop(const AssemblyDocument& document);
std::string workshop_report_markdown(const AssemblyDocument& document,
                                     const WorkshopReport& report);
// Relative appearance color, not calibrated radiance. Only explicitly bound
// emitting source solids with a powered runtime emitter return nonzero values.
std::vector<glm::vec3> workshop_emission(const AssemblyDocument& document,
                                       const ElectricalRuntimeResult& electrical,
                                       const std::vector<SolidOwner>& owners);

} // namespace photon::rechner
