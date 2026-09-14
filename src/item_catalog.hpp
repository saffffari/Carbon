#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct sqlite3;

namespace photon::item24 {

// Lightweight row returned to the component browser. Detailed CAD/provenance
// records stay lazy and are fetched only when a row is opened or inserted.
struct CatalogItem {
    std::string definition_id;
    std::string supplier;
    std::string part_number;
    std::string name;
    std::string category;
    std::int64_t asset_count = 0;
    std::int64_t importable_asset_count = 0;
    bool ambiguous = false;
};

struct CatalogAsset {
    std::string asset_id;
    std::string format;
    std::string archive;
    std::string member;
    std::string path;
    std::string sha256;
    std::string uri;
    std::string source_local_path;
    bool importable = false;
    bool exact_cad = false;
};

struct CatalogQuery {
    std::string text;
    std::string category;
    bool require_importable_asset = false;
    std::size_t limit = 100;
    std::size_t offset = 0;
};

// Read-only SQLite catalog used by the item24 browser. Import/conversion is a
// separate offline job; Carbon never mutates the official-source index.
//
// Runtime contract:
//   catalog_search(definition_id, supplier, part_number, name, category,
//                  searchable_text, asset_count, importable_asset_count,
//                  ambiguous)
//   asset_search(asset_id, definition_id, format, archive, member, path,
//                sha256, uri, source_local_path, importable, exact_cad)
class ItemCatalog {
public:
    ItemCatalog() = default;
    ~ItemCatalog();
    ItemCatalog(const ItemCatalog&) = delete;
    ItemCatalog& operator=(const ItemCatalog&) = delete;
    ItemCatalog(ItemCatalog&& other) noexcept;
    ItemCatalog& operator=(ItemCatalog&& other) noexcept;

    bool open(const std::string& path, std::string* err = nullptr);
    void close();
    bool is_open() const { return db_ != nullptr; }
    const std::string& path() const { return path_; }

    std::int64_t item_count(std::string* err = nullptr) const;
    std::vector<std::string> categories(std::string* err = nullptr) const;
    std::vector<CatalogItem> search(const CatalogQuery& query,
                                    std::string* err = nullptr) const;
    std::vector<CatalogAsset> assets(const std::string& definition_id,
                                     std::string* err = nullptr) const;

private:
    sqlite3* db_ = nullptr;
    std::string path_;
};

} // namespace photon::item24
