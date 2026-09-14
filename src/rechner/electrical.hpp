#pragma once

// Deterministic low-voltage connectivity/rules evaluation for Rechner
// assemblies. This layer validates recorded intent and propagates ideal DC
// source constraints across logical nets. It is not SPICE, a protection-device
// model, a wire-harness certification, or an electrical safety approval.

#include "document.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace photon::rechner {

enum class ElectricalDiagnosticSeverity { Info, Warning, Error };

struct ElectricalDiagnostic {
    ElectricalDiagnosticSeverity severity = ElectricalDiagnosticSeverity::Error;
    std::string code;
    std::string path;
    Id record_id = kInvalidId;
    PortRef terminal;
    std::string message;
};

enum class NetPowerStatus { Floating, Powered, Conflict };

struct PoweredNetState {
    Id net = kInvalidId;
    NetPowerStatus status = NetPowerStatus::Floating;
    // Relative to the lowest-ID net in this source-connected domain. Absolute
    // ground potential is intentionally not inferred.
    double relative_potential_v = 0.0;
    Id domain_reference_net = kInvalidId;
    std::vector<Id> contributing_sources;
};

enum class ComponentPowerStatus {
    NotApplicable,
    Disabled,
    Unwired,
    Off,
    Powered,
    Undervoltage,
    Overvoltage,
    Conflict,
};

struct PoweredComponentState {
    Id instance = kInvalidId;
    ComponentPowerStatus status = ComponentPowerStatus::NotApplicable;
    PortRef positive;
    PortRef negative;
    double applied_voltage_v = 0.0;
    double nominal_voltage_v = 0.0;
    std::string detail;
};

struct RuntimeLightState {
    Id emitter = kInvalidId;
    Id instance = kInvalidId;
    LightPowerState state = LightPowerState::Off;
    bool emitting = false;
    double applied_voltage_v = 0.0;
    double current_a = 0.0;
    double luminous_flux_lm = 0.0;
    std::string detail;
};

using RequiredPinRule =
    std::function<bool(const ComponentDefinition&, const ElectricalPin&)>;
using ConductorAmpacityResolver =
    std::function<std::optional<double>(const AssemblyDocument&, const Wire&)>;

struct ElectricalRuntimeOptions {
    // Default: Positive, Negative, Power, and Ground pins are required.
    RequiredPinRule required_pin;
    // Default: numeric ampacity_a/conductor_ampacity_a/max_current_a attribute
    // on the wire or route material definition. No AWG ampacity is guessed.
    ConductorAmpacityResolver conductor_ampacity;
    double source_constraint_tolerance_v = 1e-6;
    double nominal_voltage_tolerance_fraction = 0.10;
    bool warn_unrated_loaded_conductors = true;
};

struct ElectricalRuntimeResult {
    std::vector<ElectricalDiagnostic> diagnostics;
    std::vector<PoweredNetState> nets;
    std::vector<PoweredComponentState> components;
    std::vector<RuntimeLightState> lights;

    bool valid() const;
    const PoweredNetState* net(Id id) const;
    const PoweredComponentState* component(Id instance_id) const;
    const RuntimeLightState* light(Id emitter_id) const;
};

bool default_required_pin(const ComponentDefinition& definition,
                          const ElectricalPin& pin);
std::optional<double> recorded_conductor_ampacity_a(const AssemblyDocument& document,
                                                     const Wire& wire);

ElectricalRuntimeResult evaluate_electrical_runtime(
    const AssemblyDocument& document,
    const ElectricalRuntimeOptions& options = {});

const char* to_string(ElectricalDiagnosticSeverity value);
const char* to_string(NetPowerStatus value);
const char* to_string(ComponentPowerStatus value);

} // namespace photon::rechner
