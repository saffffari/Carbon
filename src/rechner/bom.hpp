#pragma once

#include "document.hpp"

#include <string>
#include <vector>

namespace photon::rechner {

struct BomLine {
    std::string definition_key;
    std::string supplier;
    std::string sku;
    std::string description;
    std::string product_url;
    PurchaseUnit purchase_unit = PurchaseUnit::Each;
    double piece_quantity = 0.0;
    double cut_length_mm = 0.0;       // per piece, when exact cuts are grouped
    double required_length_mm = 0.0;  // total linear stock including allowances
    double purchase_quantity = 0.0;   // in purchase_unit (m/mm/each/set)
    double unit_price = 0.0;
    double line_total = 0.0;
    std::string currency;
    std::string price_captured_at_utc;
    double ordered_quantity = 0.0;
    double delivered_quantity = 0.0;
    std::string expected_delivery;
    bool verified = false;
    bool price_known = false;
};

struct CurrencyTotal {
    std::string currency;
    double amount = 0.0;
};

struct BomReport {
    std::vector<BomLine> lines;
    std::vector<CurrencyTotal> totals;
    std::vector<std::string> issues;
};

struct BomOptions {
    bool include_disabled = false;
    double cut_group_tolerance_mm = 0.1;
};

BomReport make_bom(const AssemblyDocument& doc, const BomOptions& options = {});

struct RfqOptions {
    // Empty exports every supplier; otherwise only the exact normalized
    // supplier key (for example "item24") is written.
    std::string supplier;
};

// Supplier-neutral request-for-quote/estimate handoff. Each row retains
// supplier, SKU, source URL, dated price snapshot, and known delivery state;
// no vendor quote is claimed and no live order is made.
bool write_rfq_csv(const std::string& path, const BomReport& report,
                   const RfqOptions& options = {}, std::string* err = nullptr);

// Compatibility alias for older callers. New UI should say RFQ or estimate.
bool write_quote_csv(const std::string& path, const BomReport& report,
                     std::string* err = nullptr);

} // namespace photon::rechner
