// Headless contract tests for Rechner electrical rules and ideal-DC powered
// state propagation. These tests do not claim circuit simulation, harness
// certification, thermal analysis, or electrical safety approval.
#include "rechner/electrical.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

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

static PortDefinition electrical_port(const char* key, const char* interface_key,
                                      PortGender gender) {
    PortDefinition port;
    port.key = key;
    port.label = key;
    port.kind = PortKind::Electrical;
    port.interface_key = interface_key;
    port.gender = gender;
    return port;
}

static ElectricalPin pin(const char* port, const char* number, const char* signal,
                         ElectricalRole role, double max_voltage = 0.0,
                         double max_current = 0.0) {
    ElectricalPin result;
    result.port_key = port;
    result.pin = number;
    result.label = port;
    result.signal = signal;
    result.role = role;
    result.max_voltage = max_voltage;
    result.max_current_a = max_current;
    return result;
}

static ComponentDefinition component(const char* key) {
    ComponentDefinition result;
    result.key = key;
    result.name = key;
    result.kind = ComponentKind::Electrical;
    result.purchasable = false;
    return result;
}

static Attribute ampacity(double value) {
    Attribute result;
    result.key = "conductor_ampacity_a";
    result.label = "AMPACITY";
    result.number = value;
    result.unit = "A";
    result.has_number = true;
    return result;
}

static AssemblyDocument powered_fixture() {
    AssemblyDocument document;

    ComponentDefinition supply = component("fixture:supply");
    supply.ports = {electrical_port("out+", "JST-XH-2", PortGender::Male),
                    electrical_port("gnd", "JST-XH-2", PortGender::Male)};
    supply.pins = {pin("out+", "1", "+12V", ElectricalRole::Positive, 15.0, 2.0),
                   pin("gnd", "2", "GND", ElectricalRole::Ground, 15.0, 2.0)};
    document.definitions.push_back(supply);

    ComponentDefinition lamp = component("fixture:lamp");
    lamp.kind = ComponentKind::Light;
    lamp.ports = {electrical_port("v+", "JST-XH-2", PortGender::Female),
                  electrical_port("gnd", "JST-XH-2", PortGender::Female)};
    lamp.pins = {pin("v+", "1", "+12V", ElectricalRole::Positive, 15.0, 1.0),
                 pin("gnd", "2", "GND", ElectricalRole::Ground, 15.0, 1.0)};
    LightSpec spec;
    spec.positive_port = "v+";
    spec.negative_port = "gnd";
    spec.nominal_voltage = 12.0;
    spec.power_w = 6.0;
    spec.lumens = 500.0;
    lamp.light = spec;
    document.definitions.push_back(lamp);

    ComponentDefinition conductor = component("fixture:wire");
    conductor.attributes.push_back(ampacity(1.0));
    document.definitions.push_back(conductor);

    ComponentInstance supply_instance;
    supply_instance.id = 1;
    supply_instance.definition_key = supply.key;
    supply_instance.name = "SUPPLY";
    document.instances.push_back(supply_instance);
    ComponentInstance lamp_instance;
    lamp_instance.id = 2;
    lamp_instance.definition_key = lamp.key;
    lamp_instance.name = "LAMP";
    document.instances.push_back(lamp_instance);

    ElectricalNet positive;
    positive.id = 10;
    positive.name = "+12V";
    positive.signal = "+12V";
    positive.terminals = {{1, "out+"}, {2, "v+"}};
    document.nets.push_back(positive);
    ElectricalNet ground;
    ground.id = 20;
    ground.name = "GND";
    ground.signal = "GND";
    ground.terminals = {{1, "gnd"}, {2, "gnd"}};
    document.nets.push_back(ground);

    Wire positive_wire;
    positive_wire.id = 30;
    positive_wire.name = "POSITIVE";
    positive_wire.net = positive.id;
    positive_wire.from = {1, "out+"};
    positive_wire.to = {2, "v+"};
    positive_wire.wire_definition = conductor.key;
    document.wires.push_back(positive_wire);
    Wire ground_wire = positive_wire;
    ground_wire.id = 31;
    ground_wire.name = "GROUND";
    ground_wire.net = ground.id;
    ground_wire.from = {1, "gnd"};
    ground_wire.to = {2, "gnd"};
    document.wires.push_back(ground_wire);

    PowerSource source;
    source.id = 40;
    source.instance = supply_instance.id;
    source.positive = {1, "out+"};
    source.negative = {1, "gnd"};
    source.voltage = 12.0;
    source.max_current_a = 1.0;
    document.power_sources.push_back(source);

    LightEmitter emitter;
    emitter.id = 50;
    emitter.instance = lamp_instance.id;
    emitter.positive = {2, "v+"};
    emitter.negative = {2, "gnd"};
    emitter.intensity_scale = 0.5;
    document.lights.push_back(emitter);
    return document;
}

static bool has_diagnostic(const ElectricalRuntimeResult& result,
                           const char* code, Id record_id = kInvalidId) {
    return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                       [&](const auto& diagnostic) {
        return diagnostic.code == code &&
               (record_id == kInvalidId || diagnostic.record_id == record_id);
    });
}

static std::vector<std::string> diagnostic_signature(
    const ElectricalRuntimeResult& result) {
    std::vector<std::string> signature;
    for (const ElectricalDiagnostic& diagnostic : result.diagnostics)
        signature.push_back(diagnostic.code + ":" +
                            std::to_string(diagnostic.record_id) + ":" +
                            diagnostic.path);
    return signature;
}

static void test_power_propagation_and_light() {
    AssemblyDocument document = powered_fixture();
    const ElectricalRuntimeResult result = evaluate_electrical_runtime(document);
    CHECK(result.valid(), "valid powered fixture has no error diagnostics");
    CHECK(result.nets.size() == 2 && result.components.size() == 2 &&
              result.lights.size() == 1,
          "runtime emits stable records for every net, component, and light");
    const PoweredNetState* positive = result.net(10);
    const PoweredNetState* ground = result.net(20);
    CHECK(positive && ground && positive->status == NetPowerStatus::Powered &&
              ground->status == NetPowerStatus::Powered,
          "enabled source powers both nets in one deterministic domain");
    CHECK(positive && ground && positive->domain_reference_net == 10 &&
              ground->domain_reference_net == 10 &&
              near(positive->relative_potential_v, 0.0) &&
              near(ground->relative_potential_v, -12.0),
          "lowest net ID anchors relative potential without inventing earth ground");
    CHECK(positive && positive->contributing_sources == std::vector<Id>({40}),
          "powered net records contributing source identity");
    CHECK(result.component(1)->status == ComponentPowerStatus::Powered &&
              result.component(2)->status == ComponentPowerStatus::Powered &&
              near(result.component(2)->applied_voltage_v, 12.0),
          "source and light component powered states propagate from the same nets");
    const RuntimeLightState* light = result.light(50);
    CHECK(light && light->state == LightPowerState::On && light->emitting,
          "powered component record functionally enables its light emitter");
    CHECK(light && near(light->applied_voltage_v, 12.0) &&
              near(light->current_a, 0.5) && near(light->luminous_flux_lm, 250.0),
          "light runtime derives applied voltage, load current, and scaled lumens");

    document.lights[0].enabled = false;
    const ElectricalRuntimeResult emitter_off = evaluate_electrical_runtime(document);
    CHECK(emitter_off.component(2)->status == ComponentPowerStatus::Powered,
          "disabling an emitter does not erase the component powered state");
    CHECK(emitter_off.light(50)->state == LightPowerState::Off &&
              !emitter_off.light(50)->emitting,
          "disabled emitter cannot emit despite powered terminals");

    document = powered_fixture();
    document.instance(2)->enabled = false;
    const ElectricalRuntimeResult component_off = evaluate_electrical_runtime(document);
    CHECK(component_off.component(2)->status == ComponentPowerStatus::Disabled,
          "disabled physical component has an explicit runtime state");
    CHECK(component_off.light(50)->state == LightPowerState::Off &&
              !component_off.light(50)->emitting,
          "disabled physical component gates the render-facing emitter");

    document = powered_fixture();
    document.lights[0].nominal_voltage = 5.0;
    document.power_sources[0].voltage = 5.0;
    const ElectricalRuntimeResult nominal_override =
        evaluate_electrical_runtime(document);
    CHECK(nominal_override.component(2)->status == ComponentPowerStatus::Powered &&
              nominal_override.light(50)->state == LightPowerState::On &&
              nominal_override.light(50)->emitting,
          "emitter nominal-voltage override is shared by component and light states");

    document = powered_fixture();
    document.definition("fixture:lamp")->pins.clear();
    document.nets[0].terminals.erase(document.nets[0].terminals.begin() + 1);
    document.nets[1].terminals.erase(document.nets[1].terminals.begin() + 1);
    document.wires.clear();
    document.lights[0].positive = {1, "out+"};
    document.lights[0].negative = {1, "gnd"};
    const ElectricalRuntimeResult driver_terminals =
        evaluate_electrical_runtime(document);
    CHECK(driver_terminals.component(2)->status == ComponentPowerStatus::Powered &&
              driver_terminals.light(50)->state == LightPowerState::On &&
              driver_terminals.light(50)->emitting,
          "physical light can be enabled through emitter terminals on a separate driver");

    document = powered_fixture();
    document.power_sources[0].enabled = false;
    const ElectricalRuntimeResult source_off = evaluate_electrical_runtime(document);
    CHECK(source_off.net(10)->status == NetPowerStatus::Floating &&
              source_off.component(2)->status == ComponentPowerStatus::Off &&
              source_off.light(50)->state == LightPowerState::Off,
          "disabled source deterministically propagates a floating/off state");
}

static void test_required_pins_and_domain_shorts() {
    AssemblyDocument document = powered_fixture();
    document.nets[1].terminals.erase(
        std::remove(document.nets[1].terminals.begin(),
                    document.nets[1].terminals.end(), PortRef{2, "gnd"}),
        document.nets[1].terminals.end());
    ElectricalRuntimeResult result = evaluate_electrical_runtime(document);
    CHECK(has_diagnostic(result, "REQUIRED_PIN_UNCONNECTED", 2),
          "default rule reports an unconnected required ground pin");
    CHECK(result.component(2)->status == ComponentPowerStatus::Unwired &&
              result.light(50)->state == LightPowerState::Unwired,
          "unconnected required terminal propagates to component and light state");

    ComponentDefinition data = component("fixture:data");
    data.ports.push_back(electrical_port("io", "HEADER-1", PortGender::Female));
    data.pins.push_back(pin("io", "1", "DATA", ElectricalRole::Data));
    document = powered_fixture();
    document.definitions.push_back(data);
    ComponentInstance data_instance;
    data_instance.id = 3;
    data_instance.definition_key = data.key;
    document.instances.push_back(data_instance);
    CHECK(!has_diagnostic(evaluate_electrical_runtime(document),
                          "REQUIRED_PIN_UNCONNECTED", 3),
          "signal/data pins remain optional under the documented default rule");
    ElectricalRuntimeOptions required_data;
    required_data.required_pin = [](const ComponentDefinition&,
                                    const ElectricalPin& candidate) {
        return candidate.role == ElectricalRole::Data;
    };
    CHECK(has_diagnostic(evaluate_electrical_runtime(document, required_data),
                         "REQUIRED_PIN_UNCONNECTED", 3),
          "caller-provided required-pin policy can require catalog-specific pins");

    document = powered_fixture();
    document.nets[0].terminals.push_back({2, "gnd"});
    document.nets[1].terminals.erase(
        std::remove(document.nets[1].terminals.begin(),
                    document.nets[1].terminals.end(), PortRef{2, "gnd"}),
        document.nets[1].terminals.end());
    result = evaluate_electrical_runtime(document);
    CHECK(has_diagnostic(result, "POLARITY_SHORT", 10),
          "positive and ground roles sharing a net report a polarity short");

    ComponentDefinition load5 = component("fixture:load5");
    load5.ports = {electrical_port("v+", "TEST", PortGender::Female)};
    load5.pins = {pin("v+", "1", "+5V", ElectricalRole::Power)};
    document = powered_fixture();
    document.definitions.push_back(load5);
    ComponentInstance load_instance;
    load_instance.id = 3;
    load_instance.definition_key = load5.key;
    document.instances.push_back(load_instance);
    document.nets[0].terminals.push_back({3, "v+"});
    result = evaluate_electrical_runtime(document);
    CHECK(has_diagnostic(result, "POWER_DOMAIN_SHORT", 10),
          "distinct recorded +5V and +12V power domains sharing a net are explicit");
}

static void test_connector_and_ampacity_rules() {
    AssemblyDocument document = powered_fixture();
    ComponentDefinition* lamp = document.definition("fixture:lamp");
    lamp->ports[0].interface_key = "MOLEX-2";
    lamp->ports[0].gender = PortGender::Male;
    ElectricalRuntimeResult result = evaluate_electrical_runtime(document);
    CHECK(has_diagnostic(result, "CONNECTOR_INTERFACE_MISMATCH", 30),
          "wire endpoint interface mismatch is detected");
    CHECK(has_diagnostic(result, "CONNECTOR_GENDER_MISMATCH", 30),
          "equal non-neutral connector genders are detected");

    document = powered_fixture();
    document.definition("fixture:wire")->attributes[0].number = 0.25;
    result = evaluate_electrical_runtime(document);
    CHECK(has_diagnostic(result, "CONDUCTOR_OVER_AMPACITY", 30) &&
              has_diagnostic(result, "CONDUCTOR_OVER_AMPACITY", 31),
          "full-net estimated light load is checked against each recorded conductor rating");
    CHECK(!result.valid(), "over-ampacity conductor is an error result");

    document = powered_fixture();
    document.definition("fixture:wire")->attributes.clear();
    result = evaluate_electrical_runtime(document);
    CHECK(has_diagnostic(result, "CONDUCTOR_AMPACITY_UNKNOWN", 30) &&
              has_diagnostic(result, "CONDUCTOR_AMPACITY_UNKNOWN", 31),
          "loaded unrated conductors warn instead of guessing an AWG ampacity");
    CHECK(result.valid(), "unknown ampacity remains a warning, not a fabricated failure");

    ElectricalRuntimeOptions custom;
    custom.conductor_ampacity = [](const AssemblyDocument&, const Wire&) {
        return std::optional<double>(2.0);
    };
    result = evaluate_electrical_runtime(document, custom);
    CHECK(!has_diagnostic(result, "CONDUCTOR_AMPACITY_UNKNOWN") &&
              !has_diagnostic(result, "CONDUCTOR_OVER_AMPACITY"),
          "explicit project ampacity resolver overrides missing catalog metadata");

    document = powered_fixture();
    document.power_sources[0].max_current_a = 0.25;
    result = evaluate_electrical_runtime(document);
    CHECK(has_diagnostic(result, "SOURCE_OVER_CURRENT", 40),
          "estimated enabled light load checks recorded source current rating");
}

static void test_voltage_mismatch_and_conflict() {
    AssemblyDocument document = powered_fixture();
    document.power_sources[0].voltage = 9.0;
    ElectricalRuntimeResult result = evaluate_electrical_runtime(document);
    CHECK(result.component(2)->status == ComponentPowerStatus::Undervoltage &&
              result.light(50)->state == LightPowerState::Undervoltage &&
              !result.light(50)->emitting,
          "nominal-voltage mismatch propagates a non-emitting undervoltage state");
    CHECK(has_diagnostic(result, "LIGHT_UNDERVOLTAGE", 50),
          "light undervoltage has a stable warning diagnostic");

    document = powered_fixture();
    document.power_sources[0].voltage = 16.0;
    result = evaluate_electrical_runtime(document);
    CHECK(result.component(2)->status == ComponentPowerStatus::Overvoltage &&
              result.light(50)->state == LightPowerState::Overvoltage,
          "overvoltage propagates to component and light records");
    CHECK(has_diagnostic(result, "PIN_VOLTAGE_EXCEEDED", 2) &&
              has_diagnostic(result, "LIGHT_OVERVOLTAGE", 50),
          "pin maximum and light nominal overvoltage are diagnosed separately");

    document = powered_fixture();
    PowerSource conflicting = document.power_sources[0];
    conflicting.id = 41;
    conflicting.voltage = 5.0;
    document.power_sources.push_back(conflicting);
    result = evaluate_electrical_runtime(document);
    CHECK(has_diagnostic(result, "SOURCE_VOLTAGE_CONFLICT"),
          "inconsistent ideal source constraints report voltage conflict");
    CHECK(result.net(10)->status == NetPowerStatus::Conflict &&
              result.net(20)->status == NetPowerStatus::Conflict,
          "voltage conflict propagates to the entire source-connected net domain");
    CHECK(result.component(2)->status == ComponentPowerStatus::Conflict &&
              result.light(50)->state == LightPowerState::Conflict &&
              !result.light(50)->emitting,
          "conflicting voltage domain disables physical light emission");
}

static void test_determinism() {
    AssemblyDocument a = powered_fixture();
    AssemblyDocument b = a;
    std::reverse(b.definitions.begin(), b.definitions.end());
    std::reverse(b.instances.begin(), b.instances.end());
    std::reverse(b.nets.begin(), b.nets.end());
    for (ElectricalNet& net : b.nets)
        std::reverse(net.terminals.begin(), net.terminals.end());
    std::reverse(b.wires.begin(), b.wires.end());
    std::reverse(b.power_sources.begin(), b.power_sources.end());
    std::reverse(b.lights.begin(), b.lights.end());
    const ElectricalRuntimeResult one = evaluate_electrical_runtime(a);
    const ElectricalRuntimeResult two = evaluate_electrical_runtime(b);
    CHECK(one.nets.size() == two.nets.size() &&
              one.components.size() == two.components.size() &&
              one.lights.size() == two.lights.size(),
          "record vector reordering preserves runtime output sizes");
    for (std::size_t i = 0; i < one.nets.size(); ++i)
        CHECK(one.nets[i].net == two.nets[i].net &&
                  one.nets[i].status == two.nets[i].status &&
                  near(one.nets[i].relative_potential_v,
                       two.nets[i].relative_potential_v),
              "net propagation is deterministic under input reordering");
    for (std::size_t i = 0; i < one.components.size(); ++i)
        CHECK(one.components[i].instance == two.components[i].instance &&
                  one.components[i].status == two.components[i].status &&
                  near(one.components[i].applied_voltage_v,
                       two.components[i].applied_voltage_v),
              "component powered states are deterministic under input reordering");
    CHECK(diagnostic_signature(one) == diagnostic_signature(two),
          "diagnostics have deterministic identity and ordering");
}

int main() {
    test_power_propagation_and_light();
    test_required_pins_and_domain_shorts();
    test_connector_and_ampacity_rules();
    test_voltage_mismatch_and_conflict();
    test_determinism();
    std::printf("rechner_electrical_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
