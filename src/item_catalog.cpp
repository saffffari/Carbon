#include "item_catalog.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace photon::item24 {
namespace {

class Statement {
public:
    ~Statement() {
        if (stmt_) sqlite3_finalize(stmt_);
    }
    sqlite3_stmt** out() { return &stmt_; }
    sqlite3_stmt* get() const { return stmt_; }

private:
    sqlite3_stmt* stmt_ = nullptr;
};

std::string sqlite_error(sqlite3* db, const std::string& context) {
    return context + ": " + (db ? sqlite3_errmsg(db) : "catalog is not open");
}

const char* text_column(sqlite3_stmt* stmt, int column) {
    const unsigned char* value = sqlite3_column_text(stmt, column);
    return value ? reinterpret_cast<const char*>(value) : "";
}

bool prepare(sqlite3* db, const char* sql, Statement* stmt, std::string* err) {
    if (sqlite3_prepare_v2(db, sql, -1, stmt->out(), nullptr) == SQLITE_OK) return true;
    if (err) *err = sqlite_error(db, "catalog query prepare failed");
    return false;
}

std::string like_pattern(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('%');
    for (const char c : text) {
        if (c == '\\' || c == '%' || c == '_') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('%');
    return out;
}

bool finish(sqlite3* db, int rc, std::string* err) {
    if (rc == SQLITE_DONE) return true;
    if (err) *err = sqlite_error(db, "catalog query failed");
    return false;
}

} // namespace

ItemCatalog::~ItemCatalog() { close(); }

ItemCatalog::ItemCatalog(ItemCatalog&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)), path_(std::move(other.path_)) {}

ItemCatalog& ItemCatalog::operator=(ItemCatalog&& other) noexcept {
    if (this == &other) return *this;
    close();
    db_ = std::exchange(other.db_, nullptr);
    path_ = std::move(other.path_);
    return *this;
}

bool ItemCatalog::open(const std::string& path, std::string* err) {
    close();
    sqlite3* opened = nullptr;
    const int flags = SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX | SQLITE_OPEN_URI;
    const int rc = sqlite3_open_v2(path.c_str(), &opened, flags, nullptr);
    if (rc != SQLITE_OK) {
        if (err) *err = sqlite_error(opened, "cannot open item catalog " + path);
        if (opened) sqlite3_close_v2(opened);
        return false;
    }
    db_ = opened;
    sqlite3_busy_timeout(db_, 1000);

    // Fail at the boundary with a useful message instead of letting the
    // browser discover a stale/foreign schema several interactions later.
    Statement check;
    constexpr const char* kCheck =
        "SELECT definition_id, supplier, part_number, name, category, "
        "searchable_text, asset_count, importable_asset_count, ambiguous "
        "FROM catalog_search LIMIT 0";
    if (!prepare(db_, kCheck, &check, err)) {
        close();
        if (err && err->find("catalog_search") == std::string::npos)
            *err += " (expected item24 catalog_search schema)";
        return false;
    }
    Statement asset_check;
    constexpr const char* kAssetCheck =
        "SELECT asset_id, definition_id, format, archive, member, path, "
        "sha256, uri, source_local_path, importable, exact_cad "
        "FROM asset_search LIMIT 0";
    if (!prepare(db_, kAssetCheck, &asset_check, err)) {
        close();
        if (err && err->find("asset_search") == std::string::npos)
            *err += " (expected item24 asset_search schema)";
        return false;
    }
    path_ = path;
    return true;
}

void ItemCatalog::close() {
    if (db_) sqlite3_close_v2(db_);
    db_ = nullptr;
    path_.clear();
}

std::int64_t ItemCatalog::item_count(std::string* err) const {
    if (!db_) {
        if (err) *err = "catalog is not open";
        return -1;
    }
    Statement stmt;
    if (!prepare(db_, "SELECT count(*) FROM catalog_search", &stmt, err)) return -1;
    const int rc = sqlite3_step(stmt.get());
    if (rc != SQLITE_ROW) {
        finish(db_, rc, err);
        return -1;
    }
    const std::int64_t result = sqlite3_column_int64(stmt.get(), 0);
    if (!finish(db_, sqlite3_step(stmt.get()), err)) return -1;
    return result;
}

std::vector<std::string> ItemCatalog::categories(std::string* err) const {
    std::vector<std::string> result;
    if (!db_) {
        if (err) *err = "catalog is not open";
        return result;
    }
    Statement stmt;
    constexpr const char* kSql =
        "SELECT DISTINCT category FROM catalog_search "
        "WHERE category <> '' ORDER BY category COLLATE NOCASE";
    if (!prepare(db_, kSql, &stmt, err)) return result;
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW)
        result.emplace_back(text_column(stmt.get(), 0));
    if (!finish(db_, rc, err)) result.clear();
    return result;
}

std::vector<CatalogItem> ItemCatalog::search(const CatalogQuery& query,
                                             std::string* err) const {
    std::vector<CatalogItem> result;
    if (!db_) {
        if (err) *err = "catalog is not open";
        return result;
    }
    Statement stmt;
    constexpr const char* kSql =
        "SELECT definition_id, supplier, part_number, name, category, "
        "asset_count, importable_asset_count, ambiguous "
        "FROM catalog_search "
        "WHERE (?1 = '%%' OR lower(searchable_text) LIKE lower(?1) ESCAPE '\\') "
        "AND (?2 = '' OR category = ?2) "
        "AND (?3 = 0 OR importable_asset_count > 0) "
        "ORDER BY CASE "
        "  WHEN lower(part_number) = lower(?4) THEN 0 "
        "  WHEN lower(name) = lower(?4) THEN 1 ELSE 2 END, "
        "name COLLATE NOCASE, part_number COLLATE NOCASE "
        "LIMIT ?5 OFFSET ?6";
    if (!prepare(db_, kSql, &stmt, err)) return result;

    const std::string pattern = like_pattern(query.text);
    sqlite3_bind_text(stmt.get(), 1, pattern.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt.get(), 2, query.category.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt.get(), 3, query.require_importable_asset ? 1 : 0);
    sqlite3_bind_text(stmt.get(), 4, query.text.c_str(), -1, SQLITE_TRANSIENT);
    const std::size_t bounded_limit = std::clamp<std::size_t>(query.limit, 1, 500);
    const auto max_i64 = static_cast<std::size_t>(std::numeric_limits<sqlite3_int64>::max());
    sqlite3_bind_int64(stmt.get(), 5, static_cast<sqlite3_int64>(bounded_limit));
    sqlite3_bind_int64(stmt.get(), 6,
                       static_cast<sqlite3_int64>(std::min(query.offset, max_i64)));

    result.reserve(bounded_limit);
    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        CatalogItem item;
        item.definition_id = text_column(stmt.get(), 0);
        item.supplier = text_column(stmt.get(), 1);
        item.part_number = text_column(stmt.get(), 2);
        item.name = text_column(stmt.get(), 3);
        item.category = text_column(stmt.get(), 4);
        item.asset_count = sqlite3_column_int64(stmt.get(), 5);
        item.importable_asset_count = sqlite3_column_int64(stmt.get(), 6);
        item.ambiguous = sqlite3_column_int(stmt.get(), 7) != 0;
        result.push_back(std::move(item));
    }
    if (!finish(db_, rc, err)) result.clear();
    return result;
}

std::vector<CatalogAsset> ItemCatalog::assets(const std::string& definition_id,
                                              std::string* err) const {
    std::vector<CatalogAsset> result;
    if (!db_) {
        if (err) *err = "catalog is not open";
        return result;
    }
    Statement stmt;
    constexpr const char* kSql =
        "SELECT asset_id, format, archive, member, path, sha256, uri, "
        "source_local_path, importable, exact_cad "
        "FROM asset_search WHERE definition_id = ?1 "
        "ORDER BY importable DESC, exact_cad DESC, format, member";
    if (!prepare(db_, kSql, &stmt, err)) return result;
    sqlite3_bind_text(stmt.get(), 1, definition_id.c_str(), -1, SQLITE_TRANSIENT);

    int rc = SQLITE_ROW;
    while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        CatalogAsset asset;
        asset.asset_id = text_column(stmt.get(), 0);
        asset.format = text_column(stmt.get(), 1);
        asset.archive = text_column(stmt.get(), 2);
        asset.member = text_column(stmt.get(), 3);
        asset.path = text_column(stmt.get(), 4);
        asset.sha256 = text_column(stmt.get(), 5);
        asset.uri = text_column(stmt.get(), 6);
        asset.source_local_path = text_column(stmt.get(), 7);
        asset.importable = sqlite3_column_int(stmt.get(), 8) != 0;
        asset.exact_cad = sqlite3_column_int(stmt.get(), 9) != 0;
        result.push_back(std::move(asset));
    }
    if (!finish(db_, rc, err)) result.clear();
    return result;
}

} // namespace photon::item24
