#include "bom.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <unordered_set>

namespace photon::rechner {

namespace {

struct Aggregate {
    std::string definition_key;
    double pieces = 0.0;
    double cut_length_mm = 0.0;
    double required_length_mm = 0.0;
};

const PriceSnapshot* latest_price(const ComponentDefinition& definition,
                                  double purchase_quantity) {
    const PriceSnapshot* eligible = nullptr;
    const PriceSnapshot* fallback = nullptr;
    for (const PriceSnapshot& price : definition.prices) {
        if (!fallback || price.captured_at_utc > fallback->captured_at_utc) fallback = &price;
        if (price.minimum_quantity <= purchase_quantity &&
            (!eligible || price.captured_at_utc > eligible->captured_at_utc))
            eligible = &price;
    }
    return eligible ? eligible : fallback;
}

std::string aggregate_key(const std::string& definition_key, double cut_length_mm,
                          double tolerance_mm) {
    long long cut_key = 0;
    if (cut_length_mm > 0.0) cut_key = std::llround(cut_length_mm / tolerance_mm);
    return definition_key + "\x1f" + std::to_string(cut_key);
}

std::string csv_field(const std::string& value) {
    if (value.find_first_of(";\"\r\n") == std::string::npos) return value;
    std::string out = "\"";
    for (char c : value) {
        if (c == '\"') out += "\"\"";
        else if (c != '\r' && c != '\n') out.push_back(c);
    }
    out.push_back('\"');
    return out;
}

} // namespace

BomReport make_bom(const AssemblyDocument& doc, const BomOptions& options) {
    BomReport report;
    const double tolerance = options.cut_group_tolerance_mm > 0.0
                                 ? options.cut_group_tolerance_mm
                                 : 0.1;
    std::map<std::string, Aggregate> totals;

    auto add = [&](const std::string& definition_key, double pieces,
                   double cut_length_mm, double required_length_mm) {
        if (definition_key.empty() || (pieces <= 0.0 && required_length_mm <= 0.0)) return;
        const std::string key = aggregate_key(definition_key, cut_length_mm, tolerance);
        Aggregate& aggregate = totals[key];
        aggregate.definition_key = definition_key;
        aggregate.pieces += pieces;
        aggregate.required_length_mm += required_length_mm;
        if (cut_length_mm > 0.0)
            aggregate.cut_length_mm = std::round(cut_length_mm / tolerance) * tolerance;
    };

    for (const ComponentInstance& item : doc.instances) {
        if (!item.include_in_bom || (!item.enabled && !options.include_disabled)) continue;
        const ComponentDefinition* definition = doc.definition(item.definition_key);
        if (!definition) {
            report.issues.push_back("missing definition for instance " + std::to_string(item.id));
            continue;
        }
        const bool linear = definition->purchase_unit == PurchaseUnit::Millimeter ||
                            definition->purchase_unit == PurchaseUnit::Meter;
        const double required = linear && item.cut_length_mm > 0.0
                                    ? item.cut_length_mm * item.quantity
                                    : 0.0;
        add(item.definition_key, item.quantity, item.cut_length_mm, required);
        if (linear && item.cut_length_mm <= 0.0)
            report.issues.push_back(definition->key + " is linear stock but its instance has no cut length");
    }

    std::unordered_set<Id> consumed_routes;
    for (const Wire& wire : doc.wires) {
        const RoutedPath* route = doc.route(wire.route);
        if (!route) {
            report.issues.push_back("wire " + std::to_string(wire.id) + " has no route");
            continue;
        }
        consumed_routes.insert(route->id);
        const std::string definition_key = !wire.wire_definition.empty()
                                               ? wire.wire_definition
                                               : route->material_definition;
        add(definition_key, 0.0, 0.0,
            route_length_mm(*route) + route->cut_allowance_mm + wire.slack_mm);
    }
    for (const TensionCable& cable : doc.tension_cables) {
        if (cable.route != kInvalidId) consumed_routes.insert(cable.route);
        std::string length_error;
        const double length = tension_cable_length_mm(doc, cable, &length_error);
        if (length >= 0.0) add(cable.cable_definition, 0.0, 0.0, length);
        else report.issues.push_back("tension cable " + std::to_string(cable.id) + ": " + length_error);
        add(cable.start_hardware_definition, 1.0, 0.0, 0.0);
        add(cable.finish_hardware_definition, 1.0, 0.0, 0.0);
    }
    for (const RoutedPath& route : doc.routes) {
        if (consumed_routes.contains(route.id)) continue;
        add(route.material_definition, 0.0, 0.0,
            route_length_mm(route) + route.cut_allowance_mm);
    }

    for (const auto& [key, aggregate] : totals) {
        const ComponentDefinition* definition = doc.definition(aggregate.definition_key);
        if (!definition) {
            report.issues.push_back("BOM stock definition is missing: " + aggregate.definition_key);
            continue;
        }
        BomLine line;
        line.definition_key = definition->key;
        line.supplier = definition->supplier_part.supplier;
        line.sku = definition->supplier_part.sku;
        line.description = definition->name;
        line.product_url = definition->supplier_part.product_url;
        line.purchase_unit = definition->purchase_unit;
        line.piece_quantity = aggregate.pieces;
        line.cut_length_mm = aggregate.cut_length_mm;
        line.required_length_mm = aggregate.required_length_mm;
        switch (definition->purchase_unit) {
            case PurchaseUnit::Each:
            case PurchaseUnit::Set: line.purchase_quantity = aggregate.pieces; break;
            case PurchaseUnit::Millimeter:
                line.purchase_quantity = aggregate.required_length_mm; break;
            case PurchaseUnit::Meter:
                line.purchase_quantity = aggregate.required_length_mm / 1000.0; break;
        }
        line.verified = definition->supplier_part.verified;
        if (const PriceSnapshot* price = latest_price(*definition, line.purchase_quantity)) {
            line.unit_price = price->unit_price;
            line.line_total = line.unit_price * line.purchase_quantity;
            line.currency = price->currency;
            line.price_captured_at_utc = price->captured_at_utc;
            line.price_known = true;
        } else {
            report.issues.push_back(definition->key + " has no price snapshot");
        }
        if (line.supplier.empty() || line.sku.empty())
            report.issues.push_back(definition->key + " has no orderable supplier identity");
        if (!line.verified)
            report.issues.push_back(definition->key + " supplier identity is not verified");
        report.lines.push_back(std::move(line));
    }

    for (BomLine& line : report.lines) {
        for (const ProcurementRecord& record : doc.procurement) {
            if (record.definition_key != line.definition_key ||
                record.status == ProcurementStatus::Cancelled)
                continue;
            if (record.status == ProcurementStatus::Ordered ||
                record.status == ProcurementStatus::Shipped ||
                record.status == ProcurementStatus::Delivered)
                line.ordered_quantity += record.quantity;
            if (record.status == ProcurementStatus::Delivered)
                line.delivered_quantity += record.quantity;
            if (!record.expected_delivery.empty() &&
                (line.expected_delivery.empty() || record.expected_delivery < line.expected_delivery))
                line.expected_delivery = record.expected_delivery;
        }
    }

    std::sort(report.lines.begin(), report.lines.end(), [](const BomLine& a, const BomLine& b) {
        if (a.supplier != b.supplier) return a.supplier < b.supplier;
        if (a.sku != b.sku) return a.sku < b.sku;
        return a.cut_length_mm < b.cut_length_mm;
    });
    std::map<std::string, double> currencies;
    for (const BomLine& line : report.lines)
        if (line.price_known) currencies[line.currency] += line.line_total;
    for (const auto& [currency, amount] : currencies)
        report.totals.push_back({currency, amount});
    return report;
}

bool write_rfq_csv(const std::string& path, const BomReport& report,
                   const RfqOptions& options, std::string* err) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        if (err) *err = "cannot write " + path;
        return false;
    }
    std::fprintf(file,
                 "supplier;sku;description;purchase_qty;unit;piece_qty;cut_mm;required_mm;"
                 "unit_price;currency;price_checked;verified;ordered;delivered;expected;url\n");
    for (const BomLine& line : report.lines) {
        if (!options.supplier.empty() && line.supplier != options.supplier) continue;
        const std::string supplier = csv_field(line.supplier);
        const std::string sku = csv_field(line.sku);
        const std::string description = csv_field(line.description);
        const std::string captured = csv_field(line.price_captured_at_utc);
        const std::string expected = csv_field(line.expected_delivery);
        const std::string url = csv_field(line.product_url);
        std::fprintf(file, "%s;%s;%s;%.6g;%s;%.6g;", supplier.c_str(), sku.c_str(),
                     description.c_str(), line.purchase_quantity, to_string(line.purchase_unit),
                     line.piece_quantity);
        if (line.cut_length_mm > 0.0) std::fprintf(file, "%.3f", line.cut_length_mm);
        std::fprintf(file, ";%.3f;", line.required_length_mm);
        // An unknown price is a request for a quote, never an empty cell that
        // a spreadsheet would sum as zero.
        if (line.price_known) std::fprintf(file, "%.6g", line.unit_price);
        else std::fprintf(file, "QUOTE REQUIRED");
        std::fprintf(file, ";%s;%s;%s;%.6g;%.6g;%s;%s\n", csv_field(line.currency).c_str(),
                     captured.c_str(), line.verified ? "yes" : "NO", line.ordered_quantity,
                     line.delivered_quantity, expected.c_str(), url.c_str());
    }
    const bool ok = std::fclose(file) == 0;
    if (!ok && err) *err = "failed while closing " + path;
    return ok;
}

bool write_quote_csv(const std::string& path, const BomReport& report, std::string* err) {
    return write_rfq_csv(path, report, {}, err);
}

} // namespace photon::rechner
