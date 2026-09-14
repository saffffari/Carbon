#pragma once

// Explicitly offline supplier adapters for user-curated procurement records.
// These APIs parse only values and files the user supplies. They contain no
// HTTP client, login automation, catalog crawler, or claim of live pricing.

#include "document.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace photon::rechner {

enum class LengthUnit { Millimeter, Inch };

struct ObservedOffer {
    double price = 0.0;               // price per listing/purchase unit
    std::string currency;
    double minimum_purchase_quantity = 1.0;
    std::string seller;
    std::string region;
    std::string availability;         // user-observed text, not live state
    std::string observed_at_utc;       // required for every price snapshot
    std::string source_url;
};

struct LocalAssetOptions {
    bool exact_cad = false;            // meshes/proxies must remain false
    std::string provenance;            // who/where the user obtained the file
    std::string recorded_at_utc;
};

struct RegisteredLocalAsset {
    GeometryAsset geometry;
    std::filesystem::path source_path;
    std::filesystem::path materialized_path;
    std::string provenance;
    std::string recorded_at_utc;
};

// Hash and copy one explicitly selected local file into
// cache_root/sha256/<prefix>/<digest>.<format>. Existing matching cache entries
// are verified and reused. No directory traversal or network access occurs.
bool register_local_asset(const std::filesystem::path& source,
                          const std::filesystem::path& cache_root,
                          const LocalAssetOptions& options,
                          RegisteredLocalAsset* out,
                          std::string* error = nullptr);

// McMaster's selected neutral CAD path is deliberately narrower: one local
// STEP file, with a STEP header, exact-CAD provenance, and SHA-256 verification.
bool register_mcmaster_step(const std::filesystem::path& downloaded_step,
                            const std::filesystem::path& cache_root,
                            const std::string& provenance,
                            const std::string& recorded_at_utc,
                            RegisteredLocalAsset* out,
                            std::string* error = nullptr);

bool file_sha256(const std::filesystem::path& path, std::string* digest,
                 std::string* error = nullptr);

struct AmazonPartInput {
    std::string asin;                 // optional when product_url contains one
    std::string product_url;
    std::string title;
    std::string selected_variant;
    unsigned pack_quantity = 1;
    std::string manufacturer;
    std::string manufacturer_part_no;
    std::string image_url;
    std::string identity_recorded_at_utc;
    bool identity_user_confirmed = false;
    ComponentKind kind = ComponentKind::Purchased;
    std::vector<std::string> category_path;
    std::vector<std::string> tags;
    std::vector<Attribute> specifications;
    std::vector<ObservedOffer> offers;
    std::optional<RegisteredLocalAsset> attached_geometry;
};

struct FastenerMetadataInput {
    std::string thread_designation;
    PortGender thread_gender = PortGender::Male;
    double nominal_diameter = 0.0;
    LengthUnit nominal_diameter_unit = LengthUnit::Millimeter;
    double length = 0.0;
    LengthUnit length_unit = LengthUnit::Millimeter;
    std::string head_style;
    std::string drive_style;
    std::string material;
    std::string finish;
};

struct McMasterPartInput {
    std::string part_number;
    std::string product_url;
    std::string title;
    std::string manufacturer;
    std::string manufacturer_part_no;
    std::string cad_download_url;
    std::string identity_recorded_at_utc;
    bool identity_user_confirmed = false;
    ComponentKind kind = ComponentKind::Purchased;
    PurchaseUnit purchase_unit = PurchaseUnit::Each;
    std::vector<std::string> category_path;
    std::vector<std::string> tags;
    std::vector<Attribute> specifications;
    std::vector<ObservedOffer> offers;
    std::optional<FastenerMetadataInput> fastener;
    std::optional<RegisteredLocalAsset> downloaded_step;
};

// These factories create the same canonical ComponentDefinition consumed by
// instances, the object tree, BOM aggregation, persistence, and render loading.
bool make_amazon_definition(const AmazonPartInput& input,
                            ComponentDefinition* out,
                            std::string* error = nullptr);
bool make_mcmaster_definition(const McMasterPartInput& input,
                              ComponentDefinition* out,
                              std::string* error = nullptr);

struct ProcurementOrderInput {
    Id instance = kInvalidId;
    double quantity = 1.0;
    ProcurementStatus status = ProcurementStatus::Planned;
    std::string quote_or_order_no;
    std::string ordered_at_utc;
    std::string expected_delivery;
    std::string delivered_at_utc;
    std::string tracking;
    double unit_price = 0.0;
    std::string currency;
    std::string notes;
};

// Supplier and SKU are copied from the canonical definition so order records
// cannot silently drift away from the BOM identity they satisfy.
bool make_procurement_record(const ComponentDefinition& definition,
                             Id record_id,
                             const ProcurementOrderInput& input,
                             ProcurementRecord* out,
                             std::string* error = nullptr);

std::string amazon_asin_from_url(const std::string& url);
std::string normalize_thread_designation(const std::string& value);
double to_millimeters(double value, LengthUnit unit);

} // namespace photon::rechner
