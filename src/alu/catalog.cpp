#include "catalog.hpp"

#include "jsonio.hpp"

namespace photon::alu {

const AluProfileSpec* AluCatalog::profile(const std::string& key) const {
    for (const AluProfileSpec& p : profiles)
        if (p.key == key) return &p;
    return nullptr;
}

const AluPartSpec* AluCatalog::part(const std::string& key) const {
    for (const AluPartSpec& p : parts)
        if (p.key == key) return &p;
    return nullptr;
}

const AluPartSpec* AluCatalog::find(const std::string& kind, int line,
                                    const std::string& thread) const {
    for (const AluPartSpec& p : parts) {
        if (p.kind != kind || p.line != line) continue;
        if (!thread.empty() && p.thread != thread) continue;
        return &p;
    }
    return nullptr;
}

namespace {

void read_vec2s(const JValue& parent, const char* key, std::vector<glm::dvec2>* out) {
    out->clear();
    const JValue* arr = parent.get(key);
    if (!arr || !arr->is_array()) return;
    for (const JValue& e : arr->array) {
        if (e.is_array() && e.array.size() == 2 &&
            e.array[0].kind == JValue::Kind::Number &&
            e.array[1].kind == JValue::Kind::Number)
            out->push_back({e.array[0].number, e.array[1].number});
    }
}

void read_nums(const JValue& parent, const char* key, std::vector<double>* out) {
    out->clear();
    const JValue* arr = parent.get(key);
    if (!arr || !arr->is_array()) return;
    for (const JValue& e : arr->array)
        if (e.kind == JValue::Kind::Number) out->push_back(e.number);
}

} // namespace

bool AluCatalog::load(const std::string& path, AluCatalog* out, std::string* err) {
    *out = AluCatalog{};
    JValue root;
    if (!json_load_file(path, &root, err)) return false;
    if (!root.is_object()) {
        if (err) *err = path + ": root is not an object";
        return false;
    }
    out->schema = root.str("schema");
    if (out->schema != "2photon.aluframe-catalog/v1") {
        if (err) *err = path + ": unknown schema '" + out->schema + "'";
        return false;
    }
    out->vendor = root.str("vendor");
    out->order_hint = root.str("order_hint");

    if (const JValue* arr = root.get("profiles"); arr && arr->is_array()) {
        for (const JValue& j : arr->array) {
            if (!j.is_object()) continue;
            AluProfileSpec p;
            p.key = j.str("key");
            p.name = j.str("name");
            p.article_no = j.str("article_no");
            p.verified = j.flag("verified");
            p.price_eur_m = j.num("price_eur_m");
            p.product_url = j.str("product_url");
            p.price_captured_at_utc = j.str("price_captured_at_utc");
            p.price_region = j.str("price_region");
            p.technical_drawing_url = j.str("technical_drawing_url");
            p.weight_kg_m = j.num("weight_kg_m");
            p.line = (int)j.num("line", 8);
            p.w_mm = j.num("w_mm", 40.0);
            p.h_mm = j.num("h_mm", 40.0);
            p.slot_mm = j.num("slot_mm", 8.0);
            p.throat_mm = j.num("throat_mm", 2.0);
            p.cavity_w_mm = j.num("cavity_w_mm", 14.0);
            p.cavity_d_mm = j.num("cavity_d_mm", 9.5);
            p.corner_r_mm = j.num("corner_r_mm", 2.0);
            p.bore_mm = j.num("bore_mm", 0.0);
            read_nums(j, "slots_x", &p.slots_x);
            read_nums(j, "slots_y", &p.slots_y);
            read_vec2s(j, "bores", &p.bores);
            if (!p.key.empty()) out->profiles.push_back(std::move(p));
        }
    }
    if (const JValue* arr = root.get("parts"); arr && arr->is_array()) {
        for (const JValue& j : arr->array) {
            if (!j.is_object()) continue;
            AluPartSpec p;
            p.key = j.str("key");
            p.name = j.str("name");
            p.article_no = j.str("article_no");
            p.verified = j.flag("verified");
            p.price_eur = j.num("price_eur");
            p.kind = j.str("kind");
            p.thread = j.str("thread");
            p.line = (int)j.num("line", 8);
            p.a_mm = j.num("a_mm");
            p.b_mm = j.num("b_mm");
            p.t_mm = j.num("t_mm");
            p.includes = j.str("includes");
            if (!p.key.empty()) out->parts.push_back(std::move(p));
        }
    }
    if (out->profiles.empty()) {
        if (err) *err = path + ": catalog has no profiles";
        return false;
    }
    return true;
}

std::string default_catalog_path() {
#ifdef PHOTON_DATA_DIR
    return std::string(PHOTON_DATA_DIR) + "/aluprofile/catalog.json";
#else
    return "data/aluprofile/catalog.json";
#endif
}

const char* guess_thread(double d) {
    // Nominal clearance ranges around ISO 273 close/medium fits. Wide enough
    // to catch printed/cast holes, narrow enough to never skip a size.
    struct Row { const char* thread; double lo, hi; };
    static const Row rows[] = {
        {"M3", 2.9, 3.7},
        {"M4", 3.9, 4.8},
        {"M5", 4.9, 5.8},
        {"M6", 5.9, 7.0},
        {"M8", 7.9, 9.4},
    };
    for (const Row& r : rows)
        if (d >= r.lo && d <= r.hi) return r.thread;
    return "";
}

} // namespace photon::alu
