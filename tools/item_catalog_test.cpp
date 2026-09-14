#include "item_catalog.hpp"
#include "item_browser.hpp"

#include <sqlite3.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>

using namespace photon::item24;

static int checks = 0;
static int failures = 0;

#define CHECK(expr, msg)                                                                     \
    do {                                                                                     \
        ++checks;                                                                            \
        if (!(expr)) {                                                                       \
            ++failures;                                                                      \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__);                    \
        }                                                                                    \
    } while (0)

static bool exec(sqlite3* db, const char* sql) {
    char* err = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        std::fprintf(stderr, "sqlite fixture: %s\n", err ? err : "unknown");
        sqlite3_free(err);
        return false;
    }
    return true;
}

int main() {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path db_path =
        std::filesystem::temp_directory_path() /
        ("carbon-item-catalog-" + std::to_string(nonce) + ".sqlite3");

    sqlite3* fixture = nullptr;
    CHECK(sqlite3_open(db_path.string().c_str(), &fixture) == SQLITE_OK,
          "create temporary catalog");
    const char* schema =
        "CREATE TABLE catalog_search("
        " definition_id TEXT PRIMARY KEY, supplier TEXT, part_number TEXT,"
        " name TEXT, category TEXT, searchable_text TEXT,"
        " asset_count INTEGER, importable_asset_count INTEGER, ambiguous INTEGER);"
        "CREATE TABLE asset_search("
        " asset_id TEXT PRIMARY KEY, definition_id TEXT, format TEXT, archive TEXT,"
        " member TEXT, path TEXT, sha256 TEXT, uri TEXT,"
        " source_local_path TEXT, importable INTEGER, exact_cad INTEGER);"
        "INSERT INTO catalog_search VALUES"
        " ('item24:0063000','item24','0063000','Profile 8 40x40','Profiles',"
        "  '0063000 profile 8 40x40 aluminium',2,1,0),"
        " ('item24:0064001','item24','0064001','Automatic Fastener 8','Connectors',"
        "  '0064001 automatic fastener 8 connector',1,0,1),"
        " ('item24:0099999','item24','0099999','100% Guard','Panels',"
        "  '0099999 100% guard panel',0,0,0);"
        "INSERT INTO asset_search VALUES"
        " ('asset:par','item24:0063000','par','Data_Master_files.zip','0063000.par','',"
        "  'aaa','archive://master/0063000.par','/tmp/master.zip',0,1),"
        " ('asset:step','item24:0063000','step','','','/tmp/0063000.step',"
        "  'bbb','file:///tmp/0063000.step','/tmp/0063000.step',1,1),"
        " ('asset:fastener','item24:0064001','par','Data_Master_files.zip',"
        "  '0064001.par','','ccc','archive://master/0064001.par','/tmp/master.zip',0,1);";
    CHECK(fixture && exec(fixture, schema), "populate catalog fixture");
    if (fixture) sqlite3_close(fixture);

    std::string err;
    ItemCatalog catalog;
    CHECK(catalog.open(db_path.string(), &err), "open valid read-only catalog");
    CHECK(catalog.is_open(), "catalog reports open");
    CHECK(catalog.item_count(&err) == 3, "catalog item count");

    const auto cats = catalog.categories(&err);
    CHECK(cats.size() == 3, "three categories");
    CHECK(cats.size() >= 3 && cats[0] == "Connectors" && cats[1] == "Panels" &&
              cats[2] == "Profiles",
          "categories sort case-insensitively");

    CatalogQuery q;
    auto rows = catalog.search(q, &err);
    CHECK(rows.size() == 3, "empty search returns all rows");

    q.text = "40x40";
    rows = catalog.search(q, &err);
    CHECK(rows.size() == 1 && rows[0].part_number == "0063000",
          "search matches normalized searchable text");
    CHECK(rows[0].asset_count == 2 && rows[0].importable_asset_count == 1,
          "search exposes CAD availability");

    q.text = "%";
    rows = catalog.search(q, &err);
    CHECK(rows.size() == 1 && rows[0].part_number == "0099999",
          "LIKE wildcard characters are treated literally");

    q = CatalogQuery{};
    q.require_importable_asset = true;
    rows = catalog.search(q, &err);
    CHECK(rows.size() == 1 && rows[0].part_number == "0063000",
          "importable-CAD filter");

    q = CatalogQuery{};
    q.category = "Connectors";
    rows = catalog.search(q, &err);
    CHECK(rows.size() == 1 && rows[0].ambiguous, "category and ambiguity");

    q = CatalogQuery{};
    q.limit = 1;
    q.offset = 1;
    rows = catalog.search(q, &err);
    CHECK(rows.size() == 1 && rows[0].part_number == "0064001",
          "deterministic pagination");

    const auto cad = catalog.assets("item24:0063000", &err);
    CHECK(cad.size() == 2, "lazy asset query");
    CHECK(cad.size() >= 2 && cad[0].asset_id == "asset:step" &&
              cad[0].uri == "file:///tmp/0063000.step" &&
              cad[0].source_local_path == "/tmp/0063000.step" &&
              cad[0].format == "step" && cad[0].importable &&
              cad[0].exact_cad && cad[1].format == "par" && !cad[1].importable,
          "importable exact CAD sorts first without hiding native CAD");

    ItemBrowser browser(1);
    CHECK(browser.bind(&catalog, &err), "bind browser to open catalog");
    CHECK(browser.page_size() == 1 && browser.page_number() == 1 &&
              browser.rows().size() == 1 && browser.can_next() &&
              !browser.can_previous(),
          "browser requests one bounded page plus look-ahead");
    browser.select(browser.rows()[0].definition_id);
    CHECK(browser.selected_row() &&
              browser.selected_row()->definition_id == "item24:0099999",
          "browser selection uses stable definition id");
    CHECK(browser.next_page(&err) && browser.page_number() == 2 &&
              browser.can_previous() && browser.selected_row() == nullptr,
          "browser pages without rebinding selection to another row");
    CHECK(browser.previous_page(&err) && browser.page_number() == 1 &&
              browser.selected_row() != nullptr,
          "browser previous page restores visible selection");
    BrowserFilters filters;
    filters.ready_cad_only = true;
    CHECK(browser.set_filters(filters, &err) && browser.offset() == 0 &&
              browser.rows().size() == 1 && !browser.can_next() &&
              browser.rows()[0].part_number == "0063000",
          "browser filters reset pagination and bound the result window");

    ItemCatalog moved = std::move(catalog);
    CHECK(!catalog.is_open() && moved.is_open() && moved.item_count(&err) == 3,
          "catalog move preserves ownership");
    moved.close();
    CHECK(!moved.is_open(), "catalog close");

    ItemCatalog missing;
    err.clear();
    CHECK(!missing.open(db_path.string() + ".missing", &err) && !err.empty(),
          "missing catalog reports error");

    // Test-created path only.
    std::error_code remove_error;
    std::filesystem::remove(db_path, remove_error);
    CHECK(!remove_error, "remove temporary catalog");

    std::printf("item_catalog_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
