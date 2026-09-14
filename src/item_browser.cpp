#include "item_browser.hpp"

#include <algorithm>
#include <utility>

namespace photon::item24 {

ItemBrowser::ItemBrowser(std::size_t page_size)
    : page_size_(std::clamp<std::size_t>(page_size, 1, 499)) {}

bool ItemBrowser::bind(ItemCatalog* catalog, std::string* err) {
    if (err) err->clear();
    catalog_ = catalog;
    offset_ = 0;
    rows_.clear();
    categories_.clear();
    can_next_ = false;
    if (!catalog_ || !catalog_->is_open()) {
        if (err) *err = "item catalog is not open";
        return false;
    }
    categories_ = catalog_->categories(err);
    if (err && !err->empty()) return false;
    return refresh(err);
}

bool ItemBrowser::set_filters(BrowserFilters filters, std::string* err) {
    if (err) err->clear();
    if (filters == filters_) return true;
    filters_ = std::move(filters);
    offset_ = 0;
    return refresh(err);
}

bool ItemBrowser::refresh(std::string* err) {
    if (err) err->clear();
    rows_.clear();
    can_next_ = false;
    if (!catalog_ || !catalog_->is_open()) {
        if (err) *err = "item catalog is not open";
        return false;
    }

    CatalogQuery query;
    query.text = filters_.text;
    query.category = filters_.category;
    query.require_importable_asset = filters_.ready_cad_only;
    query.limit = page_size_ + 1;
    query.offset = offset_;
    rows_ = catalog_->search(query, err);
    if (err && !err->empty()) {
        rows_.clear();
        return false;
    }
    if (rows_.size() > page_size_) {
        rows_.pop_back();
        can_next_ = true;
    }
    return true;
}

bool ItemBrowser::next_page(std::string* err) {
    if (!can_next_) return false;
    const std::size_t old_offset = offset_;
    offset_ += page_size_;
    if (refresh(err)) return true;
    offset_ = old_offset;
    return false;
}

bool ItemBrowser::previous_page(std::string* err) {
    if (!can_previous()) return false;
    const std::size_t old_offset = offset_;
    offset_ = offset_ > page_size_ ? offset_ - page_size_ : 0;
    if (refresh(err)) return true;
    offset_ = old_offset;
    return false;
}

void ItemBrowser::select(std::string definition_id) {
    selected_definition_id_ = std::move(definition_id);
}

const CatalogItem* ItemBrowser::selected_row() const {
    for (const CatalogItem& row : rows_)
        if (row.definition_id == selected_definition_id_) return &row;
    return nullptr;
}

} // namespace photon::item24
