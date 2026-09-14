#include "electrical.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace photon::rechner {

namespace {

struct PortRefLess {
    bool operator()(const PortRef& a, const PortRef& b) const {
        if (a.instance != b.instance) return a.instance < b.instance;
        return a.port < b.port;
    }
};

std::string ref_path(const PortRef& ref) {
    return "instance:" + std::to_string(ref.instance) + "/port:" + ref.port;
}

std::string normalized(std::string text) {
    text.erase(std::remove_if(text.begin(), text.end(), [](unsigned char c) {
                   return std::isspace(c) != 0;
               }),
               text.end());
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return text;
}

std::string normalized_attribute_key(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        if (c == '-' || std::isspace(c)) return '_';
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

bool is_positive(ElectricalRole role) {
    return role == ElectricalRole::Positive || role == ElectricalRole::Power;
}

bool is_negative(ElectricalRole role) {
    return role == ElectricalRole::Negative || role == ElectricalRole::Ground;
}

struct InstanceActivity {
    bool enabled = false;
    bool hierarchy_valid = true;
    std::string detail;
};

InstanceActivity instance_activity(const AssemblyDocument& document, Id instance_id) {
    InstanceActivity out;
    out.enabled = true;
    std::unordered_set<Id> seen;
    Id current = instance_id;
    while (current != kInvalidId) {
        if (!seen.insert(current).second) {
            out.enabled = false;
            out.hierarchy_valid = false;
            out.detail = "instance hierarchy cycle at " + std::to_string(current);
            return out;
        }
        const ComponentInstance* instance = document.instance(current);
        if (!instance) {
            out.enabled = false;
            out.hierarchy_valid = false;
            out.detail = "missing instance " + std::to_string(current);
            return out;
        }
        out.enabled = out.enabled && instance->enabled;
        current = instance->parent_instance;
    }
    return out;
}

void diagnostic(ElectricalRuntimeResult* result, ElectricalDiagnosticSeverity severity,
                std::string code, std::string path, Id record_id,
                PortRef terminal, std::string message) {
    result->diagnostics.push_back({severity, std::move(code), std::move(path), record_id,
                                   std::move(terminal), std::move(message)});
}

const ElectricalPin* pin_for(const AssemblyDocument& document, const PortRef& ref) {
    const ComponentInstance* instance = document.instance(ref.instance);
    const ComponentDefinition* definition =
        instance ? document.definition(instance->definition_key) : nullptr;
    if (!definition) return nullptr;
    const ElectricalPin* best = nullptr;
    for (const ElectricalPin& pin : definition->pins) {
        if (pin.port_key != ref.port) continue;
        if (!best || pin.pin < best->pin) best = &pin;
    }
    return best;
}

struct PairVoltage {
    enum class State { Unwired, Floating, Powered, Conflict };
    State state = State::Unwired;
    Id positive_net = kInvalidId;
    Id negative_net = kInvalidId;
    double applied_v = 0.0;
    std::string detail;
};

PairVoltage evaluate_pair(
    const PortRef& positive, const PortRef& negative,
    const std::map<PortRef, Id, PortRefLess>& terminal_nets,
    const std::map<Id, const PoweredNetState*>& net_states, double tolerance) {
    PairVoltage out;
    const auto p = terminal_nets.find(positive);
    const auto n = terminal_nets.find(negative);
    if (p == terminal_nets.end() || n == terminal_nets.end()) {
        out.detail = "one or both terminals are not assigned to a net";
        return out;
    }
    out.positive_net = p->second;
    out.negative_net = n->second;
    if (out.positive_net == out.negative_net) {
        out.state = PairVoltage::State::Conflict;
        out.detail = "positive and negative terminals share one net";
        return out;
    }
    const auto ps = net_states.find(out.positive_net);
    const auto ns = net_states.find(out.negative_net);
    if (ps == net_states.end() || ns == net_states.end()) {
        out.detail = "terminal references an unknown net";
        return out;
    }
    if (ps->second->status == NetPowerStatus::Conflict ||
        ns->second->status == NetPowerStatus::Conflict) {
        out.state = PairVoltage::State::Conflict;
        out.detail = "source constraints conflict on the terminal domain";
        return out;
    }
    if (ps->second->status != NetPowerStatus::Powered ||
        ns->second->status != NetPowerStatus::Powered ||
        ps->second->domain_reference_net != ns->second->domain_reference_net) {
        out.state = PairVoltage::State::Floating;
        out.detail = "no enabled source spans the terminal nets";
        return out;
    }
    out.applied_v = ps->second->relative_potential_v -
                    ns->second->relative_potential_v;
    if (out.applied_v < -tolerance) {
        out.state = PairVoltage::State::Conflict;
        out.detail = "terminal polarity is reversed";
        return out;
    }
    if (out.applied_v <= tolerance) {
        out.state = PairVoltage::State::Floating;
        out.detail = "terminal voltage is effectively zero";
        return out;
    }
    out.state = PairVoltage::State::Powered;
    out.detail = "powered";
    return out;
}

double light_nominal_voltage(const AssemblyDocument& document,
                             const LightEmitter& emitter) {
    if (emitter.nominal_voltage > 0.0) return emitter.nominal_voltage;
    const ComponentInstance* instance = document.instance(emitter.instance);
    const ComponentDefinition* definition =
        instance ? document.definition(instance->definition_key) : nullptr;
    return definition && definition->light ? definition->light->nominal_voltage : 0.0;
}

const LightSpec* light_spec(const AssemblyDocument& document,
                            const LightEmitter& emitter) {
    const ComponentInstance* instance = document.instance(emitter.instance);
    const ComponentDefinition* definition =
        instance ? document.definition(instance->definition_key) : nullptr;
    return definition && definition->light ? &*definition->light : nullptr;
}

void voltage_state(double applied, double nominal, double fraction,
                   ComponentPowerStatus* status, std::string* detail) {
    if (nominal <= 0.0) {
        *status = ComponentPowerStatus::Powered;
        *detail = "powered; no nominal voltage recorded";
    } else if (applied < nominal * (1.0 - fraction)) {
        *status = ComponentPowerStatus::Undervoltage;
        *detail = "applied voltage is below nominal tolerance";
    } else if (applied > nominal * (1.0 + fraction)) {
        *status = ComponentPowerStatus::Overvoltage;
        *detail = "applied voltage is above nominal tolerance";
    } else {
        *status = ComponentPowerStatus::Powered;
        *detail = "powered";
    }
}

} // namespace

bool ElectricalRuntimeResult::valid() const {
    return std::none_of(diagnostics.begin(), diagnostics.end(), [](const auto& item) {
        return item.severity == ElectricalDiagnosticSeverity::Error;
    });
}

const PoweredNetState* ElectricalRuntimeResult::net(Id id) const {
    const auto it = std::lower_bound(nets.begin(), nets.end(), id,
                                     [](const auto& item, Id value) {
                                         return item.net < value;
                                     });
    return it != nets.end() && it->net == id ? &*it : nullptr;
}

const PoweredComponentState* ElectricalRuntimeResult::component(Id instance_id) const {
    const auto it = std::lower_bound(components.begin(), components.end(), instance_id,
                                     [](const auto& item, Id value) {
                                         return item.instance < value;
                                     });
    return it != components.end() && it->instance == instance_id ? &*it : nullptr;
}

const RuntimeLightState* ElectricalRuntimeResult::light(Id emitter_id) const {
    const auto it = std::lower_bound(lights.begin(), lights.end(), emitter_id,
                                     [](const auto& item, Id value) {
                                         return item.emitter < value;
                                     });
    return it != lights.end() && it->emitter == emitter_id ? &*it : nullptr;
}

bool default_required_pin(const ComponentDefinition&, const ElectricalPin& pin) {
    return is_positive(pin.role) || is_negative(pin.role);
}

std::optional<double> recorded_conductor_ampacity_a(const AssemblyDocument& document,
                                                     const Wire& wire) {
    std::string definition_key = wire.wire_definition;
    if (definition_key.empty()) {
        const RoutedPath* route = document.route(wire.route);
        if (route) definition_key = route->material_definition;
    }
    const ComponentDefinition* definition = document.definition(definition_key);
    if (!definition) return std::nullopt;
    for (const Attribute& attribute : definition->attributes) {
        const std::string key = normalized_attribute_key(attribute.key);
        if (key != "ampacity_a" && key != "conductor_ampacity_a" &&
            key != "max_current_a")
            continue;
        if (!attribute.has_number || !std::isfinite(attribute.number) ||
            attribute.number <= 0.0)
            continue;
        const std::string unit = normalized(attribute.unit);
        if (unit.empty() || unit == "A" || unit == "AMP" || unit == "AMPS")
            return attribute.number;
        if (unit == "MA") return attribute.number / 1000.0;
    }
    return std::nullopt;
}

ElectricalRuntimeResult evaluate_electrical_runtime(
    const AssemblyDocument& document, const ElectricalRuntimeOptions& options) {
    ElectricalRuntimeResult result;
    const double voltage_tolerance =
        std::max(options.source_constraint_tolerance_v, 1e-12);
    const double nominal_fraction =
        std::clamp(options.nominal_voltage_tolerance_fraction, 0.0, 1.0);
    const RequiredPinRule required_rule = options.required_pin
                                              ? options.required_pin
                                              : RequiredPinRule(default_required_pin);
    const ConductorAmpacityResolver ampacity_resolver =
        options.conductor_ampacity
            ? options.conductor_ampacity
            : ConductorAmpacityResolver(recorded_conductor_ampacity_a);

    std::vector<const ComponentInstance*> ordered_instances;
    ordered_instances.reserve(document.instances.size());
    for (const ComponentInstance& instance : document.instances)
        ordered_instances.push_back(&instance);
    std::sort(ordered_instances.begin(), ordered_instances.end(), [](const auto* a,
                                                                     const auto* b) {
        if (a->id != b->id) return a->id < b->id;
        return a->definition_key < b->definition_key;
    });
    std::map<Id, InstanceActivity> activities;
    for (const ComponentInstance* instance : ordered_instances) {
        InstanceActivity activity = instance_activity(document, instance->id);
        if (!activity.hierarchy_valid)
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "INSTANCE_HIERARCHY_INVALID",
                       "instance:" + std::to_string(instance->id), instance->id, {},
                       activity.detail);
        activities.emplace(instance->id, std::move(activity));
    }

    std::vector<const ElectricalNet*> ordered_nets;
    ordered_nets.reserve(document.nets.size());
    for (const ElectricalNet& net : document.nets) ordered_nets.push_back(&net);
    std::sort(ordered_nets.begin(), ordered_nets.end(), [](const auto* a, const auto* b) {
        if (a->id != b->id) return a->id < b->id;
        return a->name < b->name;
    });

    std::map<PortRef, Id, PortRefLess> terminal_nets;
    std::map<Id, const ElectricalNet*> net_by_id;
    for (const ElectricalNet* net : ordered_nets) {
        if (!net_by_id.emplace(net->id, net).second)
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "NET_ID_DUPLICATE", "net:" + std::to_string(net->id), net->id, {},
                       "electrical net ID is duplicated");
        std::vector<PortRef> terminals = net->terminals;
        std::sort(terminals.begin(), terminals.end(), PortRefLess{});
        for (const PortRef& terminal : terminals) {
            const PortDefinition* port = document.port(terminal);
            if (!port || port->kind != PortKind::Electrical)
                diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                           "NET_TERMINAL_INVALID", ref_path(terminal), net->id, terminal,
                           "net terminal is missing or is not electrical");
            auto [it, inserted] = terminal_nets.emplace(terminal, net->id);
            if (!inserted && it->second != net->id)
                diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                           "TERMINAL_MULTIPLE_NETS", ref_path(terminal), net->id, terminal,
                           "terminal belongs to more than one electrical net");
        }
    }

    struct PinView {
        PortRef ref;
        const ComponentDefinition* definition = nullptr;
        const ElectricalPin* pin = nullptr;
        const PortDefinition* port = nullptr;
        bool active = false;
    };
    std::vector<PinView> pins;
    for (const ComponentInstance* instance : ordered_instances) {
        const ComponentDefinition* definition = document.definition(instance->definition_key);
        if (!definition) continue;
        std::vector<const ElectricalPin*> ordered_pins;
        for (const ElectricalPin& pin : definition->pins) ordered_pins.push_back(&pin);
        std::sort(ordered_pins.begin(), ordered_pins.end(), [](const auto* a, const auto* b) {
            if (a->port_key != b->port_key) return a->port_key < b->port_key;
            return a->pin < b->pin;
        });
        for (const ElectricalPin* pin : ordered_pins) {
            PinView view;
            view.ref = {instance->id, pin->port_key};
            view.definition = definition;
            view.pin = pin;
            view.port = document.port(view.ref);
            view.active = activities[instance->id].enabled;
            pins.push_back(view);
            if (!view.port || view.port->kind != PortKind::Electrical)
                diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                           "PIN_PORT_INVALID", ref_path(view.ref), instance->id, view.ref,
                           "electrical pin does not resolve to an electrical 3D port");
            bool required = false;
            try {
                required = required_rule(*definition, *pin);
            } catch (...) {
                diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                           "REQUIRED_PIN_RULE_FAILED", ref_path(view.ref), instance->id,
                           view.ref, "required-pin callback threw an exception");
            }
            if (view.active && required && terminal_nets.find(view.ref) == terminal_nets.end())
                diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                           "REQUIRED_PIN_UNCONNECTED", ref_path(view.ref), instance->id,
                           view.ref, "required electrical pin is not assigned to a net");
        }
    }

    for (const ElectricalNet* net : ordered_nets) {
        bool positive = false, negative = false;
        std::set<std::string> positive_domains;
        for (const PinView& view : pins) {
            const auto membership = terminal_nets.find(view.ref);
            if (!view.active || membership == terminal_nets.end() ||
                membership->second != net->id)
                continue;
            positive = positive || is_positive(view.pin->role);
            negative = negative || is_negative(view.pin->role);
            if (is_positive(view.pin->role)) {
                const std::string domain = normalized(view.pin->signal);
                if (!domain.empty()) positive_domains.insert(domain);
            }
        }
        if (positive && negative)
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "POLARITY_SHORT", "net:" + std::to_string(net->id), net->id, {},
                       "positive/power and negative/ground pins share one net");
        if (positive_domains.size() > 1) {
            std::ostringstream domains;
            bool first = true;
            for (const std::string& domain : positive_domains) {
                if (!first) domains << ", ";
                domains << domain;
                first = false;
            }
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "POWER_DOMAIN_SHORT", "net:" + std::to_string(net->id), net->id,
                       {}, "distinct recorded power domains share one net: " + domains.str());
        }
    }

    std::vector<const Wire*> ordered_wires;
    for (const Wire& wire : document.wires) ordered_wires.push_back(&wire);
    std::sort(ordered_wires.begin(), ordered_wires.end(), [](const auto* a, const auto* b) {
        return a->id < b->id;
    });
    for (const Wire* wire : ordered_wires) {
        const PortDefinition* from = document.port(wire->from);
        const PortDefinition* to = document.port(wire->to);
        const std::string path = "wire:" + std::to_string(wire->id);
        if (!from || !to || from->kind != PortKind::Electrical ||
            to->kind != PortKind::Electrical) {
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "CONNECTOR_PORT_INVALID", path, wire->id, {},
                       "wire endpoint is missing or is not electrical");
            continue;
        }
        if (!from->interface_key.empty() && !to->interface_key.empty() &&
            normalized(from->interface_key) != normalized(to->interface_key))
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "CONNECTOR_INTERFACE_MISMATCH", path, wire->id, {},
                       "wire connects incompatible recorded connector interfaces");
        if (from->gender != PortGender::Neutral && from->gender == to->gender)
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "CONNECTOR_GENDER_MISMATCH", path, wire->id, {},
                       "wire connects equal non-neutral connector genders");
        const auto from_net = terminal_nets.find(wire->from);
        const auto to_net = terminal_nets.find(wire->to);
        if (from_net == terminal_nets.end() || to_net == terminal_nets.end() ||
            from_net->second != wire->net || to_net->second != wire->net)
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "WIRE_NET_MISMATCH", path, wire->id, {},
                       "wire endpoints are not both members of its recorded net");
    }

    struct SourceConstraint {
        Id id = kInvalidId;
        Id positive_net = kInvalidId;
        Id negative_net = kInvalidId;
        double voltage = 0.0;
        double max_current_a = 0.0;
    };
    std::vector<const PowerSource*> ordered_sources;
    for (const PowerSource& source : document.power_sources)
        ordered_sources.push_back(&source);
    std::sort(ordered_sources.begin(), ordered_sources.end(), [](const auto* a,
                                                                 const auto* b) {
        return a->id < b->id;
    });
    std::vector<SourceConstraint> constraints;
    for (const PowerSource* source : ordered_sources) {
        const std::string path = "source:" + std::to_string(source->id);
        const auto activity = activities.find(source->instance);
        if (!source->enabled || (activity != activities.end() && !activity->second.enabled))
            continue;
        if (activity == activities.end()) {
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "SOURCE_INSTANCE_MISSING", path, source->id, {},
                       "power source instance does not exist");
            continue;
        }
        const auto p = terminal_nets.find(source->positive);
        const auto n = terminal_nets.find(source->negative);
        if (p == terminal_nets.end() || n == terminal_nets.end()) {
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "SOURCE_UNWIRED", path, source->id, {},
                       "enabled source terminals must belong to nets");
            continue;
        }
        if (p->second == n->second) {
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "SOURCE_POLARITY_SHORT", path, source->id, {},
                       "source positive and negative terminals share one net");
            continue;
        }
        if (!std::isfinite(source->voltage) || source->voltage <= 0.0) {
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "SOURCE_VOLTAGE_INVALID", path, source->id, {},
                       "enabled source voltage must be finite and positive");
            continue;
        }
        const ElectricalPin* positive_pin = pin_for(document, source->positive);
        const ElectricalPin* negative_pin = pin_for(document, source->negative);
        if ((positive_pin && is_negative(positive_pin->role)) ||
            (negative_pin && is_positive(negative_pin->role)))
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "SOURCE_POLARITY_MISMATCH", path, source->id, {},
                       "source terminal roles disagree with recorded polarity");
        constraints.push_back({source->id, p->second, n->second, source->voltage,
                               source->max_current_a});
    }

    struct Edge {
        Id to = kInvalidId;
        double delta_v = 0.0;
        Id source = kInvalidId;
    };
    std::map<Id, std::vector<Edge>> graph;
    for (const auto& [net_id, net] : net_by_id) {
        (void)net;
        graph[net_id];
    }
    for (const SourceConstraint& source : constraints) {
        graph[source.positive_net].push_back(
            {source.negative_net, -source.voltage, source.id});
        graph[source.negative_net].push_back(
            {source.positive_net, source.voltage, source.id});
    }
    for (auto& [net, edges] : graph) {
        (void)net;
        std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) {
            if (a.to != b.to) return a.to < b.to;
            if (a.source != b.source) return a.source < b.source;
            return a.delta_v < b.delta_v;
        });
    }

    std::map<Id, double> potentials;
    std::map<Id, Id> domains;
    std::set<Id> completed;
    std::map<Id, bool> domain_conflict;
    std::map<Id, std::vector<Id>> domain_sources;
    for (const auto& [root, ignored] : graph) {
        (void)ignored;
        if (completed.contains(root)) continue;
        std::priority_queue<Id, std::vector<Id>, std::greater<Id>> queue;
        std::vector<Id> nodes;
        std::set<Id> sources;
        bool conflict = false;
        potentials[root] = 0.0;
        domains[root] = root;
        completed.insert(root);
        queue.push(root);
        while (!queue.empty()) {
            const Id current = queue.top();
            queue.pop();
            nodes.push_back(current);
            for (const Edge& edge : graph[current]) {
                sources.insert(edge.source);
                const double expected = potentials[current] + edge.delta_v;
                if (!completed.contains(edge.to)) {
                    completed.insert(edge.to);
                    domains[edge.to] = root;
                    potentials[edge.to] = expected;
                    queue.push(edge.to);
                } else if (domains[edge.to] == root &&
                           std::abs(potentials[edge.to] - expected) > voltage_tolerance) {
                    conflict = true;
                    diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                               "SOURCE_VOLTAGE_CONFLICT",
                               "source:" + std::to_string(edge.source), edge.source, {},
                               "enabled sources impose inconsistent voltage constraints");
                }
            }
        }
        domain_conflict[root] = conflict;
        domain_sources[root] = {sources.begin(), sources.end()};
    }

    result.nets.reserve(graph.size());
    for (const auto& [net_id, edges] : graph) {
        PoweredNetState state;
        state.net = net_id;
        state.relative_potential_v = potentials[net_id];
        state.domain_reference_net = domains[net_id];
        state.contributing_sources = domain_sources[state.domain_reference_net];
        if (domain_conflict[state.domain_reference_net])
            state.status = NetPowerStatus::Conflict;
        else if (!state.contributing_sources.empty())
            state.status = NetPowerStatus::Powered;
        else
            state.status = NetPowerStatus::Floating;
        result.nets.push_back(std::move(state));
    }
    std::map<Id, const PoweredNetState*> net_states;
    for (const PoweredNetState& state : result.nets) net_states[state.net] = &state;

    std::vector<const LightEmitter*> ordered_lights;
    for (const LightEmitter& light : document.lights) ordered_lights.push_back(&light);
    std::sort(ordered_lights.begin(), ordered_lights.end(), [](const auto* a, const auto* b) {
        return a->id < b->id;
    });
    result.lights.reserve(ordered_lights.size());
    std::map<Id, const LightEmitter*> emitter_by_id;
    for (const LightEmitter* emitter : ordered_lights) {
        emitter_by_id[emitter->id] = emitter;
        RuntimeLightState state;
        state.emitter = emitter->id;
        state.instance = emitter->instance;
        const auto activity = activities.find(emitter->instance);
        if (!emitter->enabled || activity == activities.end() || !activity->second.enabled) {
            state.state = LightPowerState::Off;
            state.detail = emitter->enabled ? "light component disabled" : "emitter disabled";
            result.lights.push_back(std::move(state));
            continue;
        }
        const PairVoltage pair = evaluate_pair(emitter->positive, emitter->negative,
                                               terminal_nets, net_states,
                                               voltage_tolerance);
        state.applied_voltage_v = pair.applied_v;
        const double nominal = light_nominal_voltage(document, *emitter);
        if (pair.state == PairVoltage::State::Unwired) {
            state.state = LightPowerState::Unwired;
            state.detail = pair.detail;
        } else if (pair.state == PairVoltage::State::Conflict) {
            state.state = LightPowerState::Conflict;
            state.detail = pair.detail;
        } else if (pair.state == PairVoltage::State::Floating) {
            state.state = LightPowerState::Off;
            state.detail = pair.detail;
        } else if (nominal <= 0.0) {
            state.state = LightPowerState::Conflict;
            state.detail = "no nominal light voltage is recorded";
        } else if (pair.applied_v < nominal * (1.0 - nominal_fraction)) {
            state.state = LightPowerState::Undervoltage;
            state.detail = "light voltage is below nominal tolerance";
        } else if (pair.applied_v > nominal * (1.0 + nominal_fraction)) {
            state.state = LightPowerState::Overvoltage;
            state.detail = "light voltage is above nominal tolerance";
        } else {
            state.state = LightPowerState::On;
            state.detail = "powered";
        }
        if (state.state == LightPowerState::Undervoltage)
            diagnostic(&result, ElectricalDiagnosticSeverity::Warning,
                       "LIGHT_UNDERVOLTAGE", "light:" + std::to_string(emitter->id),
                       emitter->id, {}, state.detail);
        else if (state.state == LightPowerState::Overvoltage)
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "LIGHT_OVERVOLTAGE", "light:" + std::to_string(emitter->id),
                       emitter->id, {}, state.detail);
        else if (state.state == LightPowerState::Conflict)
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "LIGHT_POWER_CONFLICT", "light:" + std::to_string(emitter->id),
                       emitter->id, {}, state.detail);
        result.lights.push_back(std::move(state));
    }

    result.components.reserve(ordered_instances.size());
    for (const ComponentInstance* instance : ordered_instances) {
        PoweredComponentState state;
        state.instance = instance->id;
        const InstanceActivity& activity = activities[instance->id];
        if (!activity.enabled) {
            state.status = ComponentPowerStatus::Disabled;
            state.detail = activity.hierarchy_valid ? "component disabled"
                                                    : activity.detail;
            result.components.push_back(std::move(state));
            continue;
        }
        const ComponentDefinition* definition = document.definition(instance->definition_key);
        if (!definition) {
            state.status = ComponentPowerStatus::Conflict;
            state.detail = "component definition is missing";
            result.components.push_back(std::move(state));
            continue;
        }
        std::vector<const ElectricalPin*> positives, negatives;
        for (const ElectricalPin& pin : definition->pins) {
            if (is_positive(pin.role)) positives.push_back(&pin);
            if (is_negative(pin.role)) negatives.push_back(&pin);
        }
        const auto pin_order = [](const auto* a, const auto* b) {
            if (a->port_key != b->port_key) return a->port_key < b->port_key;
            return a->pin < b->pin;
        };
        std::sort(positives.begin(), positives.end(), pin_order);
        std::sort(negatives.begin(), negatives.end(), pin_order);
        // An emitter may intentionally take power from a separate driver
        // instance. Prefer that canonical record over the physical light
        // definition ports so the component state and render-facing emitter
        // evaluate the same electrical pair (and the emitter voltage override).
        const auto emitter_it = std::find_if(
            ordered_lights.begin(), ordered_lights.end(), [&](const auto* emitter) {
                return emitter->instance == instance->id;
            });
        if (emitter_it != ordered_lights.end()) {
            state.positive = (*emitter_it)->positive;
            state.negative = (*emitter_it)->negative;
            state.nominal_voltage_v = light_nominal_voltage(document, **emitter_it);
        } else if (definition->light) {
            state.positive = {instance->id, definition->light->positive_port};
            state.negative = {instance->id, definition->light->negative_port};
            state.nominal_voltage_v = definition->light->nominal_voltage;
        } else if (!positives.empty() && !negatives.empty()) {
            state.positive = {instance->id, positives.front()->port_key};
            state.negative = {instance->id, negatives.front()->port_key};
        } else {
            if (!positives.empty() || !negatives.empty()) {
                state.status = ComponentPowerStatus::Unwired;
                state.detail = "component has only one recorded power polarity";
                result.components.push_back(std::move(state));
                continue;
            } else {
                state.status = ComponentPowerStatus::NotApplicable;
                state.detail = "component has no recorded power terminals";
                result.components.push_back(std::move(state));
                continue;
            }
        }

        const PairVoltage pair = evaluate_pair(state.positive, state.negative,
                                               terminal_nets, net_states,
                                               voltage_tolerance);
        state.applied_voltage_v = pair.applied_v;
        if (pair.state == PairVoltage::State::Unwired) {
            state.status = ComponentPowerStatus::Unwired;
            state.detail = pair.detail;
        } else if (pair.state == PairVoltage::State::Floating) {
            state.status = ComponentPowerStatus::Off;
            state.detail = pair.detail;
        } else if (pair.state == PairVoltage::State::Conflict) {
            state.status = ComponentPowerStatus::Conflict;
            state.detail = pair.detail;
        } else {
            voltage_state(pair.applied_v, state.nominal_voltage_v, nominal_fraction,
                          &state.status, &state.detail);
            const ElectricalPin* positive_pin = pin_for(document, state.positive);
            const ElectricalPin* negative_pin = pin_for(document, state.negative);
            for (const auto& [pin, ref] :
                 {std::pair{positive_pin, state.positive},
                  std::pair{negative_pin, state.negative}}) {
                if (pin && pin->max_voltage > 0.0 &&
                    pair.applied_v > pin->max_voltage + voltage_tolerance) {
                    state.status = ComponentPowerStatus::Overvoltage;
                    state.detail = "applied voltage exceeds a recorded pin maximum";
                    diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                               "PIN_VOLTAGE_EXCEEDED", ref_path(ref), instance->id, ref,
                               state.detail);
                }
            }
        }
        result.components.push_back(std::move(state));
    }

    // A renderer-facing light is enabled only when both its direct evaluation
    // and the physical component's powered record agree.
    for (RuntimeLightState& light : result.lights) {
        const PoweredComponentState* component_state = result.component(light.instance);
        if (light.state == LightPowerState::On && component_state &&
            component_state->status == ComponentPowerStatus::Powered) {
            light.emitting = true;
            const LightEmitter* emitter = emitter_by_id[light.emitter];
            const LightSpec* spec = light_spec(document, *emitter);
            if (spec) {
                light.luminous_flux_lm = spec->lumens * emitter->intensity_scale;
                if (spec->power_w > 0.0 && light.applied_voltage_v > voltage_tolerance)
                    light.current_a = spec->power_w / light.applied_voltage_v;
            }
        } else {
            light.emitting = false;
            light.current_a = 0.0;
            light.luminous_flux_lm = 0.0;
            if (light.state == LightPowerState::On) {
                light.state = LightPowerState::Off;
                light.detail = "physical light component is not powered";
            }
        }
    }

    std::map<Id, double> net_load_current;
    for (const RuntimeLightState& light : result.lights) {
        if (!light.emitting || light.current_a <= 0.0) continue;
        const LightEmitter* emitter = emitter_by_id[light.emitter];
        const auto p = terminal_nets.find(emitter->positive);
        const auto n = terminal_nets.find(emitter->negative);
        if (p != terminal_nets.end()) net_load_current[p->second] += light.current_a;
        if (n != terminal_nets.end()) net_load_current[n->second] += light.current_a;
    }

    for (const Wire* wire : ordered_wires) {
        const double demand = net_load_current[wire->net];
        if (demand <= 0.0) continue;
        std::optional<double> ampacity;
        try {
            ampacity = ampacity_resolver(document, *wire);
        } catch (...) {
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "AMPACITY_RESOLVER_FAILED", "wire:" + std::to_string(wire->id),
                       wire->id, {}, "conductor ampacity callback threw an exception");
            continue;
        }
        if (!ampacity || !std::isfinite(*ampacity) || *ampacity <= 0.0) {
            if (options.warn_unrated_loaded_conductors)
                diagnostic(&result, ElectricalDiagnosticSeverity::Warning,
                           "CONDUCTOR_AMPACITY_UNKNOWN",
                           "wire:" + std::to_string(wire->id), wire->id, {},
                           "loaded conductor has no recorded ampacity; no AWG rating was guessed");
        } else if (demand > *ampacity + 1e-12) {
            std::ostringstream message;
            message << "estimated full-net load " << demand
                    << " A exceeds recorded conductor ampacity " << *ampacity << " A";
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "CONDUCTOR_OVER_AMPACITY",
                       "wire:" + std::to_string(wire->id), wire->id, {}, message.str());
        }
    }

    for (const SourceConstraint& source : constraints) {
        if (source.max_current_a <= 0.0) continue;
        const double demand = net_load_current[source.positive_net];
        if (demand > source.max_current_a + 1e-12)
            diagnostic(&result, ElectricalDiagnosticSeverity::Error,
                       "SOURCE_OVER_CURRENT", "source:" + std::to_string(source.id),
                       source.id, {},
                       "estimated light load exceeds recorded source current rating");
    }

    std::sort(result.diagnostics.begin(), result.diagnostics.end(),
              [](const ElectricalDiagnostic& a, const ElectricalDiagnostic& b) {
        if (a.code != b.code) return a.code < b.code;
        if (a.record_id != b.record_id) return a.record_id < b.record_id;
        PortRefLess less;
        if (less(a.terminal, b.terminal)) return true;
        if (less(b.terminal, a.terminal)) return false;
        if (a.path != b.path) return a.path < b.path;
        return a.message < b.message;
    });
    return result;
}

const char* to_string(ElectricalDiagnosticSeverity value) {
    switch (value) {
        case ElectricalDiagnosticSeverity::Info: return "info";
        case ElectricalDiagnosticSeverity::Warning: return "warning";
        case ElectricalDiagnosticSeverity::Error: return "error";
    }
    return "unknown";
}

const char* to_string(NetPowerStatus value) {
    switch (value) {
        case NetPowerStatus::Floating: return "floating";
        case NetPowerStatus::Powered: return "powered";
        case NetPowerStatus::Conflict: return "conflict";
    }
    return "unknown";
}

const char* to_string(ComponentPowerStatus value) {
    switch (value) {
        case ComponentPowerStatus::NotApplicable: return "not_applicable";
        case ComponentPowerStatus::Disabled: return "disabled";
        case ComponentPowerStatus::Unwired: return "unwired";
        case ComponentPowerStatus::Off: return "off";
        case ComponentPowerStatus::Powered: return "powered";
        case ComponentPowerStatus::Undervoltage: return "undervoltage";
        case ComponentPowerStatus::Overvoltage: return "overvoltage";
        case ComponentPowerStatus::Conflict: return "conflict";
    }
    return "unknown";
}

} // namespace photon::rechner
