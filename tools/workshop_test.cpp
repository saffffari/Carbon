#include "rechner/workshop_audit.hpp"

#include <algorithm>
#include <cstdio>

using namespace photon::rechner;
namespace {
bool has(const WorkshopReport& r, const char* code) {
    return std::any_of(r.issues.begin(), r.issues.end(), [&](const auto& i) { return i.code == code; });
}
ComponentDefinition part(const char* key, PinDirection direction, double logic, double limit) {
    ComponentDefinition d;
    d.key = d.name = key;
    d.kind = ComponentKind::Electrical;
    d.purchasable = false;
    PortDefinition port;
    port.key = "IO";
    port.kind = PortKind::Electrical;
    d.ports.push_back(port);
    ElectricalPin p;
    p.pin = p.port_key = "IO";
    p.role = ElectricalRole::Signal;
    p.direction = direction;
    p.logic_voltage = logic;
    p.max_voltage = limit;
    p.required = true;
    d.pins.push_back(p);
    return d;
}
}
int main() {
    int checks = 0, failures = 0;
    auto check = [&](bool yes, const char* message) { ++checks; if (!yes) { ++failures; std::printf("FAIL: %s\n", message); } };
    AssemblyDocument doc;
    doc.name = "Workshop | test";
    doc.definitions = {part("driver", PinDirection::Output, 5, 5), part("receiver", PinDirection::Input, 3.3, 3.3)};
    ComponentInstance a; a.id = doc.take_id(); a.name = a.definition_key = "driver";
    ComponentInstance b; b.id = doc.take_id(); b.name = b.definition_key = "receiver";
    doc.instances = {a, b};
    auto report = audit_workshop(doc);
    check(has(report, "REQUIRED_PIN_UNCONNECTED"), "explicitly required signal pin checked");
    check(has(report, "DATASHEET_MISSING"), "datasheet evidence required");
    ElectricalNet net;
    net.id = doc.take_id(); net.name = "DATA"; net.terminals = {{a.id, "IO"}, {b.id, "IO"}};
    doc.nets.push_back(net);
    report = audit_workshop(doc);
    check(has(report, "SIGNAL_OVERVOLTAGE"), "5V driver rejected by 3.3V input rating");
    check(!has(report, "REQUIRED_PIN_UNCONNECTED"), "connected pin clears required issue");
    doc.definitions[1].pins[0].five_volt_tolerant = true;
    check(!has(audit_workshop(doc), "SIGNAL_OVERVOLTAGE"), "explicit tolerance accepted");
    doc.definitions[1].pins[0].direction = PinDirection::Output;
    check(has(audit_workshop(doc), "SIGNAL_MULTIPLE_DRIVERS"), "multiple output contention flagged");
    doc.definitions[1].kind = ComponentKind::Custom;
    report = audit_workshop(doc);
    check(has(report, "MANUFACTURING_STRATEGY_MISSING"), "custom part needs manufacturing strategy");
    Attribute strategy; strategy.key = "manufacturing_strategy"; strategy.text = "Mill from 6061 plate; deburr.";
    doc.definitions[1].attributes.push_back(strategy);
    check(!has(audit_workshop(doc), "MANUFACTURING_STRATEGY_MISSING"), "recorded strategy retained");
    RoutedPath route; route.id = doc.take_id(); route.name = "Harness";
    route.points = {{{0,0,0}, 0, false}, {{10,0,0}, 0, false}};
    doc.routes.push_back(route);
    report = audit_workshop(doc);
    check(has(report, "ROUTE_DIAMETER_MISSING"), "unknown cable width flagged");
    check(has(report, "BEND_RADIUS_UNVERIFIED"), "bend radius evidence flagged");
    const auto markdown = workshop_report_markdown(doc, report);
    check(markdown.find("Workshop \\| test") != std::string::npos, "markdown table text escaped");
    check(markdown.find("Mill from 6061") != std::string::npos, "manufacturing intent exported");
    check(markdown.find("receiver / IO") == std::string::npos && markdown.find("receiver/IO") != std::string::npos, "pin identity exported");
    doc.instances[0].quantity = 0;
    report = audit_workshop(doc);
    check(!report.document.ok() && report.bom.lines.empty(), "malformed document has no misleading BOM");
    AssemblyDocument lights;
    ComponentDefinition lamp;
    lamp.key = lamp.name = "lamp"; lamp.kind = ComponentKind::Light; lamp.purchasable = false;
    lamp.geometry.uri = "builtin://electronics/box/10/10/2";
    lamp.geometry.format = "procedural";
    lamp.light = LightSpec{}; lamp.light->positive_port = "P"; lamp.light->negative_port = "N";
    lamp.light->nominal_voltage = 5; lamp.light->power_w = 1; lamp.light->lumens = 100;
    for (const auto& key : {"P", "N"}) {
        PortDefinition port; port.key = key; port.kind = PortKind::Electrical; lamp.ports.push_back(port);
        ElectricalPin p; p.port_key = p.pin = key;
        p.role = std::string(key) == "P" ? ElectricalRole::Power : ElectricalRole::Ground;
        lamp.pins.push_back(p);
    }
    Attribute surface; surface.key = "emissive_source_solid"; surface.has_number = true; surface.number = 1;
    lamp.attributes.push_back(surface); lights.definitions.push_back(lamp);
    ComponentInstance light_instance; light_instance.id = lights.take_id(); light_instance.definition_key = "lamp";
    lights.instances.push_back(light_instance);
    PowerSource source; source.id = lights.take_id(); source.instance = light_instance.id;
    source.positive = {light_instance.id,"P"}; source.negative = {light_instance.id,"N"}; source.voltage = 5;
    lights.power_sources.push_back(source);
    for (const auto& key : {"P", "N"}) {
        ElectricalNet n; n.id = lights.take_id(); n.name = key; n.terminals = {{light_instance.id,key}};
        lights.nets.push_back(n);
    }
    LightEmitter emitter; emitter.id = lights.take_id(); emitter.instance = light_instance.id;
    emitter.positive = source.positive; emitter.negative = source.negative;
    lights.lights.push_back(emitter);
    const std::vector<SolidOwner> owners = {{true,light_instance.id,0},{true,light_instance.id,1}};
    auto emission = workshop_emission(lights, evaluate_electrical_runtime(lights), owners);
    check(emission[0] == glm::vec3(0) && emission[1].x > 0,
          "only explicitly selected powered source solid emits");
    lights.lights[0].enabled = false;
    emission = workshop_emission(lights, evaluate_electrical_runtime(lights), owners);
    check(emission[1] == glm::vec3(0), "light off clears emission");
    lights.lights[0].enabled = true; lights.power_sources[0].enabled = false;
    emission = workshop_emission(lights, evaluate_electrical_runtime(lights), owners);
    check(emission[1] == glm::vec3(0), "unpowered light never emits");
    std::printf("workshop_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
