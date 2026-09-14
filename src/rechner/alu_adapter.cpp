#include "alu_adapter.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace photon::rechner {

namespace {

std::string profile_key(const std::string& legacy_key) {
    return "item24:" + legacy_key;
}

std::string part_key(const std::string& legacy_key) {
    return "item24:" + legacy_key;
}

std::string source_key(const std::string& source) {
    // FNV-1a keeps the key deterministic without claiming a content hash (the
    // source may be absent when a legacy document is opened).
    std::uint64_t hash = 1469598103934665603ull;
    for (unsigned char c : source) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    return "custom:legacy-source:" + std::to_string(hash);
}

Pose placement_pose(const alu::AluPlacement& placement) {
    const geom::PlaneFrame frame = placement.plane();
    Pose out;
    out.origin = placement.origin;
    out.orientation = glm::normalize(glm::quat_cast(glm::dmat3(frame.x, frame.y, frame.z)));
    return out;
}

Attribute number_attribute(const char* key, const char* label, double number,
                           const char* unit) {
    Attribute out;
    out.key = key;
    out.label = label;
    out.number = number;
    out.unit = unit;
    out.has_number = true;
    return out;
}

Attribute text_attribute(const char* key, const char* label, const std::string& text) {
    Attribute out;
    out.key = key;
    out.label = label;
    out.text = text;
    return out;
}

ComponentDefinition profile_definition(const alu::AluProfileSpec& profile) {
    ComponentDefinition out;
    out.key = profile_key(profile.key);
    out.name = profile.name;
    out.kind = ComponentKind::Profile;
    out.category_path = {"Frame", "Profiles", "Line " + std::to_string(profile.line)};
    out.tags = {"aluframe", "item24", "t-slot", "line-" + std::to_string(profile.line)};
    out.supplier_part.supplier = "item24";
    out.supplier_part.sku = profile.article_no;
    out.supplier_part.manufacturer = "item Industrietechnik";
    out.supplier_part.catalog_revision = "2photon.aluframe-catalog/v1";
    out.supplier_part.provenance = "legacy Carbon aluprofile catalog";
    out.supplier_part.verified = profile.verified;
    out.supplier_part.product_url = profile.product_url;
    out.purchase_unit = PurchaseUnit::Meter;
    out.attributes = {
        number_attribute("line", "LINE", profile.line, ""),
        number_attribute("width_mm", "WIDTH", profile.w_mm, "mm"),
        number_attribute("height_mm", "HEIGHT", profile.h_mm, "mm"),
        number_attribute("slot_mm", "SLOT", profile.slot_mm, "mm"),
        number_attribute("weight_kg_m", "WEIGHT", profile.weight_kg_m, "kg/m"),
        text_attribute("technical_drawing_url", "VENDOR DRAWING", profile.technical_drawing_url),
        text_attribute("price_region", "PRICE REGION", profile.price_region),
    };
    PortDefinition axis;
    axis.key = "profile_axis";
    axis.label = "PROFILE AXIS";
    axis.kind = PortKind::Axis;
    axis.interface_key = "item-line" + std::to_string(profile.line);
    out.ports.push_back(std::move(axis));
    if (profile.price_eur_m > 0.0) {
        PriceSnapshot price;
        price.supplier = "item24";
        price.sku = profile.article_no;
        price.unit_price = profile.price_eur_m;
        price.currency = "EUR";
        price.availability = "legacy catalog snapshot";
        price.captured_at_utc = profile.price_captured_at_utc;
        price.source_url = profile.product_url;
        out.prices.push_back(std::move(price));
    }
    return out;
}

ComponentDefinition part_definition(const alu::AluPartSpec& part) {
    ComponentDefinition out;
    out.key = part_key(part.key);
    out.name = part.name;
    if (part.kind == "tnut" || part.kind == "screw") out.kind = ComponentKind::Fastener;
    else out.kind = ComponentKind::Connector;
    out.category_path = {"Frame", "Connectors", "Line " + std::to_string(part.line)};
    out.tags = {"aluframe", "item24", part.kind, part.thread};
    out.supplier_part.supplier = "item24";
    out.supplier_part.sku = part.article_no;
    out.supplier_part.manufacturer = "item Industrietechnik";
    out.supplier_part.catalog_revision = "2photon.aluframe-catalog/v1";
    out.supplier_part.provenance = "legacy Carbon aluprofile catalog";
    out.supplier_part.verified = part.verified;
    out.purchase_unit = part.kind.find("set") != std::string::npos ? PurchaseUnit::Set
                                                                    : PurchaseUnit::Each;
    out.attributes = {
        number_attribute("line", "LINE", part.line, ""),
        text_attribute("kind", "KIND", part.kind),
        text_attribute("thread", "THREAD", part.thread),
        text_attribute("includes", "INCLUDES", part.includes),
    };
    if (part.price_eur > 0.0) {
        PriceSnapshot price;
        price.supplier = "item24";
        price.sku = part.article_no;
        price.unit_price = part.price_eur;
        price.currency = "EUR";
        price.availability = "legacy catalog snapshot";
        out.prices.push_back(std::move(price));
    }
    return out;
}

} // namespace

AssemblyDocument from_aluframe(const alu::AluDoc& legacy,
                               const alu::AluCatalog& catalog) {
    AssemblyDocument out;
    out.name = "MIGRATED ALUFRAME";
    out.source_uri = "aluframe:" + legacy.catalog_ref;
    out.catalog_revision = catalog.schema;

    Collection frame{out.take_id(), kInvalidId, "FRAME", "frame"};
    out.collections.push_back(frame);
    Collection rails{out.take_id(), frame.id, "RAILS", "profiles"};
    out.collections.push_back(rails);
    Collection connectors{out.take_id(), frame.id, "CONNECTORS", "connectors"};
    out.collections.push_back(connectors);
    Collection mounted{out.take_id(), frame.id, "MOUNTED PARTS", "mounted-parts"};
    out.collections.push_back(mounted);

    std::unordered_map<std::uint32_t, Id> rail_ids;
    for (const alu::AluRail& rail : legacy.rails) {
        const std::string key = profile_key(rail.profile) + (rail.sourcing.captured
            ? ":rail-source:" + std::to_string(rail.id) : "");
        if (!out.definition(key)) {
            if (const alu::AluProfileSpec* spec = catalog.profile(rail.profile)) {
                alu::AluProfileSpec frozen = *spec;
                const auto source = alu::rail_sourcing(rail, catalog);
                frozen.name = source.name;
                frozen.article_no = source.article_no;
                frozen.product_url = source.product_url;
                frozen.price_eur_m = source.price_eur_m;
                frozen.weight_kg_m = source.weight_kg_m;
                frozen.verified = source.verified;
                frozen.technical_drawing_url = source.technical_drawing_url;
                frozen.price_captured_at_utc = source.price_captured_at_utc;
                frozen.price_region = source.price_region;
                auto def = profile_definition(frozen);
                def.key = key;
                def.supplier_part.supplier = source.supplier;
                def.supplier_part.catalog_revision = source.catalog_revision;
                def.supplier_part.provenance = rail.sourcing.captured
                    ? "immutable aluframe rail sourcing snapshot" : "current aluframe catalog fallback";
                for (auto& price : def.prices) price.supplier = source.supplier;
                out.definitions.push_back(std::move(def));
            }
            else {
                ComponentDefinition missing;
                missing.key = key;
                missing.name = "UNKNOWN LEGACY PROFILE " + rail.profile;
                missing.kind = ComponentKind::Custom;
                missing.purchasable = false;
                missing.tags = {"legacy", "missing-catalog-entry"};
                out.definitions.push_back(std::move(missing));
            }
        }
        ComponentInstance item;
        item.id = out.take_id();
        item.definition_key = key;
        item.collection = rails.id;
        item.pose = placement_pose(rail.place);
        item.name = rail.name.empty() ? "RAIL " + std::to_string(rail.id) : rail.name;
        item.cut_length_mm = rail.length_mm;
        item.configuration.push_back(number_attribute("legacy_id", "LEGACY ID", rail.id, ""));
        item.configuration.push_back(text_attribute("legacy_visible", "VISIBLE", rail.visible ? "true" : "false"));
        item.configuration.push_back(text_attribute("legacy_group", "GROUP", rail.group));
        item.configuration.push_back(text_attribute("legacy_locked", "LOCKED", rail.locked ? "true" : "false"));
        rail_ids[rail.id] = item.id;
        out.instances.push_back(std::move(item));
    }

    for (const alu::AluConnector& connector : legacy.connectors) {
        if (!out.definition(part_key(connector.part))) {
            if (const alu::AluPartSpec* spec = catalog.part(connector.part))
                out.definitions.push_back(part_definition(*spec));
            else {
                ComponentDefinition missing;
                missing.key = part_key(connector.part);
                missing.name = "UNKNOWN LEGACY CONNECTOR " + connector.part;
                missing.kind = ComponentKind::Custom;
                missing.purchasable = false;
                out.definitions.push_back(std::move(missing));
            }
        }
        ComponentInstance item;
        item.id = out.take_id();
        item.definition_key = part_key(connector.part);
        item.collection = connectors.id;
        item.pose = placement_pose(connector.place);
        item.name = "CONNECTOR " + std::to_string(connector.id);
        item.configuration.push_back(number_attribute("legacy_rail_a", "RAIL A",
                                                       connector.joint_rail_a, ""));
        item.configuration.push_back(number_attribute("legacy_end_a", "END A",
                                                       connector.joint_end_a, ""));
        item.configuration.push_back(number_attribute("legacy_rail_b", "RAIL B",
                                                       connector.joint_rail_b, ""));
        out.instances.push_back(std::move(item));
    }

    for (const alu::AluMount& mount : legacy.mounts) {
        const std::string key = source_key(mount.source);
        if (!out.definition(key)) {
            ComponentDefinition custom;
            custom.key = key;
            custom.name = mount.source.empty() ? "MISSING LEGACY MOUNT SOURCE" : mount.source;
            custom.kind = ComponentKind::Custom;
            custom.purchasable = false;
            custom.geometry.uri = mount.source;
            const std::size_t dot = mount.source.find_last_of('.');
            if (dot != std::string::npos) custom.geometry.format = mount.source.substr(dot + 1);
            custom.tags = {"legacy", "mounted-part"};
            for (std::size_t i = 0; i < mount.bolts.size(); ++i) {
                const alu::AluBolt& bolt = mount.bolts[i];
                PortDefinition port;
                port.key = "bolt_" + std::to_string(i + 1);
                port.label = "BOLT " + std::to_string(i + 1);
                port.kind = PortKind::Fastener;
                port.local_pose.origin = bolt.pos;
                port.thread = bolt.thread;
                port.diameter_mm = bolt.dia_mm;
                custom.ports.push_back(std::move(port));
            }
            out.definitions.push_back(std::move(custom));
        }
        ComponentInstance item;
        item.id = out.take_id();
        item.definition_key = key;
        item.collection = mounted.id;
        item.name = "MOUNT " + std::to_string(mount.id);
        item.configuration = {
            number_attribute("legacy_rail", "RAIL", mount.rail, ""),
            number_attribute("legacy_face", "FACE", mount.face, ""),
            number_attribute("legacy_slot", "SLOT", mount.slot, ""),
            number_attribute("slot_t_mm", "SLOT POSITION", mount.t_mm, "mm"),
            text_attribute("flip", "FLIP", mount.flip ? "true" : "false"),
        };
        out.instances.push_back(std::move(item));
    }
    // Version-2 free parts retain project-owned evaluated geometry in world
    // coordinates. Never silently omit these when taking a workshop snapshot.
    for (const alu::AluPart& part : legacy.parts) {
        ComponentDefinition definition;
        definition.key = "legacy:free-part:" + std::to_string(part.id);
        definition.name = part.name.empty() ? "PART " + std::to_string(part.id) : part.name;
        definition.kind = ComponentKind::Custom;
        definition.purchasable = false;
        definition.geometry.uri = part.geometry.empty() ? part.source : part.geometry;
        const auto dot = definition.geometry.uri.find_last_of('.');
        if (dot != std::string::npos) definition.geometry.format = definition.geometry.uri.substr(dot + 1);
        definition.supplier_part.provenance = part.source;
        definition.tags = {"legacy", "free-part", "evaluated-world-mesh"};
        ComponentInstance instance;
        instance.id = out.take_id();
        instance.definition_key = definition.key;
        instance.name = definition.name;
        instance.collection = mounted.id;
        instance.configuration = {
            number_attribute("legacy_id", "LEGACY ID", part.id, ""),
            number_attribute("legacy_material", "MATERIAL", part.material, ""),
            text_attribute("legacy_group", "GROUP", part.group),
            text_attribute("legacy_visible", "VISIBLE", part.visible ? "true" : "false"),
            text_attribute("legacy_locked", "LOCKED", part.locked ? "true" : "false"),
        };
        out.definitions.push_back(std::move(definition));
        out.instances.push_back(std::move(instance));
    }
    return out;
}

bool import_aluframe(const std::string& path, const alu::AluCatalog& catalog,
                     AssemblyDocument* out, std::string* err) {
    alu::AluDoc legacy;
    if (!alu::AluDoc::load(path, &legacy, err)) return false;
    AssemblyDocument converted = from_aluframe(legacy, catalog);
    const ValidationResult valid = converted.validate();
    if (!valid.ok()) {
        if (err) *err = "migrated aluframe is invalid: " + valid.summary();
        return false;
    }
    *out = std::move(converted);
    return true;
}

} // namespace photon::rechner
