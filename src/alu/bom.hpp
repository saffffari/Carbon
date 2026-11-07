#pragma once
// Bill of materials (ALUFRAME.md): aggregate an AluDoc against the catalog
// into orderable lines — cut rails grouped by (profile, length), connector
// sets counted, T-nut + screw per mount bolt. CSV pastes into the vendor's
// quick-order; the Markdown cut list is for humans (with VERIFY marks on
// unchecked article numbers).
#include "doc.hpp"

#include <string>
#include <vector>

namespace photon::alu {

struct BomLine {
    std::string article_no; // "" = no catalog entry / user must source
    std::string desc;
    std::string product_url, price_captured_at_utc, price_region;
    int qty = 0;
    double cut_mm = 0.0;    // per-piece cut length; 0 for non-profile lines
    double price_eur = 0.0; // line total; 0 = unknown
    double weight_kg = 0.0; // line total; 0 = unknown
    bool verified = false;
    std::string function;   // record tag shared by the line's pieces ("" = untagged)
};

struct Bom {
    std::vector<BomLine> lines;
    double total_eur = 0.0;   // over lines with known prices
    double total_kg = 0.0;    // over lines with known weights
    int unknown_prices = 0;   // lines with no price data
    int unverified = 0;       // lines whose article number needs checking
};

Bom make_bom(const AluDoc& doc, const AluCatalog& cat);

// `article_no;qty;description;cut_mm;verified` — semicolon-separated, one
// line per BOM entry, quick-order friendly.
bool write_bom_csv(const std::string& path, const Bom& bom, std::string* err);

// Human cut list: table, totals, VERIFY warnings, the catalog's order hint.
bool write_bom_md(const std::string& path, const Bom& bom, const AluCatalog& cat,
                  const std::string& title, std::string* err);

} // namespace photon::alu
