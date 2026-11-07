#include "bom.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <tuple>

namespace photon::alu {

namespace {

// Cut lengths group at 0.1 mm — the vendor's cutting tolerance class.
long length_key(double mm) { return std::lround(mm * 10.0); }

void add_part_line(Bom* bom, const AluCatalog& cat, const std::string& kind, int line,
                   const std::string& thread, int qty, std::map<std::string, int>* tally) {
    const AluPartSpec* p = cat.find(kind, line, thread);
    if (p) {
        (*tally)[p->key + "|"] += qty; // mount hardware carries no function tag
        return;
    }
    // No catalog entry: emit a sourcing line so the BOM never silently drops
    // hardware (ALUFRAME.md: no silent truncation of the order).
    char buf[96];
    std::snprintf(buf, sizeof buf, "%s %d %s [NO CATALOG ENTRY — SOURCE MANUALLY]",
                  kind.c_str(), line, thread.c_str());
    for (BomLine& l : bom->lines) {
        if (l.article_no.empty() && l.desc == buf) {
            l.qty += qty;
            return;
        }
    }
    BomLine l;
    l.desc = buf;
    l.qty = qty;
    bom->lines.push_back(std::move(l));
}

} // namespace

Bom make_bom(const AluDoc& doc, const AluCatalog& cat) {
    Bom bom;

    // Preserve quoted sourcing across catalog edits. Identical cuts with
    // different supplier/price evidence remain distinct order lines.
    // The function tag is part of the key: a sliding rail is its own line
    // even when it is cut to the same length as a fixed one.
    using CutKey = std::tuple<std::string, long, std::string, std::string,
                              std::string, std::string, std::string, std::string,
                              std::string, double, double, bool, std::string>;
    std::map<CutKey, std::pair<RailSourcing, int>> cuts;
    for (const AluRail& r : doc.rails) {
        if (r.profile.empty() || !std::isfinite(r.length_mm) || r.length_mm <= 0) continue;
        const auto source = rail_sourcing(r, cat);
        const CutKey key{r.profile, length_key(r.length_mm), source.supplier, source.article_no,
                         source.name, source.product_url, source.catalog_revision,
                         source.price_captured_at_utc, source.price_region,
                         source.price_eur_m, source.weight_kg_m, source.verified,
                         r.function};
        auto& entry = cuts[key];
        entry.first = source;
        ++entry.second;
    }
    for (const auto& [key, entry] : cuts) {
        const auto& [source, qty] = entry;
        const double len = (double)std::get<1>(key) / 10.0;
        BomLine l;
        l.qty = qty;
        l.cut_mm = len;
        l.function = std::get<12>(key);
        if (!source.name.empty()) {
            l.article_no = source.article_no;
            l.verified = source.verified;
            l.product_url = source.product_url;
            l.price_captured_at_utc = source.price_captured_at_utc;
            l.price_region = source.price_region;
            char buf[96];
            std::snprintf(buf, sizeof buf, "%s, CUT %.1f MM", source.name.c_str(), len);
            l.desc = buf;
            if (source.price_eur_m > 0.0) l.price_eur = source.price_eur_m * (len / 1000.0) * qty;
            if (source.weight_kg_m > 0.0) l.weight_kg = source.weight_kg_m * (len / 1000.0) * qty;
        } else {
            l.desc = "UNKNOWN PROFILE '" + std::get<0>(key) + "'";
        }
        bom.lines.push_back(std::move(l));
    }

    // --- connectors and mount hardware --------------------------------------
    std::map<std::string, int> parts; // "catalog key|function" → qty
    for (const AluConnector& c : doc.connectors)
        if (!c.part.empty()) parts[c.part + "|" + c.function]++;
    for (const AluMount& m : doc.mounts) {
        const AluRail* r = doc.rail(m.rail);
        const AluProfileSpec* p = r ? cat.profile(r->profile) : nullptr;
        const int line = p ? p->line : 8;
        for (const AluBolt& b : m.bolts) {
            const std::string thread = !b.thread.empty() ? b.thread : guess_thread(b.dia_mm);
            if (thread.empty()) continue; // unthreadable hole: nothing orderable
            add_part_line(&bom, cat, "tnut", line, thread, 1, &parts);
            add_part_line(&bom, cat, "screw", line, thread, 1, &parts);
        }
    }
    for (const auto& [tagged, qty] : parts) {
        const size_t bar = tagged.find('|');
        const std::string key = tagged.substr(0, bar);
        const AluPartSpec* p = cat.part(key);
        BomLine l;
        l.qty = qty;
        if (bar != std::string::npos) l.function = tagged.substr(bar + 1);
        if (p) {
            l.article_no = p->article_no;
            l.verified = p->verified;
            l.desc = p->name;
            if (!p->includes.empty()) l.desc += " (" + p->includes + ")";
            if (p->price_eur > 0.0) l.price_eur = p->price_eur * qty;
        } else {
            l.desc = "UNKNOWN PART '" + key + "'";
        }
        bom.lines.push_back(std::move(l));
    }

    // --- totals --------------------------------------------------------------
    for (const BomLine& l : bom.lines) {
        if (l.price_eur > 0.0) bom.total_eur += l.price_eur;
        else bom.unknown_prices++;
        bom.total_kg += l.weight_kg;
        if (!l.verified || l.article_no.empty()) bom.unverified++;
    }
    return bom;
}

bool write_bom_csv(const std::string& path, const Bom& bom, std::string* err) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (err) *err = "cannot write " + path;
        return false;
    }
    std::fprintf(f, "article_no;qty;description;cut_mm;verified\n");
    for (const BomLine& l : bom.lines) {
        std::string desc = l.desc;
        for (char& c : desc)
            if (c == ';') c = ','; // keep the delimiter unambiguous
        if (l.cut_mm > 0.0)
            std::fprintf(f, "%s;%d;%s;%.1f;%s\n", l.article_no.c_str(), l.qty,
                         desc.c_str(), l.cut_mm, l.verified ? "yes" : "NO");
        else
            std::fprintf(f, "%s;%d;%s;;%s\n", l.article_no.c_str(), l.qty, desc.c_str(),
                         l.verified ? "yes" : "NO");
    }
    return std::fclose(f) == 0;
}

bool write_bom_md(const std::string& path, const Bom& bom, const AluCatalog& cat,
                  const std::string& title, std::string* err) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (err) *err = "cannot write " + path;
        return false;
    }
    std::fprintf(f, "# BOM — %s\n\n", title.c_str());
    std::fprintf(f, "Vendor: %s\n\n", cat.vendor.c_str());
    std::fprintf(f, "| Article | Qty | Description | Cut (mm) | Price (EUR) |\n");
    std::fprintf(f, "|---|---:|---|---:|---:|\n");
    for (const BomLine& l : bom.lines) {
        const std::string art =
            l.article_no.empty() ? "—"
                                 : l.article_no + (l.verified ? "" : " **VERIFY**");
        char cut[24] = "";
        if (l.cut_mm > 0.0) std::snprintf(cut, sizeof cut, "%.1f", l.cut_mm);
        char price[24] = "";
        if (l.price_eur > 0.0) std::snprintf(price, sizeof price, "%.2f", l.price_eur);
        std::string desc = l.desc;
        if (!l.function.empty()) {
            std::string tag = l.function;
            for (char& ch : tag) ch = (char)std::toupper((unsigned char)ch);
            desc += " \xC2\xB7 " + tag;
        }
        std::fprintf(f, "| %s | %d | %s | %s | %s |\n", art.c_str(), l.qty,
                     desc.c_str(), cut, price);
    }
    std::fprintf(f, "\n");
    if (bom.total_eur > 0.0)
        std::fprintf(f, "Known-price total: **%.2f EUR**%s\n\n", bom.total_eur,
                     bom.unknown_prices ? " (incomplete — some prices unknown)" : "");
    if (bom.total_kg > 0.0)
        std::fprintf(f, "Known profile mass: **%.2f kg**\n\n", bom.total_kg);
    if (bom.unverified)
        std::fprintf(f,
                     "**%d line(s) need article-number verification against the vendor "
                     "shop before ordering.**\n\n",
                     bom.unverified);
    for (const BomLine& l : bom.lines) if (!l.product_url.empty()) {
        std::fprintf(f, "Source %s: %s; price date: %s; region: %s.\n\n",
                     l.article_no.c_str(), l.product_url.c_str(),
                     l.price_captured_at_utc.empty() ? "UNKNOWN" : l.price_captured_at_utc.c_str(),
                     l.price_region.empty() ? "UNKNOWN" : l.price_region.c_str());
    }
    if (!cat.order_hint.empty()) std::fprintf(f, "Ordering: %s\n", cat.order_hint.c_str());
    return std::fclose(f) == 0;
}

} // namespace photon::alu
