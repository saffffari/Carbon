#pragma once

#include "model.hpp"
#include "alu/jsonio.hpp"

#include <string>
#include <vector>

namespace photon::rechner {

enum class IssueSeverity { Warning, Error };

struct ValidationIssue {
    IssueSeverity severity = IssueSeverity::Error;
    std::string code;
    std::string path;
    std::string message;
};

struct ValidationResult {
    std::vector<ValidationIssue> issues;

    bool ok() const;
    std::string summary() const;
};

enum class LightPowerState {
    Off,
    On,
    Unwired,
    Undervoltage,
    Overvoltage,
    Conflict,
};

struct LightEvaluation {
    Id emitter = kInvalidId;
    LightPowerState state = LightPowerState::Off;
    double applied_voltage = 0.0;
    std::string detail;
};

class AssemblyDocument {
public:
    static constexpr const char* kSchema = "2photon.rechner/v1";

    Id next_id = 1;
    std::string name;
    std::string source_uri;
    std::string catalog_revision;
    std::vector<ComponentDefinition> definitions; // embedded catalog snapshots
    std::vector<Collection> collections;
    std::vector<ComponentInstance> instances;
    std::vector<Mate> mates;
    std::vector<ElectricalNet> nets;
    std::vector<RoutedPath> routes;
    std::vector<Wire> wires;
    std::vector<PowerSource> power_sources;
    std::vector<LightEmitter> lights;
    std::vector<KinematicJoint> joints;
    std::vector<TensionCable> tension_cables;
    std::vector<ProcurementRecord> procurement;

    bool empty() const;
    Id take_id();

    ComponentDefinition* definition(const std::string& key);
    const ComponentDefinition* definition(const std::string& key) const;
    ComponentInstance* instance(Id id);
    const ComponentInstance* instance(Id id) const;
    const Collection* collection(Id id) const;
    const RoutedPath* route(Id id) const;
    const ElectricalNet* net(Id id) const;
    const PortDefinition* port(const PortRef& ref) const;

    bool world_pose(Id instance_id, Pose* out, std::string* err = nullptr) const;
    bool port_world_pose(const PortRef& ref, Pose* out, std::string* err = nullptr) const;

    ValidationResult validate() const;
    std::vector<LightEvaluation> evaluate_lights() const;

    bool save(const std::string& path, std::string* err = nullptr) const;
    alu::JValue to_json() const;
    static bool from_json(const alu::JValue& value, AssemblyDocument* out,
                          std::string* err = nullptr);
    static bool load(const std::string& path, AssemblyDocument* out,
                     std::string* err = nullptr);
};

double route_length_mm(const RoutedPath& route);
double tension_cable_length_mm(const AssemblyDocument& doc, const TensionCable& cable,
                               std::string* err = nullptr);
const char* to_string(LightPowerState state);

} // namespace photon::rechner
