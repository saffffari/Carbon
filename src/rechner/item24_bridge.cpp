#include "item24_bridge.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

namespace photon::rechner {

namespace {

Item24PlacementResult failure(Item24BridgeError error, std::string detail,
                              const std::string& definition_key = {}) {
    Item24PlacementResult out;
    out.error = error;
    out.detail = std::move(detail);
    out.definition_key = definition_key;
    return out;
}

std::string trim(std::string text) {
    const auto non_space = [](unsigned char c) { return !std::isspace(c); };
    const auto first = std::find_if(text.begin(), text.end(), non_space);
    const auto last = std::find_if(text.rbegin(), text.rend(), non_space).base();
    return first < last ? std::string(first, last) : std::string{};
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

bool finite(const Pose& pose) {
    const auto value = [](double number) { return std::isfinite(number); };
    return value(pose.origin.x) && value(pose.origin.y) && value(pose.origin.z) &&
           value(pose.orientation.w) && value(pose.orientation.x) &&
           value(pose.orientation.y) && value(pose.orientation.z) &&
           glm::dot(pose.orientation, pose.orientation) > 1e-24;
}

Attribute text_attribute(std::string key, std::string label, std::string value) {
    Attribute out;
    out.key = std::move(key);
    out.label = std::move(label);
    out.text = std::move(value);
    return out;
}

Attribute number_attribute(std::string key, std::string label, double value) {
    Attribute out;
    out.key = std::move(key);
    out.label = std::move(label);
    out.number = value;
    out.has_number = true;
    return out;
}

std::vector<std::string> category_path(const std::string& category) {
    std::vector<std::string> out;
    std::string part;
    for (char c : category) {
        if (c == '/' || c == '>' || c == '\\') {
            part = trim(std::move(part));
            if (!part.empty()) out.push_back(std::move(part));
            part.clear();
        } else {
            part.push_back(c);
        }
    }
    part = trim(std::move(part));
    if (!part.empty()) out.push_back(std::move(part));
    return out;
}

ComponentKind category_kind(const std::string& category) {
    const std::string value = lower(category);
    if (value.find("profile") != std::string::npos ||
        value.find("extrusion") != std::string::npos)
        return ComponentKind::Profile;
    if (value.find("connector") != std::string::npos ||
        value.find("bracket") != std::string::npos ||
        value.find("fastening set") != std::string::npos)
        return ComponentKind::Connector;
    if (value.find("fastener") != std::string::npos ||
        value.find("screw") != std::string::npos ||
        value.find("bolt") != std::string::npos || value.find("nut") != std::string::npos)
        return ComponentKind::Fastener;
    if (value.find("panel") != std::string::npos) return ComponentKind::Panel;
    if (value.find("light") != std::string::npos || value.find("led") != std::string::npos)
        return ComponentKind::Light;
    if (value.find("electric") != std::string::npos ||
        value.find("electronic") != std::string::npos)
        return ComponentKind::Electrical;
    if (value.find("motion") != std::string::npos ||
        value.find("bearing") != std::string::npos ||
        value.find("linear") != std::string::npos || value.find("drive") != std::string::npos)
        return ComponentKind::Motion;
    if (value.find("cable") != std::string::npos ||
        value.find("termination") != std::string::npos)
        return ComponentKind::CableHardware;
    if (value.find("rod") != std::string::npos) return ComponentKind::Rod;
    return ComponentKind::Purchased;
}

const Attribute* attribute(const ComponentDefinition& definition, const std::string& key) {
    const auto found = std::find_if(definition.attributes.begin(), definition.attributes.end(),
                                    [&](const Attribute& item) { return item.key == key; });
    return found == definition.attributes.end() ? nullptr : &*found;
}

ComponentDefinition candidate_definition(const item24::CatalogItem& item,
                                         const item24::CatalogAsset& asset) {
    ComponentDefinition out;
    out.key = item.definition_id;
    out.name = item.name.empty() ? item.part_number : item.name;
    out.kind = category_kind(item.category);
    out.category_path = category_path(item.category);
    out.tags = {"item24", "official-source-candidate", lower(asset.format)};
    if (item.ambiguous) out.tags.push_back("ambiguous-candidate");

    out.supplier_part.supplier = item.supplier;
    out.supplier_part.sku = item.part_number;
    out.supplier_part.manufacturer = "item Industrietechnik GmbH";
    out.supplier_part.cad_url = asset.uri;
    out.supplier_part.catalog_revision = "carbon.item24-catalog/v2";
    out.supplier_part.provenance =
        "item24 official-source catalog candidate; current-sale status not verified";
    out.supplier_part.verified = false;

    out.geometry.uri = asset.uri;
    out.geometry.format = asset.format;
    out.geometry.sha256 = asset.sha256;
    out.geometry.exact_cad = true;
    out.purchase_unit = out.kind == ComponentKind::Profile ? PurchaseUnit::Meter
                                                           : PurchaseUnit::Each;
    out.purchasable = true;
    out.attributes = {
        text_attribute("item24_asset_id", "ITEM ASSET ID", asset.asset_id),
        text_attribute("item24_asset_path", "ITEM ASSET PATH", asset.path),
        text_attribute("item24_archive", "ITEM ARCHIVE", asset.archive),
        text_attribute("item24_archive_member", "ITEM ARCHIVE MEMBER", asset.member),
        text_attribute("item24_source_local_path", "ITEM SOURCE PATH", asset.source_local_path),
        text_attribute("item24_category", "ITEM CATEGORY", item.category),
        text_attribute("item24_article_status", "ARTICLE STATUS", "CANDIDATE — UNVERIFIED"),
        text_attribute("item24_ambiguous", "IDENTITY AMBIGUOUS", item.ambiguous ? "true" : "false"),
        number_attribute("item24_asset_count", "CAD ASSETS", static_cast<double>(item.asset_count)),
        number_attribute("item24_importable_asset_count", "READY CAD ASSETS",
                         static_cast<double>(item.importable_asset_count)),
    };
    return out;
}

std::string definition_conflict(const ComponentDefinition& existing,
                                const ComponentDefinition& candidate) {
    auto differs = [](const std::string& a, const std::string& b) {
        return trim(a) != trim(b);
    };
    if (differs(existing.name, candidate.name)) return "display name differs";
    if (existing.kind != candidate.kind) return "component kind differs";
    if (existing.category_path != candidate.category_path) return "category path differs";
    if (differs(existing.supplier_part.supplier, candidate.supplier_part.supplier))
        return "supplier differs";
    if (differs(existing.supplier_part.sku, candidate.supplier_part.sku))
        return "article candidate differs";
    if (!existing.purchasable) return "existing definition is not purchasable";
    if (!existing.geometry.exact_cad) return "existing definition is not exact vendor CAD";
    if (lower(trim(existing.geometry.sha256)) != lower(trim(candidate.geometry.sha256)))
        return "CAD content hash differs";
    if (lower(trim(existing.geometry.format)) != lower(trim(candidate.geometry.format)))
        return "CAD format differs";
    if (trim(existing.geometry.uri) != trim(candidate.geometry.uri)) return "CAD URI differs";
    const Attribute* existing_asset = attribute(existing, "item24_asset_id");
    const Attribute* candidate_asset = attribute(candidate, "item24_asset_id");
    if (!existing_asset || !candidate_asset || existing_asset->text != candidate_asset->text)
        return "item24 asset identity differs or is missing";
    const Attribute* existing_path = attribute(existing, "item24_asset_path");
    const Attribute* candidate_path = attribute(candidate, "item24_asset_path");
    if (!existing_path || !candidate_path || existing_path->text != candidate_path->text)
        return "item24 asset path differs or is missing";
    return {};
}

} // namespace

Item24PlacementResult place_item24_component(
    AssemblyDocument* document, const item24::CatalogItem& item,
    const item24::CatalogAsset& asset, const Item24PlacementOptions& options) {
    if (!document) return failure(Item24BridgeError::NullDocument, "document is null");
    const std::string definition_key = trim(item.definition_id);
    if (definition_key.empty())
        return failure(Item24BridgeError::DefinitionIdMissing,
                       "catalog row has no stable definition_id");
    if (trim(item.supplier).empty() || trim(item.part_number).empty())
        return failure(Item24BridgeError::SupplierIdentityMissing,
                       "catalog row requires supplier and article candidate", definition_key);
    if (!asset.importable)
        return failure(Item24BridgeError::CadNotImportable,
                       "selected CAD asset is not import-ready; conversion may be required",
                       definition_key);
    if (!asset.exact_cad)
        return failure(Item24BridgeError::CadNotExact,
                       "selected asset is not marked exact vendor CAD", definition_key);
    if (trim(asset.asset_id).empty() || trim(asset.uri).empty() || trim(asset.path).empty() ||
        trim(asset.sha256).empty() || trim(asset.format).empty())
        return failure(Item24BridgeError::CadMissing,
                       "exact placement requires asset ID, URI, path, SHA-256, and format",
                       definition_key);
    if (options.collection != kInvalidId && !document->collection(options.collection))
        return failure(Item24BridgeError::CollectionMissing,
                       "target collection does not exist", definition_key);
    if (options.parent_instance != kInvalidId && !document->instance(options.parent_instance))
        return failure(Item24BridgeError::PlacementInvalid,
                       "parent instance does not exist", definition_key);
    if (!finite(options.pose) || !std::isfinite(options.quantity) || options.quantity <= 0.0 ||
        !std::isfinite(options.cut_length_mm) || options.cut_length_mm < 0.0)
        return failure(Item24BridgeError::PlacementInvalid,
                       "pose, quantity, or cut length is invalid", definition_key);

    ComponentDefinition candidate = candidate_definition(item, asset);
    candidate.key = definition_key;
    ComponentDefinition* existing = document->definition(definition_key);
    bool definition_created = false;
    if (existing) {
        const std::string conflict = definition_conflict(*existing, candidate);
        if (!conflict.empty())
            return failure(Item24BridgeError::DefinitionConflict,
                           "existing definition '" + definition_key + "' conflicts: " + conflict,
                           definition_key);
    } else {
        document->definitions.push_back(std::move(candidate));
        definition_created = true;
    }

    ComponentInstance instance;
    instance.id = document->take_id();
    instance.definition_key = definition_key;
    instance.parent_instance = options.parent_instance;
    instance.collection = options.collection;
    instance.pose = options.pose;
    instance.name = options.instance_name.empty()
                        ? (item.name.empty() ? item.part_number : item.name)
                        : options.instance_name;
    instance.quantity = options.quantity;
    instance.cut_length_mm = options.cut_length_mm;
    document->instances.push_back(instance);

    Item24PlacementResult result;
    result.instance_id = instance.id;
    result.definition_key = definition_key;
    result.definition_created = definition_created;
    return result;
}

const char* to_string(Item24BridgeError error) {
    switch (error) {
        case Item24BridgeError::None: return "NONE";
        case Item24BridgeError::NullDocument: return "NULL_DOCUMENT";
        case Item24BridgeError::DefinitionIdMissing: return "DEFINITION_ID_MISSING";
        case Item24BridgeError::SupplierIdentityMissing: return "SUPPLIER_IDENTITY_MISSING";
        case Item24BridgeError::CadMissing: return "CAD_MISSING";
        case Item24BridgeError::CadNotImportable: return "CAD_NOT_IMPORTABLE";
        case Item24BridgeError::CadNotExact: return "CAD_NOT_EXACT";
        case Item24BridgeError::CollectionMissing: return "COLLECTION_MISSING";
        case Item24BridgeError::PlacementInvalid: return "PLACEMENT_INVALID";
        case Item24BridgeError::DefinitionConflict: return "DEFINITION_CONFLICT";
    }
    return "UNKNOWN";
}

} // namespace photon::rechner
