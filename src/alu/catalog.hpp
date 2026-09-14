#pragma once
// The aluprofile parts catalog (ALUFRAME.md). Vendor data — article numbers,
// prices, weights — references the item Industrietechnik shop so BOMs are
// directly orderable. Geometry parameters drive our representative T-slot
// section generator; they are ours and deliberately NOT item's manufacturing
// drawing. Loaded from data/aluprofile/catalog.json (schema
// 2photon.aluframe-catalog/v1); it's a text file — extend it, don't hardcode.
#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace photon::alu {

// A T-slot extrusion profile (the cross-section a rail is made of).
struct AluProfileSpec {
    std::string key;        // catalog id, e.g. "item-8-4040"
    std::string name;       // display, e.g. "PROFILE 8 40X40"
    std::string article_no; // vendor article, e.g. "0.0.026.03" ("" = unknown)
    bool verified = false;  // article number checked against the vendor shop
    double price_eur_m = 0.0;  // 0 = unknown
    std::string product_url;
    std::string price_captured_at_utc, price_region;
    std::string technical_drawing_url;
    double weight_kg_m = 0.0;  // published kg/m (BOM mass); 0 = unknown
    int line = 8;              // slot family (5/6/8)
    double w_mm = 40.0, h_mm = 40.0;
    // Section parameters (representative Line-8 shape, see section.cpp):
    double slot_mm = 8.0;      // nominal slot opening
    double throat_mm = 2.0;    // depth of the narrow throat below the surface
    double cavity_w_mm = 14.0; // T-cavity width
    double cavity_d_mm = 9.5;  // T-cavity depth below the throat
    double corner_r_mm = 2.0;  // outer corner radius
    double bore_mm = 6.8;      // core bore diameter (0 = none)
    std::vector<double> slots_x; // slot centers along the top/bottom faces (x)
    std::vector<double> slots_y; // slot centers along the left/right faces (y)
    std::vector<glm::dvec2> bores; // core bore centers
};

// A connector or hardware part (bracket set, fastening set, T-nut, cap, screw).
struct AluPartSpec {
    std::string key;
    std::string name;
    std::string article_no;
    bool verified = false;
    double price_eur = 0.0; // 0 = unknown
    std::string kind;       // "angle-set" | "fastening-set" | "tnut" | "cap" | "screw"
    std::string thread;     // "M4".."M8" where applicable
    int line = 8;           // slot family the part fits
    // Representative dims for solid generation (angle-set legs/thickness, cap
    // thickness ...). Unused entries stay 0.
    double a_mm = 0.0, b_mm = 0.0, t_mm = 0.0;
    std::string includes;   // human note: what the set already contains
};

struct AluCatalog {
    std::string schema;
    std::string vendor;      // "item Industrietechnik (item24.com)"
    std::string order_hint;  // how to order with the exported CSV
    std::vector<AluProfileSpec> profiles;
    std::vector<AluPartSpec> parts;

    const AluProfileSpec* profile(const std::string& key) const;
    const AluPartSpec* part(const std::string& key) const;
    // First part of `kind` matching the profile line (and thread when given).
    const AluPartSpec* find(const std::string& kind, int line,
                            const std::string& thread = {}) const;

    static bool load(const std::string& path, AluCatalog* out, std::string* err);
};

// data/aluprofile/catalog.json resolved against the checkout (PHOTON_DATA_DIR).
std::string default_catalog_path();

// ISO 273-flavored clearance-hole → thread guess ("M6"), "" when no match.
// The full first-party thread table is GEOMETRY.md P6; this is the narrow
// mount-bolt subset and must fold into that table when it lands.
const char* guess_thread(double hole_dia_mm);

} // namespace photon::alu
