// Headless truth/provenance tests for item24 catalog placement into Rechner.
// No App, renderer, Blender, network access, or catalog mutation.
#include "rechner/item24_bridge.hpp"

#include "rechner/bom.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

using namespace photon;
using namespace photon::rechner;

static int checks = 0, fails = 0;
#define CHECK(cond, msg)                                                         \
    do {                                                                         \
        ++checks;                                                                \
        if (!(cond)) {                                                           \
            ++fails;                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
        }                                                                        \
    } while (0)

static bool near(double a, double b, double tolerance = 1e-9) {
    return std::abs(a - b) <= tolerance;
}

static item24::CatalogItem catalog_item() {
    item24::CatalogItem item;
    item.definition_id = "item24:0042994";
    item.supplier = "item24";
    item.part_number = "0.0.429.94";
    item.name = "PROFILE 8 40X40";
    item.category = "Profiles / Line 8";
    item.asset_count = 3;
    item.importable_asset_count = 1;
    item.ambiguous = true;
    return item;
}

static item24::CatalogAsset catalog_asset() {
    item24::CatalogAsset asset;
    asset.asset_id = "asset:step:0042994";
    asset.format = "STEP";
    asset.archive = "item_product_update_2025_10.zip";
    asset.member = "ProductLibrary/0042994/0042994.step";
    asset.path = "ProductLibrary/0042994/0042994.step";
    asset.sha256 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    asset.uri = "item24://sha256/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    asset.source_local_path = "/catalog/source/item_product_update_2025_10.zip";
    asset.importable = true;
    asset.exact_cad = true;
    return asset;
}

static const Attribute* attribute(const ComponentDefinition& definition,
                                  const char* key) {
    const auto found = std::find_if(definition.attributes.begin(), definition.attributes.end(),
                                    [&](const Attribute& value) { return value.key == key; });
    return found == definition.attributes.end() ? nullptr : &*found;
}

static bool issue_contains(const BomReport& report, const char* text) {
    return std::any_of(report.issues.begin(), report.issues.end(), [&](const std::string& issue) {
        return issue.find(text) != std::string::npos;
    });
}

int main() {
    item24::CatalogItem item = catalog_item();
    item24::CatalogAsset asset = catalog_asset();
    AssemblyDocument doc;
    Collection collection;
    collection.id = 100;
    collection.name = "FRAME";
    collection.semantic_role = "mechanical";
    doc.collections.push_back(collection);
    doc.next_id = 101;

    Item24PlacementOptions options;
    options.collection = 100;
    options.instance_name = "LEFT UPRIGHT";
    options.pose.origin = {10.0, 20.0, 30.0};
    options.cut_length_mm = 480.0;
    Item24PlacementResult placed = place_item24_component(&doc, item, asset, options);
    CHECK(placed.ok() && placed.definition_created && placed.instance_id == 101,
          "first placement creates one shared definition and deterministic instance ID");
    CHECK(doc.next_id == 102 && doc.definitions.size() == 1 && doc.instances.size() == 1,
          "successful bridge mutates only definition, instance, and ID counter");
    const ComponentDefinition* definition = doc.definition(item.definition_id);
    CHECK(definition && definition->key == item.definition_id &&
              definition->supplier_part.supplier == item.supplier &&
              definition->supplier_part.sku == item.part_number,
          "supplier and article candidate retain catalog identity");
    CHECK(definition && !definition->supplier_part.verified &&
              definition->supplier_part.last_verified_utc.empty(),
          "catalog candidate is never upgraded to current-sale verification");
    CHECK(definition && definition->supplier_part.provenance.find("not verified") !=
                            std::string::npos,
          "unverified current-sale status is explicit provenance");
    CHECK(definition && definition->geometry.uri == asset.uri &&
              definition->geometry.sha256 == asset.sha256 &&
              definition->geometry.format == asset.format && definition->geometry.exact_cad,
          "exact CAD URI, SHA-256, format, and authority survive unchanged");
    CHECK(definition && attribute(*definition, "item24_asset_id") &&
              attribute(*definition, "item24_asset_id")->text == asset.asset_id &&
              attribute(*definition, "item24_asset_path")->text == asset.path &&
              attribute(*definition, "item24_source_local_path")->text ==
                  asset.source_local_path,
          "asset identity, logical path, and source path remain traceable");
    CHECK(definition && definition->category_path ==
                            std::vector<std::string>({"Profiles", "Line 8"}) &&
              definition->kind == ComponentKind::Profile &&
              definition->purchase_unit == PurchaseUnit::Meter,
          "item category maps deterministically without losing original category attribute");
    CHECK(definition && attribute(*definition, "item24_ambiguous") &&
              attribute(*definition, "item24_ambiguous")->text == "true",
          "ambiguous catalog identity remains visible rather than guessed away");
    CHECK(doc.instances[0].definition_key == item.definition_id &&
              doc.instances[0].collection == 100 && doc.instances[0].name == "LEFT UPRIGHT" &&
              doc.instances[0].pose.origin == options.pose.origin &&
              near(doc.instances[0].cut_length_mm, 480.0),
          "canonical instance retains definition, collection, name, pose, and cut length");
    CHECK(doc.validate().ok(), "placed item produces a valid Rechner document");

    const BomReport first_bom = make_bom(doc);
    CHECK(first_bom.lines.size() == 1 && first_bom.lines[0].supplier == item.supplier &&
              first_bom.lines[0].sku == item.part_number &&
              !first_bom.lines[0].verified && near(first_bom.lines[0].purchase_quantity, 0.48),
          "BOM receives supplier identity and cut stock while remaining unverified");
    CHECK(issue_contains(first_bom, "supplier identity is not verified") &&
              issue_contains(first_bom, "has no price snapshot"),
          "BOM exposes verification and price gaps instead of inventing them");

    Item24PlacementOptions second_options = options;
    second_options.instance_name = "RIGHT UPRIGHT";
    second_options.pose.origin = {500.0, 20.0, 30.0};
    Item24PlacementResult second =
        place_item24_component(&doc, item, asset, second_options);
    CHECK(second.ok() && !second.definition_created && second.instance_id == 102,
          "repeat placement reuses definition and allocates the next instance ID");
    CHECK(doc.definitions.size() == 1 && doc.instances.size() == 2,
          "shared definition is deduplicated by definition_id");
    const BomReport second_bom = make_bom(doc);
    CHECK(second_bom.lines.size() == 1 && near(second_bom.lines[0].piece_quantity, 2.0) &&
              near(second_bom.lines[0].required_length_mm, 960.0),
          "two instances share identity while BOM counts two real cuts");

    // Later supplier proof may enrich an existing immutable definition. A
    // catalog placement must reuse it without downgrading that proof.
    doc.definitions[0].supplier_part.verified = true;
    doc.definitions[0].supplier_part.last_verified_utc = "2026-08-10T20:00:00Z";
    Item24PlacementResult verified_reuse =
        place_item24_component(&doc, item, asset, second_options);
    CHECK(verified_reuse.ok() && !verified_reuse.definition_created &&
              doc.definitions[0].supplier_part.verified &&
              doc.definitions[0].supplier_part.last_verified_utc ==
                  "2026-08-10T20:00:00Z",
          "deduplication never overwrites or downgrades later verification evidence");

    const std::size_t definitions_before = doc.definitions.size();
    const std::size_t instances_before = doc.instances.size();
    const Id next_before = doc.next_id;
    item24::CatalogAsset conflicting_asset = asset;
    conflicting_asset.sha256 =
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    Item24PlacementResult conflict =
        place_item24_component(&doc, item, conflicting_asset, options);
    CHECK(conflict.error == Item24BridgeError::DefinitionConflict &&
              conflict.detail.find("hash differs") != std::string::npos,
          "same definition_id with different immutable CAD fails explicitly");
    CHECK(doc.definitions.size() == definitions_before &&
              doc.instances.size() == instances_before && doc.next_id == next_before &&
              doc.definitions[0].geometry.sha256 == asset.sha256,
          "definition conflict leaves existing truth and ID sequence untouched");

    item24::CatalogItem conflicting_name = item;
    conflicting_name.name = "DIFFERENT PRODUCT";
    conflict = place_item24_component(&doc, conflicting_name, asset, options);
    CHECK(conflict.error == Item24BridgeError::DefinitionConflict &&
              conflict.detail.find("name differs") != std::string::npos,
          "existing metadata conflict is reported rather than overwritten");

    auto expect_no_mutation = [&](const item24::CatalogItem& candidate_item,
                                  const item24::CatalogAsset& candidate_asset,
                                  const Item24PlacementOptions& candidate_options,
                                  Item24BridgeError expected, const char* message) {
        AssemblyDocument target;
        target.next_id = 7;
        const Item24PlacementResult result = place_item24_component(
            &target, candidate_item, candidate_asset, candidate_options);
        CHECK(result.error == expected && target.definitions.empty() &&
                  target.instances.empty() && target.next_id == 7,
              message);
    };
    item24::CatalogAsset bad_asset = asset;
    bad_asset.importable = false;
    expect_no_mutation(item, bad_asset, {}, Item24BridgeError::CadNotImportable,
                       "Solid Edge/conversion-required CAD is rejected before mutation");
    bad_asset = asset;
    bad_asset.exact_cad = false;
    expect_no_mutation(item, bad_asset, {}, Item24BridgeError::CadNotExact,
                       "proxy or non-authoritative CAD is rejected before placement");
    bad_asset = asset;
    bad_asset.path.clear();
    expect_no_mutation(item, bad_asset, {}, Item24BridgeError::CadMissing,
                       "missing CAD provenance fields reject placement");
    item24::CatalogItem bad_item = item;
    bad_item.definition_id.clear();
    expect_no_mutation(bad_item, asset, {}, Item24BridgeError::DefinitionIdMissing,
                       "missing stable definition identity rejects placement");
    bad_item = item;
    bad_item.part_number.clear();
    expect_no_mutation(bad_item, asset, {}, Item24BridgeError::SupplierIdentityMissing,
                       "missing supplier article candidate rejects placement");
    Item24PlacementOptions bad_options;
    bad_options.collection = 999;
    expect_no_mutation(item, asset, bad_options, Item24BridgeError::CollectionMissing,
                       "missing target collection rejects placement");
    bad_options = {};
    bad_options.pose.origin.x = std::numeric_limits<double>::quiet_NaN();
    expect_no_mutation(item, asset, bad_options, Item24BridgeError::PlacementInvalid,
                       "non-finite placement rejects mutation");
    CHECK(place_item24_component(nullptr, item, asset).error ==
              Item24BridgeError::NullDocument,
          "null document fails with stable error code");
    CHECK(std::string(to_string(Item24BridgeError::DefinitionConflict)) ==
              "DEFINITION_CONFLICT",
          "bridge failure codes have stable text names");

    std::printf("rechner_item24_bridge_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
