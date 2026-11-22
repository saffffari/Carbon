#include "document.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace photon::rechner {

namespace {

bool finite(double v) { return std::isfinite(v); }

bool finite(const glm::dvec3& v) {
    return finite(v.x) && finite(v.y) && finite(v.z);
}

bool valid_pose(const Pose& pose) {
    const double q2 = glm::dot(pose.orientation, pose.orientation);
    return finite(pose.origin) && finite(pose.orientation.w) && finite(pose.orientation.x) &&
           finite(pose.orientation.y) && finite(pose.orientation.z) && q2 > 1e-24;
}

std::string ref_key(const PortRef& ref) {
    return std::to_string(ref.instance) + "\x1f" + ref.port;
}

bool has_port_kind(const AssemblyDocument& doc, const PortRef& ref, PortKind kind) {
    const PortDefinition* p = doc.port(ref);
    return p && p->kind == kind;
}

bool net_has(const ElectricalNet& net, const PortRef& ref) {
    return std::find(net.terminals.begin(), net.terminals.end(), ref) != net.terminals.end();
}

} // namespace

bool ValidationResult::ok() const {
    return std::none_of(issues.begin(), issues.end(), [](const ValidationIssue& issue) {
        return issue.severity == IssueSeverity::Error;
    });
}

std::string ValidationResult::summary() const {
    int errors = 0, warnings = 0;
    for (const ValidationIssue& issue : issues) {
        if (issue.severity == IssueSeverity::Error) ++errors;
        else ++warnings;
    }
    std::ostringstream out;
    out << errors << " error(s), " << warnings << " warning(s)";
    if (!issues.empty())
        out << ": " << issues.front().code << " at " << issues.front().path << " — "
            << issues.front().message;
    return out.str();
}

bool AssemblyDocument::empty() const {
    return instances.empty() && mates.empty() && routes.empty() && wires.empty() &&
           joints.empty() && tension_cables.empty();
}

Id AssemblyDocument::take_id() {
    if (next_id == kInvalidId) next_id = 1;
    return next_id++;
}

ComponentDefinition* AssemblyDocument::definition(const std::string& key) {
    for (ComponentDefinition& d : definitions)
        if (d.key == key) return &d;
    return nullptr;
}

const ComponentDefinition* AssemblyDocument::definition(const std::string& key) const {
    for (const ComponentDefinition& d : definitions)
        if (d.key == key) return &d;
    return nullptr;
}

ComponentInstance* AssemblyDocument::instance(Id id) {
    for (ComponentInstance& item : instances)
        if (item.id == id) return &item;
    return nullptr;
}

const ComponentInstance* AssemblyDocument::instance(Id id) const {
    for (const ComponentInstance& item : instances)
        if (item.id == id) return &item;
    return nullptr;
}

const Collection* AssemblyDocument::collection(Id id) const {
    for (const Collection& item : collections)
        if (item.id == id) return &item;
    return nullptr;
}

const RoutedPath* AssemblyDocument::route(Id id) const {
    for (const RoutedPath& item : routes)
        if (item.id == id) return &item;
    return nullptr;
}

const ElectricalNet* AssemblyDocument::net(Id id) const {
    for (const ElectricalNet& item : nets)
        if (item.id == id) return &item;
    return nullptr;
}

const PortDefinition* AssemblyDocument::port(const PortRef& ref) const {
    const ComponentInstance* item = instance(ref.instance);
    if (!item) return nullptr;
    const ComponentDefinition* def = definition(item->definition_key);
    if (!def) return nullptr;
    for (const PortDefinition& port : def->ports)
        if (port.key == ref.port) return &port;
    return nullptr;
}

bool AssemblyDocument::world_pose(Id instance_id, Pose* out, std::string* err) const {
    std::vector<const ComponentInstance*> chain;
    std::unordered_set<Id> seen;
    Id current = instance_id;
    while (current != kInvalidId) {
        if (!seen.insert(current).second) {
            if (err) *err = "instance hierarchy contains a cycle at " + std::to_string(current);
            return false;
        }
        const ComponentInstance* item = instance(current);
        if (!item) {
            if (err) *err = "missing instance " + std::to_string(current);
            return false;
        }
        if (!valid_pose(item->pose)) {
            if (err) *err = "instance " + std::to_string(current) + " has an invalid pose";
            return false;
        }
        chain.push_back(item);
        current = item->parent_instance;
    }
    Pose result;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) result = compose(result, (*it)->pose);
    *out = result;
    return true;
}

bool AssemblyDocument::port_world_pose(const PortRef& ref, Pose* out, std::string* err) const {
    const PortDefinition* p = port(ref);
    if (!p) {
        if (err) *err = "missing port " + std::to_string(ref.instance) + ":" + ref.port;
        return false;
    }
    Pose instance_pose;
    if (!world_pose(ref.instance, &instance_pose, err)) return false;
    if (!valid_pose(p->local_pose)) {
        if (err) *err = "port has an invalid local pose";
        return false;
    }
    *out = compose(instance_pose, p->local_pose);
    return true;
}

ValidationResult AssemblyDocument::validate() const {
    ValidationResult result;
    auto issue = [&](IssueSeverity severity, const char* code, const std::string& path,
                     const std::string& message) {
        result.issues.push_back({severity, code, path, message});
    };
    auto error = [&](const char* code, const std::string& path, const std::string& message) {
        issue(IssueSeverity::Error, code, path, message);
    };
    auto warning = [&](const char* code, const std::string& path, const std::string& message) {
        issue(IssueSeverity::Warning, code, path, message);
    };

    std::unordered_set<std::string> definition_keys;
    for (std::size_t i = 0; i < definitions.size(); ++i) {
        const ComponentDefinition& d = definitions[i];
        const std::string path = "definitions[" + std::to_string(i) + "]";
        if (d.key.empty()) error("DEFINITION_KEY_EMPTY", path + ".key", "definition key is empty");
        else if (!definition_keys.insert(d.key).second)
            error("DEFINITION_KEY_DUPLICATE", path + ".key", "definition key is not unique");
        if (d.name.empty()) warning("DEFINITION_NAME_EMPTY", path + ".name", "display name is empty");
        if (d.purchasable && (d.supplier_part.supplier.empty() || d.supplier_part.sku.empty()))
            error("SUPPLIER_ID_MISSING", path + ".supplier_part",
                  "purchasable components require a supplier and SKU");
        if (!finite(d.mass_kg) || d.mass_kg < 0.0)
            error("MASS_INVALID", path + ".mass_kg", "mass must be finite and non-negative");

        std::unordered_set<std::string> port_keys;
        for (std::size_t j = 0; j < d.ports.size(); ++j) {
            const PortDefinition& p = d.ports[j];
            const std::string pp = path + ".ports[" + std::to_string(j) + "]";
            if (p.key.empty() || !port_keys.insert(p.key).second)
                error("PORT_KEY_INVALID", pp + ".key", "port key is empty or duplicated");
            if (!valid_pose(p.local_pose))
                error("POSE_INVALID", pp + ".local_pose", "port pose is non-finite or degenerate");
            if (!finite(p.diameter_mm) || p.diameter_mm < 0.0)
                error("PORT_DIAMETER_INVALID", pp + ".diameter_mm",
                      "diameter must be finite and non-negative");
        }
        for (std::size_t j = 0; j < d.pins.size(); ++j) {
            const ElectricalPin& pin = d.pins[j];
            const std::string pp = path + ".pins[" + std::to_string(j) + "]";
            const auto it = std::find_if(d.ports.begin(), d.ports.end(), [&](const auto& p) {
                return p.key == pin.port_key;
            });
            if (it == d.ports.end() || it->kind != PortKind::Electrical)
                error("PIN_PORT_INVALID", pp + ".port", "pin must reference an electrical 3D port");
            if (!finite(pin.max_voltage) || !finite(pin.max_current_a) || pin.max_voltage < 0.0 ||
                pin.max_current_a < 0.0)
                error("PIN_RATING_INVALID", pp, "pin ratings must be finite and non-negative");
        }
        if (d.light) {
            const auto port_kind = [&](const std::string& key) {
                const auto it = std::find_if(d.ports.begin(), d.ports.end(), [&](const auto& p) {
                    return p.key == key;
                });
                return it == d.ports.end() ? PortKind::Generic : it->kind;
            };
            if (port_kind(d.light->positive_port) != PortKind::Electrical ||
                port_kind(d.light->negative_port) != PortKind::Electrical)
                error("LIGHT_PORT_INVALID", path + ".light",
                      "light terminals must reference electrical ports");
            if (!finite(d.light->nominal_voltage) || d.light->nominal_voltage <= 0.0 ||
                !finite(d.light->power_w) || d.light->power_w < 0.0 ||
                !finite(d.light->lumens) || d.light->lumens < 0.0 || !finite(d.light->rgb))
                error("LIGHT_SPEC_INVALID", path + ".light",
                      "light electrical and photometric values must be finite");
        }
        for (std::size_t j = 0; j < d.attributes.size(); ++j)
            if (d.attributes[j].has_number && !finite(d.attributes[j].number))
                error("ATTRIBUTE_INVALID", path + ".attributes[" + std::to_string(j) + "]",
                      "numeric attribute is not finite");
        for (std::size_t j = 0; j < d.prices.size(); ++j) {
            const PriceSnapshot& p = d.prices[j];
            if (!finite(p.unit_price) || p.unit_price < 0.0 || !finite(p.minimum_quantity) ||
                p.minimum_quantity <= 0.0 || p.currency.empty())
                error("PRICE_INVALID", path + ".prices[" + std::to_string(j) + "]",
                      "price must be non-negative with currency and positive minimum quantity");
        }
    }

    std::unordered_map<Id, std::string> ids;
    auto add_id = [&](Id id, const std::string& path) {
        if (id == kInvalidId) {
            error("ID_ZERO", path, "record ID 0 is reserved");
            return;
        }
        auto [it, inserted] = ids.emplace(id, path);
        if (!inserted)
            error("ID_DUPLICATE", path, "ID is already used by " + it->second);
    };

    for (std::size_t i = 0; i < collections.size(); ++i)
        add_id(collections[i].id, "collections[" + std::to_string(i) + "].id");
    for (std::size_t i = 0; i < instances.size(); ++i)
        add_id(instances[i].id, "instances[" + std::to_string(i) + "].id");
    for (std::size_t i = 0; i < mates.size(); ++i)
        add_id(mates[i].id, "mates[" + std::to_string(i) + "].id");
    for (std::size_t i = 0; i < nets.size(); ++i)
        add_id(nets[i].id, "nets[" + std::to_string(i) + "].id");
    for (std::size_t i = 0; i < routes.size(); ++i)
        add_id(routes[i].id, "routes[" + std::to_string(i) + "].id");
    for (std::size_t i = 0; i < wires.size(); ++i)
        add_id(wires[i].id, "wires[" + std::to_string(i) + "].id");
    for (std::size_t i = 0; i < power_sources.size(); ++i)
        add_id(power_sources[i].id, "power_sources[" + std::to_string(i) + "].id");
    for (std::size_t i = 0; i < lights.size(); ++i)
        add_id(lights[i].id, "lights[" + std::to_string(i) + "].id");
    for (std::size_t i = 0; i < joints.size(); ++i)
        add_id(joints[i].id, "joints[" + std::to_string(i) + "].id");
    for (std::size_t i = 0; i < tension_cables.size(); ++i)
        add_id(tension_cables[i].id, "tension_cables[" + std::to_string(i) + "].id");
    for (std::size_t i = 0; i < procurement.size(); ++i)
        add_id(procurement[i].id, "procurement[" + std::to_string(i) + "].id");

    for (std::size_t i = 0; i < collections.size(); ++i) {
        const Collection& c = collections[i];
        if (c.parent != kInvalidId && !collection(c.parent))
            error("COLLECTION_PARENT_MISSING", "collections[" + std::to_string(i) + "].parent",
                  "parent collection does not exist");
        std::unordered_set<Id> seen;
        for (const Collection* cur = &c; cur && cur->parent != kInvalidId;
             cur = collection(cur->parent)) {
            if (!seen.insert(cur->id).second) {
                error("COLLECTION_CYCLE", "collections[" + std::to_string(i) + "]",
                      "collection hierarchy contains a cycle");
                break;
            }
        }
    }

    for (std::size_t i = 0; i < instances.size(); ++i) {
        const ComponentInstance& item = instances[i];
        const std::string path = "instances[" + std::to_string(i) + "]";
        if (!definition(item.definition_key))
            error("INSTANCE_DEFINITION_MISSING", path + ".definition_key",
                  "component definition does not exist");
        if (item.parent_instance != kInvalidId && !instance(item.parent_instance))
            error("INSTANCE_PARENT_MISSING", path + ".parent_instance", "parent instance is missing");
        if (item.collection != kInvalidId && !collection(item.collection))
            error("INSTANCE_COLLECTION_MISSING", path + ".collection", "collection is missing");
        if (!valid_pose(item.pose)) error("POSE_INVALID", path + ".pose", "instance pose is invalid");
        if (!finite(item.quantity) || item.quantity <= 0.0)
            error("QUANTITY_INVALID", path + ".quantity", "quantity must be finite and positive");
        if (!finite(item.cut_length_mm) || item.cut_length_mm < 0.0)
            error("CUT_LENGTH_INVALID", path + ".cut_length_mm",
                  "cut length must be finite and non-negative");
        if (item.hold.kind != HoldKind::Rigid) {
            const Hold& h = item.hold;
            if (!finite(h.origin) || !finite(h.axis) || glm::dot(h.axis, h.axis) <= 1e-24)
                error("HOLD_AXIS_INVALID", path + ".hold",
                      "a revolute or slider link needs a finite origin and a non-zero axis");
            if (!finite(h.position) || !finite(h.lower) || !finite(h.upper) ||
                (h.limited && h.lower > h.upper))
                error("HOLD_LIMIT_INVALID", path + ".hold",
                      "link position and limits must be finite and ordered");
            else if (h.limited && (h.position < h.lower - 1e-9 || h.position > h.upper + 1e-9))
                warning("HOLD_OUTSIDE_LIMIT", path + ".hold.position",
                        "the component sits outside its recorded limits");
        }
        Pose unused;
        std::string hierarchy_error;
        if (!world_pose(item.id, &unused, &hierarchy_error))
            error("INSTANCE_HIERARCHY_INVALID", path, hierarchy_error);
    }

    auto validate_port = [&](const PortRef& ref, const std::string& path,
                             std::optional<PortKind> kind = std::nullopt) {
        const PortDefinition* p = port(ref);
        if (!p) error("PORT_REF_MISSING", path, "instance port does not exist");
        else if (kind && p->kind != *kind)
            error("PORT_KIND_MISMATCH", path, "port has incompatible semantic kind");
    };

    for (std::size_t i = 0; i < mates.size(); ++i) {
        const Mate& mate = mates[i];
        const std::string path = "mates[" + std::to_string(i) + "]";
        validate_port(mate.a, path + ".a");
        validate_port(mate.b, path + ".b");
        if (mate.a == mate.b) error("MATE_SELF", path, "a mate cannot connect a port to itself");
        if (!finite(mate.offset_mm) || !finite(mate.angle_deg))
            error("MATE_VALUE_INVALID", path, "mate offset and angle must be finite");
    }

    std::unordered_map<std::string, Id> terminal_nets;
    for (std::size_t i = 0; i < nets.size(); ++i) {
        const ElectricalNet& item = nets[i];
        const std::string path = "nets[" + std::to_string(i) + "]";
        for (std::size_t j = 0; j < item.terminals.size(); ++j) {
            const PortRef& terminal = item.terminals[j];
            validate_port(terminal, path + ".terminals[" + std::to_string(j) + "]",
                          PortKind::Electrical);
            auto [it, inserted] = terminal_nets.emplace(ref_key(terminal), item.id);
            if (!inserted && it->second != item.id)
                error("TERMINAL_MULTIPLE_NETS", path + ".terminals[" + std::to_string(j) + "]",
                      "an electrical terminal may belong to only one net");
        }
    }

    for (std::size_t i = 0; i < routes.size(); ++i) {
        const RoutedPath& item = routes[i];
        const std::string path = "routes[" + std::to_string(i) + "]";
        if (item.host_instance != kInvalidId && !instance(item.host_instance))
            error("ROUTE_HOST_MISSING", path + ".host_instance", "route host instance is missing");
        if (item.points.size() < 2)
            error("ROUTE_TOO_SHORT", path + ".points", "a route requires at least two points");
        if (!item.material_definition.empty() && !definition(item.material_definition))
            error("ROUTE_MATERIAL_MISSING", path + ".material_definition",
                  "route stock definition does not exist");
        if (!finite(item.diameter_mm) || item.diameter_mm < 0.0 ||
            !finite(item.minimum_bend_radius_mm) || item.minimum_bend_radius_mm < 0.0 ||
            !finite(item.cut_allowance_mm) || item.cut_allowance_mm < 0.0)
            error("ROUTE_DIMENSION_INVALID", path, "route dimensions must be finite and non-negative");
        for (std::size_t j = 0; j < item.points.size(); ++j) {
            const RoutePoint& p = item.points[j];
            if (!finite(p.position) || !finite(p.bend_radius_mm) || p.bend_radius_mm < 0.0)
                error("ROUTE_POINT_INVALID", path + ".points[" + std::to_string(j) + "]",
                      "route point is non-finite or has a negative bend radius");
            if (j && item.orthogonal) {
                const glm::dvec3 delta = glm::abs(p.position - item.points[j - 1].position);
                const int changed = (delta.x > 1e-9) + (delta.y > 1e-9) + (delta.z > 1e-9);
                if (changed != 1)
                    error("ROUTE_NOT_ORTHOGONAL", path + ".points[" + std::to_string(j) + "]",
                          "orthogonal routes must change exactly one axis per segment");
            }
        }
    }

    for (std::size_t i = 0; i < wires.size(); ++i) {
        const Wire& item = wires[i];
        const std::string path = "wires[" + std::to_string(i) + "]";
        validate_port(item.from, path + ".from", PortKind::Electrical);
        validate_port(item.to, path + ".to", PortKind::Electrical);
        const ElectricalNet* n = net(item.net);
        if (!n) error("WIRE_NET_MISSING", path + ".net", "wire net does not exist");
        else if (!net_has(*n, item.from) || !net_has(*n, item.to))
            error("WIRE_TERMINAL_NOT_IN_NET", path,
                  "both wire endpoints must be terminals of its net");
        if (!route(item.route)) error("WIRE_ROUTE_MISSING", path + ".route", "wire route is missing");
        if (!item.wire_definition.empty() && !definition(item.wire_definition))
            error("WIRE_DEFINITION_MISSING", path + ".wire_definition",
                  "wire stock definition does not exist");
        if (!finite(item.slack_mm) || item.slack_mm < 0.0)
            error("WIRE_SLACK_INVALID", path + ".slack_mm", "wire slack must be non-negative");
    }

    for (std::size_t i = 0; i < power_sources.size(); ++i) {
        const PowerSource& item = power_sources[i];
        const std::string path = "power_sources[" + std::to_string(i) + "]";
        if (!instance(item.instance)) error("SOURCE_INSTANCE_MISSING", path + ".instance", "source instance is missing");
        validate_port(item.positive, path + ".positive", PortKind::Electrical);
        validate_port(item.negative, path + ".negative", PortKind::Electrical);
        if (!finite(item.voltage) || item.voltage <= 0.0 || !finite(item.max_current_a) ||
            item.max_current_a < 0.0)
            error("SOURCE_RATING_INVALID", path, "source ratings must be finite and non-negative");
    }

    for (std::size_t i = 0; i < lights.size(); ++i) {
        const LightEmitter& item = lights[i];
        const std::string path = "lights[" + std::to_string(i) + "]";
        const ComponentInstance* physical = instance(item.instance);
        if (!physical) error("LIGHT_INSTANCE_MISSING", path + ".instance", "light instance is missing");
        else {
            const ComponentDefinition* d = definition(physical->definition_key);
            if (!d || (!d->light && d->kind != ComponentKind::Light))
                warning("LIGHT_INSTANCE_UNTYPED", path + ".instance",
                        "emitter instance has no catalog light specification");
        }
        validate_port(item.positive, path + ".positive", PortKind::Electrical);
        validate_port(item.negative, path + ".negative", PortKind::Electrical);
        if (!finite(item.nominal_voltage) || item.nominal_voltage < 0.0 ||
            !finite(item.intensity_scale) || item.intensity_scale < 0.0)
            error("LIGHT_VALUE_INVALID", path, "light values must be finite and non-negative");
    }

    for (std::size_t i = 0; i < joints.size(); ++i) {
        const KinematicJoint& item = joints[i];
        const std::string path = "joints[" + std::to_string(i) + "]";
        if (!instance(item.parent_instance) || !instance(item.child_instance))
            error("JOINT_INSTANCE_MISSING", path, "joint instances must exist");
        if (item.parent_instance == item.child_instance)
            error("JOINT_SELF", path, "joint cannot connect an instance to itself");
        if (!item.parent_port.empty()) validate_port({item.parent_instance, item.parent_port}, path + ".parent_port");
        if (!item.child_port.empty()) validate_port({item.child_instance, item.child_port}, path + ".child_port");
        if (!finite(item.axis) || glm::dot(item.axis, item.axis) <= 1e-24)
            error("JOINT_AXIS_INVALID", path + ".axis", "joint axis must be finite and non-zero");
        if (!finite(item.position) || !finite(item.limit.lower) || !finite(item.limit.upper) ||
            (item.limit.enabled && item.limit.lower > item.limit.upper))
            error("JOINT_LIMIT_INVALID", path, "joint limits and position must be finite and ordered");
        if (item.limit.enabled &&
            (item.position < item.limit.lower - 1e-9 || item.position > item.limit.upper + 1e-9))
            warning("JOINT_OUTSIDE_LIMIT", path + ".position", "joint position is outside its recorded limits");
    }

    for (std::size_t i = 0; i < tension_cables.size(); ++i) {
        const TensionCable& item = tension_cables[i];
        const std::string path = "tension_cables[" + std::to_string(i) + "]";
        validate_port(item.start, path + ".start", PortKind::TensionAnchor);
        validate_port(item.finish, path + ".finish", PortKind::TensionAnchor);
        if (item.start == item.finish) error("CABLE_SELF", path, "cable anchors must differ");
        if (item.route != kInvalidId && !route(item.route))
            error("CABLE_ROUTE_MISSING", path + ".route", "cable route is missing");
        for (const auto& [key, field] :
             {std::pair{item.cable_definition, "cable_definition"},
              std::pair{item.start_hardware_definition, "start_hardware_definition"},
              std::pair{item.finish_hardware_definition, "finish_hardware_definition"}})
            if (!key.empty() && !definition(key))
                error("CABLE_DEFINITION_MISSING", path + "." + field,
                      "cable material or termination definition is missing");
        if (!finite(item.diameter_mm) || item.diameter_mm < 0.0 ||
            !finite(item.pretension_n) || item.pretension_n < 0.0 ||
            !finite(item.minimum_break_load_n) || item.minimum_break_load_n < 0.0 ||
            !finite(item.cut_allowance_mm) || item.cut_allowance_mm < 0.0)
            error("CABLE_VALUE_INVALID", path, "cable values must be finite and non-negative");
        if (item.structural && item.minimum_break_load_n <= 0.0)
            error("STRUCTURAL_CABLE_UNRATED", path + ".minimum_break_load_n",
                  "structural cables require a recorded break-load rating");
    }

    for (std::size_t i = 0; i < procurement.size(); ++i) {
        const ProcurementRecord& item = procurement[i];
        const std::string path = "procurement[" + std::to_string(i) + "]";
        if (!definition(item.definition_key))
            error("PROCUREMENT_DEFINITION_MISSING", path + ".definition_key",
                  "procurement record definition is missing");
        if (item.instance != kInvalidId && !instance(item.instance))
            error("PROCUREMENT_INSTANCE_MISSING", path + ".instance", "linked instance is missing");
        if (!finite(item.quantity) || item.quantity <= 0.0 || !finite(item.unit_price) ||
            item.unit_price < 0.0)
            error("PROCUREMENT_VALUE_INVALID", path, "quantity and price must be valid");
    }

    Id max_id = 0;
    for (const auto& [id, path] : ids) max_id = std::max(max_id, id);
    if (next_id == kInvalidId || next_id <= max_id)
        error("NEXT_ID_INVALID", "next_id", "next ID must be greater than every record ID");
    return result;
}

std::vector<LightEvaluation> AssemblyDocument::evaluate_lights() const {
    std::unordered_map<std::string, Id> terminal_nets;
    for (const ElectricalNet& n : nets)
        for (const PortRef& ref : n.terminals) terminal_nets[ref_key(ref)] = n.id;

    struct Supply { Id positive, negative; double voltage; };
    std::vector<Supply> supplies;
    for (const PowerSource& source : power_sources) {
        if (!source.enabled) continue;
        const auto p = terminal_nets.find(ref_key(source.positive));
        const auto n = terminal_nets.find(ref_key(source.negative));
        if (p != terminal_nets.end() && n != terminal_nets.end() && p->second != n->second)
            supplies.push_back({p->second, n->second, source.voltage});
    }

    std::vector<LightEvaluation> out;
    for (const LightEmitter& light : lights) {
        LightEvaluation state;
        state.emitter = light.id;
        if (!light.enabled) {
            state.state = LightPowerState::Off;
            state.detail = "emitter disabled";
            out.push_back(std::move(state));
            continue;
        }
        const auto p = terminal_nets.find(ref_key(light.positive));
        const auto n = terminal_nets.find(ref_key(light.negative));
        if (p == terminal_nets.end() || n == terminal_nets.end() || p->second == n->second) {
            state.state = LightPowerState::Unwired;
            state.detail = "terminals are not on distinct electrical nets";
            out.push_back(std::move(state));
            continue;
        }

        bool found = false, conflict = false;
        for (const Supply& supply : supplies) {
            double applied = 0.0;
            if (supply.positive == p->second && supply.negative == n->second)
                applied = supply.voltage;
            else if (supply.positive == n->second && supply.negative == p->second)
                applied = -supply.voltage;
            else
                continue;
            if (found && std::abs(state.applied_voltage - applied) > 1e-9) conflict = true;
            state.applied_voltage = applied;
            found = true;
        }
        if (conflict || (found && state.applied_voltage < 0.0)) {
            state.state = LightPowerState::Conflict;
            state.detail = conflict ? "conflicting supplies drive the light nets"
                                    : "light polarity is reversed";
            out.push_back(std::move(state));
            continue;
        }
        if (!found) {
            state.state = LightPowerState::Off;
            state.detail = "wired but no enabled source spans the nets";
            out.push_back(std::move(state));
            continue;
        }

        double nominal = light.nominal_voltage;
        if (nominal <= 0.0) {
            const ComponentInstance* item = instance(light.instance);
            const ComponentDefinition* def = item ? definition(item->definition_key) : nullptr;
            if (def && def->light) nominal = def->light->nominal_voltage;
        }
        if (nominal <= 0.0) {
            state.state = LightPowerState::Conflict;
            state.detail = "no nominal voltage is recorded";
        } else if (state.applied_voltage < nominal * 0.9) {
            state.state = LightPowerState::Undervoltage;
            state.detail = "source is below 90% of nominal voltage";
        } else if (state.applied_voltage > nominal * 1.1) {
            state.state = LightPowerState::Overvoltage;
            state.detail = "source exceeds 110% of nominal voltage";
        } else {
            state.state = LightPowerState::On;
            state.detail = "powered";
        }
        out.push_back(std::move(state));
    }
    return out;
}

double route_length_mm(const RoutedPath& route) {
    double length = 0.0;
    for (std::size_t i = 1; i < route.points.size(); ++i)
        length += glm::length(route.points[i].position - route.points[i - 1].position);
    return length;
}

double tension_cable_length_mm(const AssemblyDocument& doc, const TensionCable& cable,
                               std::string* err) {
    double length = 0.0;
    if (cable.route != kInvalidId) {
        const RoutedPath* path = doc.route(cable.route);
        if (!path) {
            if (err) *err = "cable route is missing";
            return -1.0;
        }
        length = route_length_mm(*path) + path->cut_allowance_mm;
    } else {
        Pose start, finish;
        if (!doc.port_world_pose(cable.start, &start, err) ||
            !doc.port_world_pose(cable.finish, &finish, err))
            return -1.0;
        length = glm::length(finish.origin - start.origin);
    }
    return length + cable.cut_allowance_mm;
}

const char* to_string(LightPowerState state) {
    switch (state) {
        case LightPowerState::Off: return "off";
        case LightPowerState::On: return "on";
        case LightPowerState::Unwired: return "unwired";
        case LightPowerState::Undervoltage: return "undervoltage";
        case LightPowerState::Overvoltage: return "overvoltage";
        case LightPowerState::Conflict: return "conflict";
    }
    return "unknown";
}

} // namespace photon::rechner
