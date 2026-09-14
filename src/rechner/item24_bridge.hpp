#pragma once
// Truth-preserving bridge from the read-only item24 search catalog into the
// supplier-neutral Rechner document. Catalog search rows identify candidates;
// they do not prove current sale/price/availability, so new definitions remain
// explicitly unverified until a separate supplier verification step.

#include "document.hpp"

#include "item_catalog.hpp"

#include <cstdint>
#include <string>

namespace photon::rechner {

enum class Item24BridgeError : std::uint8_t {
    None,
    NullDocument,
    DefinitionIdMissing,
    SupplierIdentityMissing,
    CadMissing,
    CadNotImportable,
    CadNotExact,
    CollectionMissing,
    PlacementInvalid,
    DefinitionConflict,
};

struct Item24PlacementOptions {
    Pose pose;
    Id collection = kInvalidId;
    Id parent_instance = kInvalidId;
    std::string instance_name;
    double quantity = 1.0;
    double cut_length_mm = 0.0;
};

struct Item24PlacementResult {
    Item24BridgeError error = Item24BridgeError::None;
    std::string detail;
    Id instance_id = kInvalidId;
    std::string definition_key;
    bool definition_created = false;

    bool ok() const { return error == Item24BridgeError::None; }
};

// Validates the selected catalog candidate and exact, import-ready CAD before
// changing `document`. Existing definitions are reused only when immutable
// supplier/geometry identity agrees; conflicts fail without overwrite.
Item24PlacementResult place_item24_component(
    AssemblyDocument* document, const item24::CatalogItem& item,
    const item24::CatalogAsset& asset,
    const Item24PlacementOptions& options = {});

const char* to_string(Item24BridgeError error);

} // namespace photon::rechner
