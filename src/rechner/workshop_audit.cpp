#include "workshop_audit.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

namespace photon::rechner {
namespace {
const Attribute* attribute(const ComponentDefinition& definition, const std::string& key) {
    const auto it = std::find_if(definition.attributes.begin(), definition.attributes.end(),
                               [&](const Attribute& a) { return a.key == key; });
    return it == definition.attributes.end() ? nullptr : &*it;
}
bool text_attribute(const ComponentDefinition& definition, const std::string& key) {
    const auto* a = attribute(definition, key);
    return a && !a->text.empty();
}
bool http_url(const std::string& value) {
    return value.starts_with("https://") || value.starts_with("http://");
}
std::string cell(std::string value) {
    std::string out;
    for (char c : value) {
        if (c == '|' || c == '\\' || c == '[' || c == ']' || c == '<' || c == '>')
            out.push_back('\\');
        out.push_back(c == '\n' || c == '\r' ? ' ' : c);
    }
    return out;
}
const ElectricalPin* pin(const AssemblyDocument& doc, const PortRef& terminal) {
    const auto* instance = doc.instance(terminal.instance);
    const auto* definition = instance ? doc.definition(instance->definition_key) : nullptr;
    if (!definition) return nullptr;
    const auto it = std::find_if(definition->pins.begin(), definition->pins.end(),
        [&](const ElectricalPin& p) { return p.port_key == terminal.port; });
    return it == definition->pins.end() ? nullptr : &*it;
}
std::string terminal_name(const AssemblyDocument& doc, const PortRef& terminal) {
    const auto* instance = doc.instance(terminal.instance);
    return (instance && !instance->name.empty() ? instance->name : std::to_string(terminal.instance)) +
           "/" + terminal.port;
}
} // namespace

WorkshopReport audit_workshop(const AssemblyDocument& doc) {
    WorkshopReport out;
    out.document = doc.validate();
    out.electrical = evaluate_electrical_runtime(doc);
    // Avoid undefined quantity/rounding behavior on malformed documents.
    if (out.document.ok()) out.bom = make_bom(doc);
    auto issue = [&](IssueSeverity severity, const char* code, const std::string& path,
                     std::string message) {
        out.issues.push_back({severity, code, path, std::move(message)});
    };
    std::set<std::string> used;
    for (const auto& instance : doc.instances) used.insert(instance.definition_key);
    for (const auto& d : doc.definitions) {
        if (!used.contains(d.key)) continue;
        if (d.kind == ComponentKind::Assembly) continue; // a group: nothing to buy or draw
        if (d.purchasable && !http_url(d.supplier_part.product_url))
            issue(IssueSeverity::Warning, "PURCHASE_LINK_MISSING", d.key,
                  "Record a direct product purchase page.");
        if (d.geometry.uri.empty())
            issue(IssueSeverity::Warning, "CAD_MISSING", d.key, "No component geometry is recorded.");
        else if (d.geometry.sha256.empty() ||
                 (!http_url(d.supplier_part.cad_url) && !text_attribute(d, "cad_source_url") &&
                  !text_attribute(d, "technical_drawing_url")))
            issue(IssueSeverity::Warning, "CAD_SOURCE_UNVERIFIED", d.key,
                  "Record the official CAD or technical drawing source and geometry content hash.");
        if (d.kind == ComponentKind::Custom && !text_attribute(d, "manufacturing_strategy"))
            issue(IssueSeverity::Warning, "MANUFACTURING_STRATEGY_MISSING", d.key,
                  "Custom part needs a manufacturing strategy, stock, finish and critical tolerances.");
        if (!d.pins.empty() && !text_attribute(d, "datasheet_url"))
            issue(IssueSeverity::Warning, "DATASHEET_MISSING", d.key,
                  "Pin ratings have no recorded datasheet reference; verify the exact part and revision.");
        if (!d.pins.empty() && !text_attribute(d, "pinout_verified_at_utc"))
            issue(IssueSeverity::Warning, "PINOUT_UNVERIFIED", d.key,
                  "Pin positions and I/O ratings need a dated verification against the datasheet.");
        for (const auto& p : d.prices)
            if (p.captured_at_utc.empty() || !http_url(p.source_url))
                issue(IssueSeverity::Warning, "PRICE_SOURCE_MISSING", d.key,
                      "A price snapshot is missing its observation date or source page.");
        std::vector<glm::dvec3> positions;
        for (const auto& p : d.pins) {
            const auto port = std::find_if(d.ports.begin(), d.ports.end(),
                [&](const PortDefinition& v) { return v.key == p.port_key; });
            if (port != d.ports.end()) positions.push_back(port->local_pose.origin);
        }
        if (positions.size() > 1 && std::all_of(positions.begin() + 1, positions.end(),
                [&](const glm::dvec3& p) { return glm::distance(p, positions.front()) < 1e-6; }))
            issue(IssueSeverity::Warning, "PIN_GEOMETRY_UNRESOLVED", d.key,
                  "All pin coordinates coincide; this proxy cannot establish physical wire endpoints.");
    }
    std::set<std::pair<Id, std::string>> connected;
    for (const auto& net : doc.nets) {
        std::vector<const ElectricalPin*> outputs, inputs;
        for (const auto& terminal : net.terminals) {
            connected.emplace(terminal.instance, terminal.port);
            const auto* p = pin(doc, terminal);
            const auto* instance = doc.instance(terminal.instance);
            if (!p || !instance || !instance->enabled) continue;
            if (p->direction == PinDirection::Output) outputs.push_back(p);
            if (p->direction == PinDirection::Input || p->direction == PinDirection::Bidirectional)
                inputs.push_back(p);
        }
        if (outputs.size() > 1)
            issue(IssueSeverity::Warning, "SIGNAL_MULTIPLE_DRIVERS", "net:" + std::to_string(net.id),
                  "Multiple declared signal outputs share this net; verify open-drain or tri-state behavior.");
        for (const auto* driver : outputs) for (const auto* receiver : inputs) {
            double limit = receiver->max_voltage;
            if (receiver->five_volt_tolerant) limit = std::max(limit, 5.0);
            if (driver->logic_voltage > 0.0 && limit > 0.0 && driver->logic_voltage > limit + 1e-6)
                issue(IssueSeverity::Error, "SIGNAL_OVERVOLTAGE", "net:" + std::to_string(net.id),
                      "Declared output logic voltage exceeds an input pin's recorded voltage limit.");
        }
    }
    for (const auto& instance : doc.instances) {
        const auto* d = doc.definition(instance.definition_key);
        if (!d || !instance.enabled) continue;
        for (const auto& p : d->pins)
            if (p.required && !connected.contains({instance.id, p.port_key}))
                issue(IssueSeverity::Error, "REQUIRED_PIN_UNCONNECTED",
                      "instance:" + std::to_string(instance.id) + "/" + p.port_key,
                      "An explicitly required pin has no net.");
        if (d->kind == ComponentKind::Fastener || d->kind == ComponentKind::Panel) {
            const bool mated = std::any_of(doc.mates.begin(), doc.mates.end(), [&](const Mate& mate) {
                return mate.seated && (mate.a.instance == instance.id || mate.b.instance == instance.id);
            });
            const bool jointed = std::any_of(doc.joints.begin(), doc.joints.end(), [&](const KinematicJoint& joint) {
                return joint.enabled && (joint.parent_instance == instance.id || joint.child_instance == instance.id);
            });
            if (!mated && !jointed)
                issue(IssueSeverity::Warning, "FASTENING_UNRECORDED", "instance:" + std::to_string(instance.id),
                      "Record the seated mate or fixed joint and the required fastening hardware.");
        }
    }
    for (const auto& route : doc.routes) {
        const std::string path = "route:" + std::to_string(route.id);
        if (!(route.diameter_mm > 0.0))
            issue(IssueSeverity::Warning, "ROUTE_DIAMETER_MISSING", path,
                  "Record the outer cable or conductor diameter for clearance planning.");
        if (!(route.minimum_bend_radius_mm > 0.0))
            issue(IssueSeverity::Warning, "BEND_RADIUS_UNVERIFIED", path,
                  "Record the cable manufacturer's minimum bend radius.");
        if (route.material_definition.empty())
            issue(IssueSeverity::Warning, "CABLE_STOCK_MISSING", path,
                  "Link the route to purchasable cable or wire stock.");
        const auto count = std::count_if(doc.wires.begin(), doc.wires.end(),
            [&](const Wire& wire) { return wire.route == route.id; });
        if (count > 1)
            issue(IssueSeverity::Warning, "BUNDLE_CLEARANCE_UNVERIFIED", path,
                  std::to_string(count) + " conductors share this route; bundle packing and clearance have not been solved.");
    }
    return out;
}

std::vector<glm::vec3> workshop_emission(const AssemblyDocument& document,
                                       const ElectricalRuntimeResult& electrical,
                                       const std::vector<SolidOwner>& owners) {
    std::vector<glm::vec3> result(owners.size(), glm::vec3(0));
    for (std::size_t solid = 0; solid < owners.size(); ++solid) {
        const auto& owner = owners[solid];
        const auto* instance = document.instance(owner.instance_id);
        const auto* definition = instance ? document.definition(instance->definition_key) : nullptr;
        if (!owner.valid || !definition) continue;
        bool emitting_surface = false;
        for (const auto& a : definition->attributes) {
            if (a.key == "emissive_source_solid" && a.has_number &&
                a.number == static_cast<double>(owner.source_solid)) emitting_surface = true;
            if (a.key == "emissive_whole_component" && a.text == "true") emitting_surface = true;
        }
        if (!emitting_surface) continue;
        for (const auto& emitter : document.lights) {
            if (emitter.instance != owner.instance_id) continue;
            const auto* state = electrical.light(emitter.id);
            if (!state || !state->emitting) continue;
            glm::dvec3 color = definition->light ? definition->light->rgb : glm::dvec3(1.0);
            if (definition->light && definition->light->color_temperature_k > 0 &&
                definition->light->color_temperature_k < 4000) color *= glm::dvec3(1.0, .78, .48);
            result[solid] = glm::vec3(color * emitter.intensity_scale);
        }
    }
    return result;
}

std::string workshop_report_markdown(const AssemblyDocument& doc, const WorkshopReport& report) {
    std::ostringstream out;
    out << "# " << cell(doc.name.empty() ? "Carbon workshop review" : doc.name) << "\n\n"
        << "Recorded component, wiring and procurement review. Prices are dated snapshots. "
        << "This report does not generate fabrication instructions or certify electrical compatibility.\n\n"
        << "## Components\n\n| Component | Part | Purchase page | Geometry |\n|---|---|---|---|\n";
    for (const auto& i : doc.instances) {
        const auto* d = doc.definition(i.definition_key);
        if (!d) continue;
        out << "| " << cell(i.name) << " | " << cell(d->supplier_part.sku) << " | "
            << cell(d->supplier_part.product_url) << " | " << cell(d->geometry.uri) << " |\n";
    }
    out << "\n## Pins and nets\n\n| Net | Endpoint | Signal | Direction | Logic V | Max V |\n|---|---|---|---|---|---|\n";
    for (const auto& n : doc.nets) for (const auto& endpoint : n.terminals) {
        const auto* p = pin(doc, endpoint);
        out << "| " << cell(n.name) << " | " << cell(terminal_name(doc, endpoint)) << " | "
            << (p ? cell(p->signal) : "UNKNOWN") << " | " << (p ? to_string(p->direction) : "UNKNOWN")
            << " | " << (p && p->logic_voltage > 0 ? std::to_string(p->logic_voltage) : "UNKNOWN")
            << " | " << (p && p->max_voltage > 0 ? std::to_string(p->max_voltage) : "UNKNOWN") << " |\n";
    }
    out << "\n## Routes\n\n| Route | Length mm | Diameter mm | Conductors |\n|---|---|---|---|\n";
    for (const auto& route : doc.routes)
        out << "| " << cell(route.name) << " | " << route_length_mm(route) << " | "
            << route.diameter_mm << " | " << std::count_if(doc.wires.begin(), doc.wires.end(),
                [&](const Wire& w) { return w.route == route.id; }) << " |\n";
    out << "\n## Bill of materials\n\n| Part | Quantity | Unit | Unit price | Currency | Observed |\n|---|---|---|---|---|---|\n";
    out << std::fixed << std::setprecision(2);
    for (const auto& line : report.bom.lines) {
        out << "| " << cell(line.description) << " | " << line.purchase_quantity << " | "
            << to_string(line.purchase_unit) << " | ";
        if (line.price_known) out << line.unit_price; else out << "QUOTE REQUIRED";
        out << " | " << cell(line.currency) << " | " << cell(line.price_captured_at_utc) << " |\n";
    }
    out << "\n## Checks requiring attention\n\n";
    for (const auto& i : report.document.issues) out << "- " << cell(i.code + ": " + i.path + " — " + i.message) << "\n";
    for (const auto& i : report.electrical.diagnostics) out << "- " << cell(i.code + ": " + i.path + " — " + i.message) << "\n";
    for (const auto& i : report.issues) out << "- " << cell(i.code + ": " + i.path + " — " + i.message) << "\n";
    for (const auto& i : report.bom.issues) out << "- " << cell(i) << "\n";
    out << "\n## Custom manufacturing strategies\n\n";
    for (const auto& d : doc.definitions) if (d.kind == ComponentKind::Custom) {
        const auto* strategy = attribute(d, "manufacturing_strategy");
        out << "- " << cell(d.name) << ": " << (strategy ? cell(strategy->text) : "MISSING") << "\n";
    }
    return out.str();
}
} // namespace photon::rechner
