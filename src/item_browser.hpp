#pragma once

#include "item_catalog.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace photon::item24 {

struct BrowserFilters {
    std::string text;
    std::string category;
    bool ready_cad_only = false;

    friend bool operator==(const BrowserFilters&, const BrowserFilters&) = default;
};

// UI-neutral, bounded state for the embedded component browser. It owns no
// catalog data and never issues an unbounded query.
class ItemBrowser {
public:
    explicit ItemBrowser(std::size_t page_size = 100);

    bool bind(ItemCatalog* catalog, std::string* err = nullptr);
    bool set_filters(BrowserFilters filters, std::string* err = nullptr);
    bool refresh(std::string* err = nullptr);
    bool next_page(std::string* err = nullptr);
    bool previous_page(std::string* err = nullptr);
    void select(std::string definition_id);

    ItemCatalog* catalog() const { return catalog_; }
    const BrowserFilters& filters() const { return filters_; }
    const std::vector<std::string>& categories() const { return categories_; }
    const std::vector<CatalogItem>& rows() const { return rows_; }
    const std::string& selected_definition_id() const { return selected_definition_id_; }
    const CatalogItem* selected_row() const;
    std::size_t page_size() const { return page_size_; }
    std::size_t offset() const { return offset_; }
    std::size_t page_number() const { return offset_ / page_size_ + 1; }
    bool can_previous() const { return offset_ != 0; }
    bool can_next() const { return can_next_; }

private:
    ItemCatalog* catalog_ = nullptr;
    std::size_t page_size_ = 100;
    std::size_t offset_ = 0;
    BrowserFilters filters_;
    std::vector<std::string> categories_;
    std::vector<CatalogItem> rows_;
    std::string selected_definition_id_;
    bool can_next_ = false;
};

} // namespace photon::item24
