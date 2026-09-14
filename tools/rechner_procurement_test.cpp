// Headless contract test for explicitly user-curated Amazon/McMaster records,
// timestamped offer snapshots, local checksum-backed CAD, canonical BOM
// identity, and delivery/order state. No GUI or network client is involved.
#include "rechner/bom.hpp"
#include "rechner/procurement.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace photon::rechner;

static int checks = 0;
static int fails = 0;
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

static const Attribute* attribute(const ComponentDefinition& definition,
                                  const std::string& key) {
    for (const Attribute& value : definition.attributes)
        if (value.key == key) return &value;
    return nullptr;
}

struct TemporaryDirectory {
    std::filesystem::path path;
    ~TemporaryDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

int main() {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    TemporaryDirectory temporary{
        std::filesystem::temp_directory_path() /
        ("carbon-rechner-procurement-" + std::to_string(nonce))};
    std::filesystem::create_directories(temporary.path);
    std::string error;

    const std::filesystem::path abc = temporary.path / "abc.obj";
    { std::ofstream output(abc, std::ios::binary); output << "abc"; }
    std::string digest;
    CHECK(file_sha256(abc, &digest, &error), error.c_str());
    CHECK(digest == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "SHA-256 matches the standard abc test vector");

    RegisteredLocalAsset amazon_proxy;
    CHECK(register_local_asset(
              abc, temporary.path / "cache",
              LocalAssetOptions{false, "user-authored visual proxy",
                                "2026-08-10T18:00:00Z"},
              &amazon_proxy, &error),
          error.c_str());
    CHECK(amazon_proxy.geometry.format == "obj" &&
              !amazon_proxy.geometry.exact_cad &&
              std::filesystem::is_regular_file(amazon_proxy.materialized_path),
          "Amazon proxy is checksummed and materialized without claiming exact CAD");
    RegisteredLocalAsset invalid_exact;
    CHECK(!register_local_asset(
              abc, temporary.path / "cache",
              LocalAssetOptions{true, "incorrect exact claim", "2026-08-10T18:00:00Z"},
              &invalid_exact, &error),
          "mesh attachment cannot be mislabeled as exact CAD");

    const std::filesystem::path step = temporary.path / "selected-download.stp";
    {
        std::ofstream output(step, std::ios::binary);
        output << "ISO-10303-21;\nHEADER;\nENDSEC;\nDATA;\nENDSEC;\n"
                  "END-ISO-10303-21;\n";
    }
    RegisteredLocalAsset mcmaster_step;
    CHECK(register_mcmaster_step(
              step, temporary.path / "cache", "user-selected McMaster STEP download",
              "2026-08-10T18:05:00Z", &mcmaster_step, &error),
          error.c_str());
    CHECK(mcmaster_step.geometry.format == "step" &&
              mcmaster_step.geometry.exact_cad &&
              mcmaster_step.geometry.sha256.size() == 64 &&
              std::filesystem::is_regular_file(mcmaster_step.materialized_path),
          "one selected McMaster STEP is exact, hashed, and materialized");
    RegisteredLocalAsset same_step;
    CHECK(register_mcmaster_step(
              step, temporary.path / "cache", "user-selected McMaster STEP download",
              "2026-08-10T18:05:00Z", &same_step, &error) &&
              same_step.materialized_path == mcmaster_step.materialized_path,
          "content-addressed McMaster materialization is idempotent");
    CHECK(!register_mcmaster_step(
              abc, temporary.path / "cache", "not STEP", "2026-08-10T18:05:00Z",
              &same_step, &error),
          "McMaster registration refuses non-STEP input");
    CHECK(same_step.geometry.uri.empty(), "failed STEP registration clears stale output");

    AmazonPartInput amazon;
    amazon.product_url = "https://www.amazon.com/dp/B0D3SIGN42?th=1";
    amazon.title = "TEST-ONLY FOUR-PACK SENSOR BRACKET";
    amazon.selected_variant = "black / 20 mm";
    amazon.pack_quantity = 4;
    amazon.identity_recorded_at_utc = "2026-08-10T18:10:00Z";
    amazon.identity_user_confirmed = true;
    amazon.kind = ComponentKind::Connector;
    amazon.attached_geometry = amazon_proxy;
    amazon.specifications.push_back(
        Attribute{"mount.spacing", "Mount spacing", {}, 20.0, "mm", true});
    amazon.offers.push_back(ObservedOffer{
        19.96, "usd", 1.0, "TEST SELLER", "US", "shown in stock",
        "2026-08-10T18:11:00Z", amazon.product_url});

    ComponentDefinition amazon_definition;
    CHECK(make_amazon_definition(amazon, &amazon_definition, &error), error.c_str());
    CHECK(amazon_definition.key == "amazon:B0D3SIGN42" &&
              amazon_definition.supplier_part.sku == "B0D3SIGN42" &&
              amazon_definition.purchase_unit == PurchaseUnit::Set,
          "ASIN is canonical and a multi-item listing remains a purchase set");
    const Attribute* pack = attribute(amazon_definition, "amazon.pack_quantity");
    const Attribute* seller = attribute(amazon_definition, "procurement.offer.0.seller");
    CHECK(pack && pack->has_number && near(pack->number, 4.0) && seller &&
              seller->text == "TEST SELLER",
          "variant pack and observed offer metadata remain attached to the definition");
    CHECK(amazon_definition.prices.size() == 1 &&
              amazon_definition.prices[0].captured_at_utc == "2026-08-10T18:11:00Z" &&
              amazon_definition.prices[0].availability == "shown in stock",
          "Amazon price and availability are dated observations");
    CHECK(!amazon_definition.geometry.exact_cad &&
              amazon_definition.geometry.sha256 == amazon_proxy.geometry.sha256,
          "Amazon proxy provenance reaches canonical geometry without authority inflation");

    AmazonPartInput mismatched = amazon;
    mismatched.asin = "B000000000";
    CHECK(!make_amazon_definition(mismatched, &amazon_definition, &error),
          "conflicting URL and entered ASIN are rejected");
    AmazonPartInput undated = amazon;
    undated.offers[0].observed_at_utc.clear();
    CHECK(!make_amazon_definition(undated, &amazon_definition, &error),
          "undated Amazon price observations are rejected");
    CHECK(make_amazon_definition(amazon, &amazon_definition, &error), error.c_str());

    McMasterPartInput mcmaster;
    mcmaster.part_number = "91251a540";
    mcmaster.product_url = "https://www.mcmaster.com/91251A540";
    mcmaster.title = "TEST-ONLY USER-SELECTED SOCKET SCREW";
    mcmaster.cad_download_url =
        "https://www.mcmaster.com/mvC/contents/gfx/large/test.step";
    mcmaster.identity_recorded_at_utc = "2026-08-10T18:12:00Z";
    mcmaster.identity_user_confirmed = true;
    mcmaster.downloaded_step = mcmaster_step;
    mcmaster.fastener = FastenerMetadataInput{
        " m6 x 1 ", PortGender::Male, 6.0, LengthUnit::Millimeter,
        0.5, LengthUnit::Inch, "socket", "hex", "test stainless", "plain"};
    mcmaster.offers.push_back(ObservedOffer{
        1.25, "USD", 1.0, "McMaster-Carr", "US", "user-recorded listing",
        "2026-08-10T18:13:00Z", mcmaster.product_url});

    ComponentDefinition mcmaster_definition;
    CHECK(make_mcmaster_definition(mcmaster, &mcmaster_definition, &error),
          error.c_str());
    CHECK(mcmaster_definition.key == "mcmaster:91251A540" &&
              mcmaster_definition.supplier_part.sku == "91251A540" &&
              mcmaster_definition.kind == ComponentKind::Fastener,
          "McMaster identity remains supplier-native and namespaced");
    const Attribute* thread = attribute(mcmaster_definition, "fastener.thread");
    const Attribute* length = attribute(mcmaster_definition, "fastener.length_mm");
    CHECK(thread && thread->text == "M6x1" && length && length->has_number &&
              near(length->number, 12.7),
          "user-entered thread and inch dimensions normalize deterministically");
    CHECK(mcmaster_definition.ports.size() == 1 &&
              mcmaster_definition.ports[0].interface_key == "thread:M6x1" &&
              near(mcmaster_definition.ports[0].diameter_mm, 6.0),
          "normalized fastener metadata creates a typed smart-snap port");
    CHECK(mcmaster_definition.geometry.exact_cad &&
              mcmaster_definition.geometry.sha256 == mcmaster_step.geometry.sha256,
          "registered McMaster STEP reaches canonical exact geometry");

    AssemblyDocument document;
    document.name = "PROCUREMENT ADAPTER TEST";
    document.definitions = {amazon_definition, mcmaster_definition};
    ComponentInstance amazon_instance;
    amazon_instance.id = document.take_id();
    amazon_instance.definition_key = amazon_definition.key;
    amazon_instance.name = "SENSOR BRACKET PACK";
    document.instances.push_back(amazon_instance);
    ComponentInstance screw_instances;
    screw_instances.id = document.take_id();
    screw_instances.definition_key = mcmaster_definition.key;
    screw_instances.name = "SOCKET SCREWS";
    screw_instances.quantity = 2.0;
    document.instances.push_back(screw_instances);

    ProcurementOrderInput shipment;
    shipment.instance = amazon_instance.id;
    shipment.quantity = 1.0;
    shipment.status = ProcurementStatus::Shipped;
    shipment.quote_or_order_no = "USER-ORDER-1";
    shipment.ordered_at_utc = "2026-08-10T18:20:00Z";
    shipment.expected_delivery = "2026-08-12";
    shipment.tracking = "USER-TRACKING";
    shipment.unit_price = 19.96;
    shipment.currency = "usd";
    ProcurementRecord order;
    CHECK(make_procurement_record(amazon_definition, document.take_id(), shipment,
                                  &order, &error),
          error.c_str());
    CHECK(order.definition_key == amazon_definition.key && order.supplier == "amazon" &&
              order.sku == "B0D3SIGN42" && order.currency == "USD",
          "order copies canonical BOM identity instead of accepting a second SKU");
    document.procurement.push_back(order);
    const ValidationResult validation = document.validate();
    CHECK(validation.ok(), validation.summary().c_str());

    const BomReport bom = make_bom(document);
    const BomLine* amazon_line = nullptr;
    const BomLine* mcmaster_line = nullptr;
    for (const BomLine& line : bom.lines) {
        if (line.definition_key == amazon_definition.key) amazon_line = &line;
        if (line.definition_key == mcmaster_definition.key) mcmaster_line = &line;
    }
    CHECK(amazon_line && amazon_line->supplier == "amazon" &&
              amazon_line->sku == "B0D3SIGN42" &&
              amazon_line->purchase_unit == PurchaseUnit::Set &&
              near(amazon_line->ordered_quantity, 1.0) &&
              amazon_line->expected_delivery == "2026-08-12",
          "Amazon offer pack and shipment state reach the canonical BOM");
    CHECK(mcmaster_line && mcmaster_line->supplier == "mcmaster" &&
              mcmaster_line->sku == "91251A540" &&
              near(mcmaster_line->purchase_quantity, 2.0),
          "McMaster selected part aggregates under its canonical supplier identity");

    ProcurementOrderInput incomplete_delivery = shipment;
    incomplete_delivery.status = ProcurementStatus::Delivered;
    incomplete_delivery.delivered_at_utc.clear();
    CHECK(!make_procurement_record(amazon_definition, 99, incomplete_delivery,
                                   &order, &error),
          "delivered state cannot be recorded without an actual delivery timestamp");

    std::printf("rechner_procurement_test: %d checks, %d failures\n", checks, fails);
    return fails == 0 ? 0 : 1;
}
