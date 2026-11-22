#include "document.hpp"

#include "alu/jsonio.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <functional>
#include <set>

namespace photon::rechner {

using alu::JValue;

namespace {

struct ReadContext {
    bool ok = true;
    std::string detail;

    void fail(const std::string& path, const std::string& why) {
        if (!ok) return;
        ok = false;
        detail = path + ": " + why;
    }
};

JValue id_value(Id id) { return JValue::of(static_cast<double>(id)); }

Id read_id(const JValue& object, const char* key, ReadContext* ctx,
           const std::string& path, Id fallback = kInvalidId) {
    const JValue* value = object.get(key);
    if (!value) return fallback;
    if (value->kind != JValue::Kind::Number || !std::isfinite(value->number) ||
        value->number < 0.0 || std::floor(value->number) != value->number ||
        value->number > 9007199254740991.0) {
        ctx->fail(path + "." + key, "expected an exact non-negative integer ID");
        return fallback;
    }
    return static_cast<Id>(value->number);
}

JValue vec3_value(const glm::dvec3& value) {
    JValue out = JValue::make_array();
    out.push(JValue::of(value.x));
    out.push(JValue::of(value.y));
    out.push(JValue::of(value.z));
    return out;
}

bool read_vec3(const JValue& object, const char* key, glm::dvec3* out,
               ReadContext* ctx, const std::string& path) {
    const JValue* value = object.get(key);
    if (!value || !value->is_array() || value->array.size() != 3) {
        ctx->fail(path + "." + key, "expected a three-number array");
        return false;
    }
    for (const JValue& element : value->array) {
        if (element.kind != JValue::Kind::Number || !std::isfinite(element.number)) {
            ctx->fail(path + "." + key, "vector contains a non-finite value");
            return false;
        }
    }
    *out = {value->array[0].number, value->array[1].number, value->array[2].number};
    return true;
}

JValue pose_value(const Pose& pose) {
    JValue out = JValue::make_object();
    out.set("origin", vec3_value(pose.origin));
    JValue q = JValue::make_array();
    q.push(JValue::of(pose.orientation.w));
    q.push(JValue::of(pose.orientation.x));
    q.push(JValue::of(pose.orientation.y));
    q.push(JValue::of(pose.orientation.z));
    out.set("orientation_wxyz", std::move(q));
    return out;
}

bool read_pose(const JValue& object, const char* key, Pose* out, ReadContext* ctx,
               const std::string& path) {
    const JValue* value = object.get(key);
    if (!value || !value->is_object()) {
        ctx->fail(path + "." + key, "expected a pose object");
        return false;
    }
    read_vec3(*value, "origin", &out->origin, ctx, path + "." + key);
    const JValue* q = value->get("orientation_wxyz");
    if (!q || !q->is_array() || q->array.size() != 4) {
        ctx->fail(path + "." + key + ".orientation_wxyz", "expected four numbers");
        return false;
    }
    for (const JValue& element : q->array) {
        if (element.kind != JValue::Kind::Number || !std::isfinite(element.number)) {
            ctx->fail(path + "." + key + ".orientation_wxyz", "quaternion is non-finite");
            return false;
        }
    }
    out->orientation = {q->array[0].number, q->array[1].number, q->array[2].number,
                        q->array[3].number};
    const double len = glm::length(out->orientation);
    if (!(len > 1e-12)) {
        ctx->fail(path + "." + key + ".orientation_wxyz", "quaternion is degenerate");
        return false;
    }
    out->orientation /= len;
    return true;
}

JValue strings_value(const std::vector<std::string>& values) {
    JValue out = JValue::make_array();
    for (const std::string& value : values) out.push(JValue::of(value));
    return out;
}

void read_strings(const JValue& object, const char* key, std::vector<std::string>* out,
                  ReadContext* ctx, const std::string& path) {
    const JValue* values = object.get(key);
    if (!values) return;
    if (!values->is_array()) {
        ctx->fail(path + "." + key, "expected a string array");
        return;
    }
    for (const JValue& value : values->array) {
        if (value.kind != JValue::Kind::String) {
            ctx->fail(path + "." + key, "array contains a non-string value");
            return;
        }
        out->push_back(value.string);
    }
}

JValue attribute_value(const Attribute& attribute) {
    JValue out = JValue::make_object();
    out.set("key", JValue::of(attribute.key));
    out.set("label", JValue::of(attribute.label));
    out.set("text", JValue::of(attribute.text));
    out.set("number", JValue::of(attribute.number));
    out.set("unit", JValue::of(attribute.unit));
    out.set("has_number", JValue::of(attribute.has_number));
    return out;
}

Attribute read_attribute(const JValue& value, ReadContext* ctx, const std::string& path) {
    Attribute out;
    if (!value.is_object()) {
        ctx->fail(path, "expected an attribute object");
        return out;
    }
    out.key = value.str("key");
    out.label = value.str("label");
    out.text = value.str("text");
    out.number = value.num("number");
    out.unit = value.str("unit");
    out.has_number = value.flag("has_number");
    return out;
}

JValue attributes_value(const std::vector<Attribute>& attributes) {
    JValue out = JValue::make_array();
    for (const Attribute& attribute : attributes) out.push(attribute_value(attribute));
    return out;
}

void read_attributes(const JValue& object, const char* key, std::vector<Attribute>* out,
                     ReadContext* ctx, const std::string& path) {
    const JValue* values = object.get(key);
    if (!values) return;
    if (!values->is_array()) {
        ctx->fail(path + "." + key, "expected an attribute array");
        return;
    }
    for (std::size_t i = 0; i < values->array.size(); ++i)
        out->push_back(read_attribute(values->array[i], ctx,
                                      path + "." + key + "[" + std::to_string(i) + "]"));
}

JValue port_ref_value(const PortRef& ref) {
    JValue out = JValue::make_object();
    out.set("instance", id_value(ref.instance));
    out.set("port", JValue::of(ref.port));
    return out;
}

PortRef read_port_ref(const JValue& object, const char* key, ReadContext* ctx,
                      const std::string& path) {
    PortRef out;
    const JValue* value = object.get(key);
    if (!value || !value->is_object()) {
        ctx->fail(path + "." + key, "expected a port reference object");
        return out;
    }
    out.instance = read_id(*value, "instance", ctx, path + "." + key);
    out.port = value->str("port");
    return out;
}

template <typename Enum, typename Parse>
Enum read_enum(const JValue& object, const char* key, Enum fallback, Parse parse,
               ReadContext* ctx, const std::string& path) {
    const std::string text = object.str(key);
    Enum out = fallback;
    if (text.empty() || !parse(text, &out))
        ctx->fail(path + "." + key, "unknown or missing enum value '" + text + "'");
    return out;
}

JValue supplier_value(const SupplierPart& part) {
    JValue out = JValue::make_object();
    out.set("supplier", JValue::of(part.supplier));
    out.set("sku", JValue::of(part.sku));
    out.set("manufacturer", JValue::of(part.manufacturer));
    out.set("manufacturer_part_no", JValue::of(part.manufacturer_part_no));
    out.set("product_url", JValue::of(part.product_url));
    out.set("cad_url", JValue::of(part.cad_url));
    out.set("catalog_revision", JValue::of(part.catalog_revision));
    out.set("provenance", JValue::of(part.provenance));
    out.set("last_verified_utc", JValue::of(part.last_verified_utc));
    out.set("verified", JValue::of(part.verified));
    return out;
}

SupplierPart read_supplier(const JValue& object, ReadContext* ctx, const std::string& path) {
    SupplierPart out;
    const JValue* value = object.get("supplier_part");
    if (!value) return out;
    if (!value->is_object()) {
        ctx->fail(path + ".supplier_part", "expected an object");
        return out;
    }
    out.supplier = value->str("supplier");
    out.sku = value->str("sku");
    out.manufacturer = value->str("manufacturer");
    out.manufacturer_part_no = value->str("manufacturer_part_no");
    out.product_url = value->str("product_url");
    out.cad_url = value->str("cad_url");
    out.catalog_revision = value->str("catalog_revision");
    out.provenance = value->str("provenance");
    out.last_verified_utc = value->str("last_verified_utc");
    out.verified = value->flag("verified");
    return out;
}

JValue geometry_value(const GeometryAsset& geometry) {
    JValue out = JValue::make_object();
    out.set("uri", JValue::of(geometry.uri));
    out.set("format", JValue::of(geometry.format));
    out.set("sha256", JValue::of(geometry.sha256));
    out.set("exact_cad", JValue::of(geometry.exact_cad));
    return out;
}

GeometryAsset read_geometry(const JValue& object, ReadContext* ctx,
                            const std::string& path) {
    GeometryAsset out;
    const JValue* value = object.get("geometry");
    if (!value) return out;
    if (!value->is_object()) {
        ctx->fail(path + ".geometry", "expected an object");
        return out;
    }
    out.uri = value->str("uri");
    out.format = value->str("format");
    out.sha256 = value->str("sha256");
    out.exact_cad = value->flag("exact_cad");
    return out;
}

JValue price_value(const PriceSnapshot& price) {
    JValue out = JValue::make_object();
    out.set("supplier", JValue::of(price.supplier));
    out.set("sku", JValue::of(price.sku));
    out.set("unit_price", JValue::of(price.unit_price));
    out.set("currency", JValue::of(price.currency));
    out.set("minimum_quantity", JValue::of(price.minimum_quantity));
    out.set("availability", JValue::of(price.availability));
    out.set("captured_at_utc", JValue::of(price.captured_at_utc));
    out.set("source_url", JValue::of(price.source_url));
    return out;
}

PriceSnapshot read_price(const JValue& value, ReadContext* ctx, const std::string& path) {
    PriceSnapshot out;
    if (!value.is_object()) {
        ctx->fail(path, "expected a price object");
        return out;
    }
    out.supplier = value.str("supplier");
    out.sku = value.str("sku");
    out.unit_price = value.num("unit_price");
    out.currency = value.str("currency");
    out.minimum_quantity = value.num("minimum_quantity", 1.0);
    out.availability = value.str("availability");
    out.captured_at_utc = value.str("captured_at_utc");
    out.source_url = value.str("source_url");
    return out;
}

JValue definition_value(const ComponentDefinition& definition) {
    JValue out = JValue::make_object();
    out.set("key", JValue::of(definition.key));
    out.set("name", JValue::of(definition.name));
    out.set("kind", JValue::of(to_string(definition.kind)));
    out.set("category_path", strings_value(definition.category_path));
    out.set("tags", strings_value(definition.tags));
    out.set("supplier_part", supplier_value(definition.supplier_part));
    out.set("geometry", geometry_value(definition.geometry));
    out.set("attributes", attributes_value(definition.attributes));

    JValue ports = JValue::make_array();
    for (const PortDefinition& port : definition.ports) {
        JValue p = JValue::make_object();
        p.set("key", JValue::of(port.key));
        p.set("label", JValue::of(port.label));
        p.set("kind", JValue::of(to_string(port.kind)));
        p.set("local_pose", pose_value(port.local_pose));
        p.set("interface_key", JValue::of(port.interface_key));
        p.set("gender", JValue::of(to_string(port.gender)));
        p.set("thread", JValue::of(port.thread));
        p.set("diameter_mm", JValue::of(port.diameter_mm));
        ports.push(std::move(p));
    }
    out.set("ports", std::move(ports));

    JValue pins = JValue::make_array();
    for (const ElectricalPin& pin : definition.pins) {
        JValue p = JValue::make_object();
        p.set("port", JValue::of(pin.port_key));
        p.set("pin", JValue::of(pin.pin));
        p.set("label", JValue::of(pin.label));
        p.set("signal", JValue::of(pin.signal));
        p.set("role", JValue::of(to_string(pin.role)));
        p.set("max_voltage", JValue::of(pin.max_voltage));
        p.set("max_current_a", JValue::of(pin.max_current_a));
        p.set("direction", JValue::of(to_string(pin.direction)));
        p.set("aliases", strings_value(pin.aliases));
        p.set("capabilities", strings_value(pin.capabilities));
        p.set("logic_voltage", JValue::of(pin.logic_voltage));
        p.set("required", JValue::of(pin.required));
        p.set("five_volt_tolerant", JValue::of(pin.five_volt_tolerant));
        pins.push(std::move(p));
    }
    out.set("pins", std::move(pins));

    JValue materials = JValue::make_object();
    materials.set("default_preset", JValue::of(definition.materials.default_preset));
    JValue overrides = JValue::make_array();
    for (const SolidMaterialOverride& rule : definition.materials.solid_overrides) {
        JValue r = JValue::make_object();
        r.set("source_solid", JValue::of(static_cast<double>(rule.source_solid)));
        r.set("preset", JValue::of(rule.preset));
        overrides.push(std::move(r));
    }
    materials.set("solid_overrides", std::move(overrides));
    out.set("materials", std::move(materials));

    if (definition.light) {
        JValue light = JValue::make_object();
        light.set("positive_port", JValue::of(definition.light->positive_port));
        light.set("negative_port", JValue::of(definition.light->negative_port));
        light.set("nominal_voltage", JValue::of(definition.light->nominal_voltage));
        light.set("power_w", JValue::of(definition.light->power_w));
        light.set("lumens", JValue::of(definition.light->lumens));
        light.set("color_temperature_k", JValue::of(definition.light->color_temperature_k));
        light.set("rgb", vec3_value(definition.light->rgb));
        out.set("light", std::move(light));
    }
    out.set("purchase_unit", JValue::of(to_string(definition.purchase_unit)));
    out.set("mass_kg", JValue::of(definition.mass_kg));
    out.set("purchasable", JValue::of(definition.purchasable));
    JValue prices = JValue::make_array();
    for (const PriceSnapshot& price : definition.prices) prices.push(price_value(price));
    out.set("prices", std::move(prices));
    return out;
}

ComponentDefinition read_definition(const JValue& value, ReadContext* ctx,
                                    const std::string& path) {
    ComponentDefinition out;
    if (!value.is_object()) {
        ctx->fail(path, "expected a component definition object");
        return out;
    }
    out.key = value.str("key");
    out.name = value.str("name");
    out.kind = read_enum(value, "kind", ComponentKind::Purchased, parse_component_kind,
                         ctx, path);
    read_strings(value, "category_path", &out.category_path, ctx, path);
    read_strings(value, "tags", &out.tags, ctx, path);
    out.supplier_part = read_supplier(value, ctx, path);
    out.geometry = read_geometry(value, ctx, path);
    read_attributes(value, "attributes", &out.attributes, ctx, path);
    if (const JValue* ports = value.get("ports")) {
        if (!ports->is_array()) ctx->fail(path + ".ports", "expected an array");
        else for (std::size_t i = 0; i < ports->array.size(); ++i) {
            const JValue& p = ports->array[i];
            const std::string pp = path + ".ports[" + std::to_string(i) + "]";
            if (!p.is_object()) { ctx->fail(pp, "expected an object"); break; }
            PortDefinition port;
            port.key = p.str("key");
            port.label = p.str("label");
            port.kind = read_enum(p, "kind", PortKind::Generic, parse_port_kind, ctx, pp);
            read_pose(p, "local_pose", &port.local_pose, ctx, pp);
            port.interface_key = p.str("interface_key");
            port.gender = read_enum(p, "gender", PortGender::Neutral, parse_port_gender,
                                    ctx, pp);
            port.thread = p.str("thread");
            port.diameter_mm = p.num("diameter_mm");
            out.ports.push_back(std::move(port));
        }
    }
    if (const JValue* pins = value.get("pins")) {
        if (!pins->is_array()) ctx->fail(path + ".pins", "expected an array");
        else for (std::size_t i = 0; i < pins->array.size(); ++i) {
            const JValue& p = pins->array[i];
            const std::string pp = path + ".pins[" + std::to_string(i) + "]";
            if (!p.is_object()) { ctx->fail(pp, "expected an object"); break; }
            ElectricalPin pin;
            pin.port_key = p.str("port");
            pin.pin = p.str("pin");
            pin.label = p.str("label");
            pin.signal = p.str("signal");
            pin.role = read_enum(p, "role", ElectricalRole::Passive,
                                 parse_electrical_role, ctx, pp);
            pin.max_voltage = p.num("max_voltage");
            pin.max_current_a = p.num("max_current_a");
            pin.direction = read_enum(p, "direction", PinDirection::Passive, parse_pin_direction, ctx, pp);
            read_strings(p, "aliases", &pin.aliases, ctx, pp);
            read_strings(p, "capabilities", &pin.capabilities, ctx, pp);
            pin.logic_voltage = p.num("logic_voltage");
            pin.required = p.flag("required");
            pin.five_volt_tolerant = p.flag("five_volt_tolerant");
            out.pins.push_back(std::move(pin));
        }
    }
    if (const JValue* materials = value.get("materials")) {
        if (!materials->is_object()) ctx->fail(path + ".materials", "expected an object");
        else {
            out.materials.default_preset = materials->str("default_preset");
            if (const JValue* overrides = materials->get("solid_overrides")) {
                if (!overrides->is_array()) ctx->fail(path + ".materials.solid_overrides", "expected an array");
                else for (const JValue& r : overrides->array) {
                    SolidMaterialOverride rule;
                    rule.source_solid = static_cast<std::uint32_t>(r.num("source_solid"));
                    rule.preset = r.str("preset");
                    out.materials.solid_overrides.push_back(std::move(rule));
                }
            }
        }
    }
        if (const JValue* light = value.get("light")) {
        if (!light->is_object()) ctx->fail(path + ".light", "expected an object");
        else {
            LightSpec spec;
            spec.positive_port = light->str("positive_port");
            spec.negative_port = light->str("negative_port");
            spec.nominal_voltage = light->num("nominal_voltage");
            spec.power_w = light->num("power_w");
            spec.lumens = light->num("lumens");
            spec.color_temperature_k = light->num("color_temperature_k");
            read_vec3(*light, "rgb", &spec.rgb, ctx, path + ".light");
            out.light = std::move(spec);
        }
    }
    out.purchase_unit = read_enum(value, "purchase_unit", PurchaseUnit::Each,
                                  parse_purchase_unit, ctx, path);
    out.mass_kg = value.num("mass_kg");
    out.purchasable = value.flag("purchasable", true);
    if (const JValue* prices = value.get("prices")) {
        if (!prices->is_array()) ctx->fail(path + ".prices", "expected an array");
        else for (std::size_t i = 0; i < prices->array.size(); ++i)
            out.prices.push_back(read_price(prices->array[i], ctx,
                                            path + ".prices[" + std::to_string(i) + "]"));
    }
    return out;
}

template <typename Record, typename Write>
JValue record_array(const std::vector<Record>& records, Write write) {
    JValue out = JValue::make_array();
    for (const Record& record : records) out.push(write(record));
    return out;
}

} // namespace

bool AssemblyDocument::save(const std::string& path, std::string* err) const {
    const ValidationResult valid = validate();
    if (!valid.ok()) {
        if (err) *err = "document validation failed: " + valid.summary();
        return false;
    }

    return alu::json_save_file(path, to_json(), err);
}

JValue AssemblyDocument::to_json() const {
    JValue root = JValue::make_object();
    root.set("schema", JValue::of(kSchema));
    root.set("units", JValue::of("mm"));
    root.set("next_id", id_value(next_id));
    root.set("name", JValue::of(name));
    root.set("source_uri", JValue::of(source_uri));
    root.set("catalog_revision", JValue::of(catalog_revision));
    root.set("definitions", record_array(definitions, definition_value));

    root.set("collections", record_array(collections, [](const Collection& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("parent", id_value(item.parent));
        out.set("name", JValue::of(item.name));
        out.set("semantic_role", JValue::of(item.semantic_role));
        out.set("visible", JValue::of(item.visible));
        out.set("locked", JValue::of(item.locked));
        return out;
    }));
    root.set("instances", record_array(instances, [](const ComponentInstance& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("definition_key", JValue::of(item.definition_key));
        out.set("parent_instance", id_value(item.parent_instance));
        out.set("collection", id_value(item.collection));
        out.set("pose", pose_value(item.pose));
        out.set("name", JValue::of(item.name));
        out.set("configuration", attributes_value(item.configuration));
        out.set("quantity", JValue::of(item.quantity));
        out.set("cut_length_mm", JValue::of(item.cut_length_mm));
        out.set("enabled", JValue::of(item.enabled));
        out.set("include_in_bom", JValue::of(item.include_in_bom));
        // Rigid is the default and has no parameters: older documents stay
        // byte-identical, and a file only grows where something can move.
        if (item.hold.kind != HoldKind::Rigid) {
            JValue hold = JValue::make_object();
            hold.set("kind", JValue::of(to_string(item.hold.kind)));
            hold.set("origin", vec3_value(item.hold.origin));
            hold.set("axis", vec3_value(item.hold.axis));
            hold.set("position", JValue::of(item.hold.position));
            hold.set("limited", JValue::of(item.hold.limited));
            hold.set("lower", JValue::of(item.hold.lower));
            hold.set("upper", JValue::of(item.hold.upper));
            out.set("hold", std::move(hold));
        }
        return out;
    }));
    root.set("mates", record_array(mates, [](const Mate& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("name", JValue::of(item.name));
        out.set("kind", JValue::of(to_string(item.kind)));
        out.set("a", port_ref_value(item.a));
        out.set("b", port_ref_value(item.b));
        out.set("offset_mm", JValue::of(item.offset_mm));
        out.set("angle_deg", JValue::of(item.angle_deg));
        out.set("flip", JValue::of(item.flip));
        out.set("seated", JValue::of(item.seated));
        return out;
    }));
    root.set("nets", record_array(nets, [](const ElectricalNet& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("name", JValue::of(item.name));
        out.set("signal", JValue::of(item.signal));
        out.set("color", JValue::of(item.color));
        JValue terminals = JValue::make_array();
        for (const PortRef& ref : item.terminals) terminals.push(port_ref_value(ref));
        out.set("terminals", std::move(terminals));
        return out;
    }));
    root.set("routes", record_array(routes, [](const RoutedPath& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("host_instance", id_value(item.host_instance));
        out.set("name", JValue::of(item.name));
        out.set("kind", JValue::of(to_string(item.kind)));
        JValue points = JValue::make_array();
        for (const RoutePoint& point : item.points) {
            JValue p = JValue::make_object();
            p.set("position", vec3_value(point.position));
            p.set("bend_radius_mm", JValue::of(point.bend_radius_mm));
            p.set("locked", JValue::of(point.locked));
            points.push(std::move(p));
        }
        out.set("points", std::move(points));
        out.set("material_definition", JValue::of(item.material_definition));
        out.set("color", JValue::of(item.color));
        out.set("diameter_mm", JValue::of(item.diameter_mm));
        out.set("minimum_bend_radius_mm", JValue::of(item.minimum_bend_radius_mm));
        out.set("cut_allowance_mm", JValue::of(item.cut_allowance_mm));
        out.set("orthogonal", JValue::of(item.orthogonal));
        return out;
    }));
    root.set("wires", record_array(wires, [](const Wire& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("name", JValue::of(item.name));
        out.set("net", id_value(item.net));
        out.set("from", port_ref_value(item.from));
        out.set("to", port_ref_value(item.to));
        out.set("route", id_value(item.route));
        out.set("wire_definition", JValue::of(item.wire_definition));
        out.set("gauge", JValue::of(item.gauge));
        out.set("color", JValue::of(item.color));
        out.set("slack_mm", JValue::of(item.slack_mm));
        return out;
    }));
    root.set("power_sources", record_array(power_sources, [](const PowerSource& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("instance", id_value(item.instance));
        out.set("positive", port_ref_value(item.positive));
        out.set("negative", port_ref_value(item.negative));
        out.set("voltage", JValue::of(item.voltage));
        out.set("max_current_a", JValue::of(item.max_current_a));
        out.set("enabled", JValue::of(item.enabled));
        return out;
    }));
    root.set("lights", record_array(lights, [](const LightEmitter& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("instance", id_value(item.instance));
        out.set("positive", port_ref_value(item.positive));
        out.set("negative", port_ref_value(item.negative));
        out.set("nominal_voltage", JValue::of(item.nominal_voltage));
        out.set("intensity_scale", JValue::of(item.intensity_scale));
        out.set("enabled", JValue::of(item.enabled));
        return out;
    }));
    root.set("joints", record_array(joints, [](const KinematicJoint& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("name", JValue::of(item.name));
        out.set("kind", JValue::of(to_string(item.kind)));
        out.set("parent_instance", id_value(item.parent_instance));
        out.set("child_instance", id_value(item.child_instance));
        out.set("parent_port", JValue::of(item.parent_port));
        out.set("child_port", JValue::of(item.child_port));
        out.set("axis", vec3_value(item.axis));
        JValue limit = JValue::make_object();
        limit.set("enabled", JValue::of(item.limit.enabled));
        limit.set("lower", JValue::of(item.limit.lower));
        limit.set("upper", JValue::of(item.limit.upper));
        out.set("limit", std::move(limit));
        out.set("position", JValue::of(item.position));
        out.set("enabled", JValue::of(item.enabled));
        return out;
    }));
    root.set("tension_cables", record_array(tension_cables, [](const TensionCable& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("name", JValue::of(item.name));
        out.set("start", port_ref_value(item.start));
        out.set("finish", port_ref_value(item.finish));
        out.set("route", id_value(item.route));
        out.set("cable_definition", JValue::of(item.cable_definition));
        out.set("start_hardware_definition", JValue::of(item.start_hardware_definition));
        out.set("finish_hardware_definition", JValue::of(item.finish_hardware_definition));
        out.set("diameter_mm", JValue::of(item.diameter_mm));
        out.set("pretension_n", JValue::of(item.pretension_n));
        out.set("minimum_break_load_n", JValue::of(item.minimum_break_load_n));
        out.set("cut_allowance_mm", JValue::of(item.cut_allowance_mm));
        out.set("structural", JValue::of(item.structural));
        return out;
    }));
    root.set("procurement", record_array(procurement, [](const ProcurementRecord& item) {
        JValue out = JValue::make_object();
        out.set("id", id_value(item.id));
        out.set("definition_key", JValue::of(item.definition_key));
        out.set("instance", id_value(item.instance));
        out.set("supplier", JValue::of(item.supplier));
        out.set("sku", JValue::of(item.sku));
        out.set("product_url", JValue::of(item.product_url));
        out.set("quantity", JValue::of(item.quantity));
        out.set("status", JValue::of(to_string(item.status)));
        out.set("quote_or_order_no", JValue::of(item.quote_or_order_no));
        out.set("ordered_at_utc", JValue::of(item.ordered_at_utc));
        out.set("expected_delivery", JValue::of(item.expected_delivery));
        out.set("delivered_at_utc", JValue::of(item.delivered_at_utc));
        out.set("tracking", JValue::of(item.tracking));
        out.set("unit_price", JValue::of(item.unit_price));
        out.set("currency", JValue::of(item.currency));
        out.set("notes", JValue::of(item.notes));
        return out;
    }));
    return root;
}

bool AssemblyDocument::load(const std::string& path, AssemblyDocument* out,
                            std::string* err) {
    if (!out) {
        if (err) *err = "null document output";
        return false;
    }
    JValue root;
    if (!alu::json_load_file(path, &root, err)) return false;
    if (!from_json(root, out, err)) {
        if (err) *err = path + ": " + *err;
        return false;
    }
    return true;
}

bool AssemblyDocument::from_json(const JValue& root, AssemblyDocument* out, std::string* err) {
    const std::string path = "workshop document";
    if (!out) { if (err) *err = "null document output"; return false; }
    std::size_t nodes = 0;
    std::function<bool(const JValue&, unsigned)> well_formed = [&](const JValue& value, unsigned depth) {
        if (++nodes > 1000000 || depth > 64) return false;
        if (value.kind == JValue::Kind::Number && !std::isfinite(value.number)) return false;
        if (value.kind == JValue::Kind::Object) {
            if (value.keys.size() != value.array.size()) return false;
            std::set<std::string> keys(value.keys.begin(), value.keys.end());
            if (keys.size() != value.keys.size()) return false;
        }
        for (const auto& child : value.array) if (!well_formed(child, depth + 1)) return false;
        return true;
    };
    if (!well_formed(root, 0)) {
        if (err) *err = "Malformed, non-finite, duplicate-key, or oversized workshop JSON.";
        return false;
    }
    if (!root.is_object() || root.str("schema") != kSchema || root.str("units") != "mm") {
        if (err) *err = path + ": expected schema 2photon.rechner/v1 with mm units";
        return false;
    }

    AssemblyDocument doc;
    ReadContext ctx;
    doc.next_id = read_id(root, "next_id", &ctx, "root", 1);
    doc.name = root.str("name");
    doc.source_uri = root.str("source_uri");
    doc.catalog_revision = root.str("catalog_revision");

    auto require_array = [&](const char* key) -> const JValue* {
        const JValue* value = root.get(key);
        if (!value || !value->is_array()) {
            ctx.fail(std::string("root.") + key, "expected an array");
            return nullptr;
        }
        return value;
    };

    if (const JValue* values = require_array("definitions"))
        for (std::size_t i = 0; i < values->array.size(); ++i)
            doc.definitions.push_back(read_definition(values->array[i], &ctx,
                "definitions[" + std::to_string(i) + "]"));

    if (const JValue* values = require_array("collections"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i];
            const std::string p = "collections[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            Collection item;
            item.id = read_id(v, "id", &ctx, p);
            item.parent = read_id(v, "parent", &ctx, p);
            item.name = v.str("name");
            item.semantic_role = v.str("semantic_role");
            item.visible = v.flag("visible", true);
            item.locked = v.flag("locked");
            doc.collections.push_back(std::move(item));
        }
    if (const JValue* values = require_array("instances"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i];
            const std::string p = "instances[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            ComponentInstance item;
            item.id = read_id(v, "id", &ctx, p);
            item.definition_key = v.str("definition_key");
            item.parent_instance = read_id(v, "parent_instance", &ctx, p);
            item.collection = read_id(v, "collection", &ctx, p);
            read_pose(v, "pose", &item.pose, &ctx, p);
            item.name = v.str("name");
            read_attributes(v, "configuration", &item.configuration, &ctx, p);
            item.quantity = v.num("quantity", 1.0);
            item.cut_length_mm = v.num("cut_length_mm");
            item.enabled = v.flag("enabled", true);
            item.include_in_bom = v.flag("include_in_bom", true);
            if (const JValue* hold = v.get("hold")) {
                const std::string hp = p + ".hold";
                if (!hold->is_object()) ctx.fail(hp, "expected an object");
                else {
                    item.hold.kind = read_enum(*hold, "kind", HoldKind::Rigid, parse_hold_kind,
                                               &ctx, hp);
                    read_vec3(*hold, "origin", &item.hold.origin, &ctx, hp);
                    read_vec3(*hold, "axis", &item.hold.axis, &ctx, hp);
                    item.hold.position = hold->num("position");
                    item.hold.limited = hold->flag("limited");
                    item.hold.lower = hold->num("lower");
                    item.hold.upper = hold->num("upper");
                }
            }
            doc.instances.push_back(std::move(item));
        }
    if (const JValue* values = require_array("mates"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i];
            const std::string p = "mates[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            Mate item;
            item.id = read_id(v, "id", &ctx, p);
            item.name = v.str("name");
            item.kind = read_enum(v, "kind", MateKind::Coincident, parse_mate_kind, &ctx, p);
            item.a = read_port_ref(v, "a", &ctx, p);
            item.b = read_port_ref(v, "b", &ctx, p);
            item.offset_mm = v.num("offset_mm");
            item.angle_deg = v.num("angle_deg");
            item.flip = v.flag("flip");
            item.seated = v.flag("seated", true);
            doc.mates.push_back(std::move(item));
        }
    if (const JValue* values = require_array("nets"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i];
            const std::string p = "nets[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            ElectricalNet item;
            item.id = read_id(v, "id", &ctx, p);
            item.name = v.str("name"); item.signal = v.str("signal"); item.color = v.str("color");
            const JValue* terminals = v.get("terminals");
            if (!terminals || !terminals->is_array()) ctx.fail(p + ".terminals", "expected an array");
            else for (std::size_t j = 0; j < terminals->array.size(); ++j) {
                JValue holder = JValue::make_object();
                holder.set("ref", terminals->array[j]);
                item.terminals.push_back(read_port_ref(holder, "ref", &ctx,
                    p + ".terminals[" + std::to_string(j) + "]"));
            }
            doc.nets.push_back(std::move(item));
        }
    if (const JValue* values = require_array("routes"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i];
            const std::string p = "routes[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            RoutedPath item;
            item.id = read_id(v, "id", &ctx, p);
            item.host_instance = read_id(v, "host_instance", &ctx, p);
            item.name = v.str("name");
            item.kind = read_enum(v, "kind", RouteKind::ElectricalWire, parse_route_kind, &ctx, p);
            const JValue* points = v.get("points");
            if (!points || !points->is_array()) ctx.fail(p + ".points", "expected an array");
            else for (std::size_t j = 0; j < points->array.size(); ++j) {
                const JValue& q = points->array[j];
                const std::string pp = p + ".points[" + std::to_string(j) + "]";
                if (!q.is_object()) { ctx.fail(pp, "expected an object"); break; }
                RoutePoint point;
                read_vec3(q, "position", &point.position, &ctx, pp);
                point.bend_radius_mm = q.num("bend_radius_mm");
                point.locked = q.flag("locked");
                item.points.push_back(std::move(point));
            }
            item.material_definition = v.str("material_definition");
            item.color = v.str("color");
            item.diameter_mm = v.num("diameter_mm");
            item.minimum_bend_radius_mm = v.num("minimum_bend_radius_mm");
            item.cut_allowance_mm = v.num("cut_allowance_mm");
            item.orthogonal = v.flag("orthogonal");
            doc.routes.push_back(std::move(item));
        }
    if (const JValue* values = require_array("wires"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i]; const std::string p = "wires[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            Wire item;
            item.id = read_id(v, "id", &ctx, p); item.name = v.str("name");
            item.net = read_id(v, "net", &ctx, p); item.from = read_port_ref(v, "from", &ctx, p);
            item.to = read_port_ref(v, "to", &ctx, p); item.route = read_id(v, "route", &ctx, p);
            item.wire_definition = v.str("wire_definition"); item.gauge = v.str("gauge");
            item.color = v.str("color"); item.slack_mm = v.num("slack_mm");
            doc.wires.push_back(std::move(item));
        }
    if (const JValue* values = require_array("power_sources"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i]; const std::string p = "power_sources[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            PowerSource item;
            item.id = read_id(v, "id", &ctx, p); item.instance = read_id(v, "instance", &ctx, p);
            item.positive = read_port_ref(v, "positive", &ctx, p);
            item.negative = read_port_ref(v, "negative", &ctx, p);
            item.voltage = v.num("voltage"); item.max_current_a = v.num("max_current_a");
            item.enabled = v.flag("enabled", true); doc.power_sources.push_back(std::move(item));
        }
    if (const JValue* values = require_array("lights"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i]; const std::string p = "lights[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            LightEmitter item;
            item.id = read_id(v, "id", &ctx, p); item.instance = read_id(v, "instance", &ctx, p);
            item.positive = read_port_ref(v, "positive", &ctx, p);
            item.negative = read_port_ref(v, "negative", &ctx, p);
            item.nominal_voltage = v.num("nominal_voltage"); item.intensity_scale = v.num("intensity_scale", 1.0);
            item.enabled = v.flag("enabled", true); doc.lights.push_back(std::move(item));
        }
    if (const JValue* values = require_array("joints"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i]; const std::string p = "joints[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            KinematicJoint item;
            item.id = read_id(v, "id", &ctx, p); item.name = v.str("name");
            item.kind = read_enum(v, "kind", JointKind::Fixed, parse_joint_kind, &ctx, p);
            item.parent_instance = read_id(v, "parent_instance", &ctx, p);
            item.child_instance = read_id(v, "child_instance", &ctx, p);
            item.parent_port = v.str("parent_port"); item.child_port = v.str("child_port");
            read_vec3(v, "axis", &item.axis, &ctx, p);
            if (const JValue* limit = v.get("limit"); limit && limit->is_object()) {
                item.limit.enabled = limit->flag("enabled"); item.limit.lower = limit->num("lower");
                item.limit.upper = limit->num("upper");
            } else ctx.fail(p + ".limit", "expected an object");
            item.position = v.num("position"); item.enabled = v.flag("enabled", true);
            doc.joints.push_back(std::move(item));
        }
    if (const JValue* values = require_array("tension_cables"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i]; const std::string p = "tension_cables[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            TensionCable item;
            item.id = read_id(v, "id", &ctx, p); item.name = v.str("name");
            item.start = read_port_ref(v, "start", &ctx, p); item.finish = read_port_ref(v, "finish", &ctx, p);
            item.route = read_id(v, "route", &ctx, p); item.cable_definition = v.str("cable_definition");
            item.start_hardware_definition = v.str("start_hardware_definition");
            item.finish_hardware_definition = v.str("finish_hardware_definition");
            item.diameter_mm = v.num("diameter_mm"); item.pretension_n = v.num("pretension_n");
            item.minimum_break_load_n = v.num("minimum_break_load_n");
            item.cut_allowance_mm = v.num("cut_allowance_mm"); item.structural = v.flag("structural");
            doc.tension_cables.push_back(std::move(item));
        }
    if (const JValue* values = require_array("procurement"))
        for (std::size_t i = 0; i < values->array.size(); ++i) {
            const JValue& v = values->array[i]; const std::string p = "procurement[" + std::to_string(i) + "]";
            if (!v.is_object()) { ctx.fail(p, "expected an object"); break; }
            ProcurementRecord item;
            item.id = read_id(v, "id", &ctx, p); item.definition_key = v.str("definition_key");
            item.instance = read_id(v, "instance", &ctx, p); item.supplier = v.str("supplier");
            item.sku = v.str("sku"); item.product_url = v.str("product_url"); item.quantity = v.num("quantity");
            item.status = read_enum(v, "status", ProcurementStatus::Planned,
                                    parse_procurement_status, &ctx, p);
            item.quote_or_order_no = v.str("quote_or_order_no"); item.ordered_at_utc = v.str("ordered_at_utc");
            item.expected_delivery = v.str("expected_delivery"); item.delivered_at_utc = v.str("delivered_at_utc");
            item.tracking = v.str("tracking"); item.unit_price = v.num("unit_price");
            item.currency = v.str("currency"); item.notes = v.str("notes");
            doc.procurement.push_back(std::move(item));
        }

    if (!ctx.ok) {
        if (err) *err = path + ": " + ctx.detail;
        return false;
    }
    // Keep hand-edited documents monotonic instead of silently reusing IDs.
    Id max_id = 0;
    auto bump = [&](const auto& records) { for (const auto& record : records) max_id = std::max(max_id, record.id); };
    bump(doc.collections); bump(doc.instances); bump(doc.mates); bump(doc.nets); bump(doc.routes);
    bump(doc.wires); bump(doc.power_sources); bump(doc.lights); bump(doc.joints);
    bump(doc.tension_cables); bump(doc.procurement);
    if (doc.next_id <= max_id) doc.next_id = max_id + 1;

    const ValidationResult valid = doc.validate();
    if (!valid.ok()) {
        if (err) *err = path + ": document validation failed: " + valid.summary();
        return false;
    }
    // Optional scalar readers use defaults for omitted fields. A supplied
    // field must still have its declared JSON type, rather than silently
    // converting a malformed voltage/diameter string into an unknown zero.
    const auto normalized = doc.to_json();
    std::function<bool(const JValue&, const JValue&)> types_match = [&](const JValue& input, const JValue& typed) {
        if (input.kind != typed.kind) return false;
        if (input.is_object()) {
            for (std::size_t i = 0; i < input.keys.size(); ++i)
                if (const auto* field = typed.get(input.keys[i]); field && !types_match(input.array[i], *field)) return false;
        } else if (input.is_array()) {
            if (input.array.size() != typed.array.size()) return false;
            for (std::size_t i = 0; i < input.array.size(); ++i)
                if (!types_match(input.array[i], typed.array[i])) return false;
        }
        return true;
    };
    if (!types_match(root, normalized)) {
        if (err) *err = "Workshop fields must use their declared JSON types.";
        return false;
    }
    *out = std::move(doc);
    return true;
}

} // namespace photon::rechner
