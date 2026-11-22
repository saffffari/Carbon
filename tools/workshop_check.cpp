// Headless check of a Workshop document (.carbon-assembly): structural
// validation, the evidence audit, and the sourced BOM, without a window.
//
//   workshop_check assembly.carbon-assembly [--bom new.csv] [--review new.md]
//                                           [--canonical new.carbon-assembly]
//
// Output files must not exist yet. Exit status is 0 only when the document is
// structurally valid; audit findings (missing prices, unverified suppliers,
// missing datasheets) are listed and do not change the status: they are facts
// about the records, not errors in the file.
#include "rechner/workshop_audit.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

using namespace photon;

static bool refuse_existing(const std::string& path) {
    std::error_code ec;
    if (std::filesystem::symlink_status(path, ec).type() == std::filesystem::file_type::not_found)
        return false;
    std::fprintf(stderr, "output exists, choose a new name: %s\n", path.c_str());
    return true;
}

int main(int argc, char** argv) {
    std::string input, bom, review, canonical;
    for (int i = 1; i < argc; ++i) {
        auto value = [&](std::string* out) {
            if (i + 1 >= argc) return false;
            *out = argv[++i];
            return true;
        };
        if (!std::strcmp(argv[i], "--bom")) { if (!value(&bom)) return 2; }
        else if (!std::strcmp(argv[i], "--review")) { if (!value(&review)) return 2; }
        else if (!std::strcmp(argv[i], "--canonical")) { if (!value(&canonical)) return 2; }
        else if (input.empty()) input = argv[i];
        else return 2;
    }
    if (input.empty()) {
        std::fprintf(stderr, "usage: workshop_check assembly.carbon-assembly [--bom new.csv] "
                             "[--review new.md] [--canonical new.carbon-assembly]\n");
        return 2;
    }
    rechner::AssemblyDocument doc;
    std::string error;
    if (!rechner::AssemblyDocument::load(input, &doc, &error)) {
        std::fprintf(stderr, "cannot load %s: %s\n", input.c_str(), error.c_str());
        return 1;
    }
    const rechner::WorkshopReport report = rechner::audit_workshop(doc);
    std::printf("%s\n%zu definitions, %zu instances, %zu BOM lines\n", doc.name.c_str(),
                doc.definitions.size(), doc.instances.size(), report.bom.lines.size());
    std::printf("structure: %s\n", report.document.ok() ? "valid" : report.document.summary().c_str());
    for (const rechner::BomLine& line : report.bom.lines) {
        char price[64];
        if (line.price_known)
            std::snprintf(price, sizeof price, "%.4f %s", line.unit_price, line.currency.c_str());
        else std::snprintf(price, sizeof price, "QUOTE REQUIRED");
        std::printf("  %5.0f x %-58.58s %-10s %-12s %s%s\n", line.piece_quantity,
                    line.description.c_str(), line.supplier.c_str(), line.sku.c_str(), price,
                    line.verified ? "" : "  [verify source]");
    }
    for (const rechner::CurrencyTotal& total : report.bom.totals)
        std::printf("priced lines total: %.2f %s\n", total.amount, total.currency.c_str());
    std::printf("%zu BOM notes, %zu audit findings\n", report.bom.issues.size(),
                report.issues.size());

    if (!bom.empty()) {
        if (refuse_existing(bom)) return 1;
        if (!rechner::write_rfq_csv(bom, report.bom, {}, &error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
    }
    if (!review.empty()) {
        if (refuse_existing(review)) return 1;
        std::ofstream file(review);
        file << rechner::workshop_report_markdown(doc, report);
        file.close();
        if (file.fail()) {
            std::fprintf(stderr, "cannot write %s\n", review.c_str());
            return 1;
        }
    }
    if (!canonical.empty()) {
        if (refuse_existing(canonical)) return 1;
        if (!doc.save(canonical, &error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
    }
    return report.document.ok() ? 0 : 1;
}
