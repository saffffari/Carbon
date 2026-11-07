#include "doc.hpp"

#include "jsonio.hpp"

#include <cmath>
#include <iomanip>
#include <sstream>

namespace photon::alu {

RailSourcing rail_sourcing(const AluRail& rail, const AluCatalog& catalog) {
    if (rail.sourcing.captured) return rail.sourcing;
    RailSourcing source;
    source.profile_key = rail.profile;
    source.supplier = catalog.vendor;
    source.catalog_revision = catalog.schema;
    if (const auto* p = catalog.profile(rail.profile)) {
        source.name = p->name;
        source.article_no = p->article_no;
        source.product_url = p->product_url;
        source.technical_drawing_url = p->technical_drawing_url;
        source.price_captured_at_utc = p->price_captured_at_utc;
        source.price_region = p->price_region;
        source.price_eur_m = std::isfinite(p->price_eur_m) && p->price_eur_m > 0 ? p->price_eur_m : 0;
        source.weight_kg_m = std::isfinite(p->weight_kg_m) && p->weight_kg_m > 0 ? p->weight_kg_m : 0;
        source.verified = p->verified;
    }
    return source;
}

bool capture_rail_sourcing(AluRail& rail, const AluCatalog& catalog) {
    if (rail.sourcing.captured) return false;
    rail.sourcing = rail_sourcing(rail, catalog);
    rail.sourcing.captured = true;
    return true;
}

std::string rail_sourcing_text(const AluRail& rail, const AluCatalog& catalog) {
    const auto source = rail_sourcing(rail, catalog);
    const auto known = [](const std::string& s) { return s.empty() ? "UNKNOWN" : s; };
    std::ostringstream text;
    text << (source.captured ? "SAVED SOURCING SNAPSHOT" : "CATALOG FALLBACK / CAPTURED ON SAVE")
         << "\n" << known(source.supplier) << "\nARTICLE  " << known(source.article_no)
         << (source.verified ? " / VERIFIED" : " / VERIFY")
         << "\nBUY  " << known(source.product_url) << "\nCUT  " << std::fixed << std::setprecision(2)
         << rail.length_mm << " mm\nPRICE  ";
    if (source.price_eur_m > 0)
        text << source.price_eur_m << " EUR/m / " << source.price_eur_m * rail.length_mm / 1000.0
             << " EUR per cut rail";
    else text << "UNKNOWN (EUR/m)";
    text << "\nPRICE DATE  " << known(source.price_captured_at_utc)
         << "\nREGION  " << known(source.price_region)
         << "\nCATALOG  " << known(source.catalog_revision)
         << "\nSECTION  REPRESENTATIVE / VERIFY VENDOR DRAWING";
    if (!source.technical_drawing_url.empty()) text << "\nDRAWING  " << source.technical_drawing_url;
    return text.str();
}

geom::PlaneFrame AluPlacement::plane() const {
    geom::PlaneFrame f = geom::PlaneFrame::from_normal(origin, axis);
    if (roll_deg != 0.0) {
        const double a = roll_deg * (3.14159265358979323846 / 180.0);
        const double c = std::cos(a), s = std::sin(a);
        const glm::dvec3 x = f.x * c + f.y * s;
        const glm::dvec3 y = f.y * c - f.x * s;
        f.x = x;
        f.y = y;
    }
    return f;
}

AluRail* AluDoc::rail(uint32_t id) {
    for (AluRail& r : rails)
        if (r.id == id) return &r;
    return nullptr;
}

const AluRail* AluDoc::rail(uint32_t id) const {
    for (const AluRail& r : rails)
        if (r.id == id) return &r;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Serialization — schema 2photon.aluframe/v1
// ---------------------------------------------------------------------------

namespace {

JValue vec3(const glm::dvec3& v) {
    JValue a = JValue::make_array();
    a.push(JValue::of(v.x));
    a.push(JValue::of(v.y));
    a.push(JValue::of(v.z));
    return a;
}

bool read_vec3(const JValue& parent, const char* key, glm::dvec3* out) {
    const JValue* a = parent.get(key);
    if (!a || !a->is_array() || a->array.size() != 3) return false;
    for (int k = 0; k < 3; ++k)
        if (a->array[k].kind != JValue::Kind::Number) return false;
    *out = {a->array[0].number, a->array[1].number, a->array[2].number};
    return true;
}

void write_placement(JValue* obj, const AluPlacement& p) {
    obj->set("origin", vec3(p.origin));
    obj->set("axis", vec3(p.axis));
    obj->set("roll_deg", JValue::of(p.roll_deg));
}

void read_placement(const JValue& obj, AluPlacement* p) {
    read_vec3(obj, "origin", &p->origin);
    read_vec3(obj, "axis", &p->axis);
    p->roll_deg = obj.num("roll_deg");
    const double len = glm::length(p->axis);
    p->axis = len > 1e-12 ? p->axis / len : glm::dvec3(0.0, 0.0, 1.0);
}

JValue write_sourcing(const RailSourcing& source) {
    JValue out = JValue::make_object();
    out.set("profile_key", JValue::of(source.profile_key));
    out.set("name", JValue::of(source.name));
    out.set("supplier", JValue::of(source.supplier));
    out.set("article_no", JValue::of(source.article_no));
    out.set("product_url", JValue::of(source.product_url));
    out.set("catalog_revision", JValue::of(source.catalog_revision));
    out.set("price_captured_at_utc", JValue::of(source.price_captured_at_utc));
    out.set("price_region", JValue::of(source.price_region));
    out.set("technical_drawing_url", JValue::of(source.technical_drawing_url));
    out.set("price_eur_m", JValue::of(source.price_eur_m));
    out.set("weight_kg_m", JValue::of(source.weight_kg_m));
    out.set("verified", JValue::of(source.verified));
    return out;
}

bool read_sourcing(const JValue& j, RailSourcing* source) {
    if (!j.is_object()) return false;
    source->captured = true;
    source->profile_key = j.str("profile_key");
    source->name = j.str("name");
    source->supplier = j.str("supplier");
    source->article_no = j.str("article_no");
    source->product_url = j.str("product_url");
    source->catalog_revision = j.str("catalog_revision");
    source->price_captured_at_utc = j.str("price_captured_at_utc");
    source->price_region = j.str("price_region");
    source->technical_drawing_url = j.str("technical_drawing_url");
    source->price_eur_m = j.num("price_eur_m");
    source->weight_kg_m = j.num("weight_kg_m");
    source->verified = j.flag("verified");
    return std::isfinite(source->price_eur_m) && source->price_eur_m >= 0 &&
           std::isfinite(source->weight_kg_m) && source->weight_kg_m >= 0;
}

} // namespace

bool AluDoc::save(const std::string& path, std::string* err) const {
    AluCatalog fallback;
    for (const auto& rail : rails) if (!rail.sourcing.captured) {
        if (!AluCatalog::load(default_catalog_path(), &fallback, err)) return false;
        break;
    }
    JValue root = JValue::make_object();
    root.set("schema", JValue::of("2photon.aluframe/v2"));
    root.set("units", JValue::of("mm"));
    root.set("catalog", JValue::of(catalog_ref));
    root.set("active_profile", JValue::of(active_profile));
    root.set("next_id", JValue::of((double)next_id));

    JValue& jr = root.set("rails", JValue::make_array());
    for (const AluRail& r : rails) {
        JValue o = JValue::make_object();
        o.set("id", JValue::of((double)r.id));
        o.set("profile", JValue::of(r.profile));
        o.set("name", JValue::of(r.name));
        o.set("group", JValue::of(r.group));
        o.set("visible", JValue::of(r.visible));
        o.set("locked", JValue::of(r.locked));
        o.set("length_mm", JValue::of(r.length_mm));
        if (!r.function.empty()) o.set("function", JValue::of(r.function));
        o.set("sourcing", write_sourcing(rail_sourcing(r, fallback)));
        write_placement(&o, r.place);
        jr.push(std::move(o));
    }
    JValue& jc = root.set("connectors", JValue::make_array());
    for (const AluConnector& c : connectors) {
        JValue o = JValue::make_object();
        o.set("id", JValue::of((double)c.id));
        o.set("part", JValue::of(c.part));
        o.set("rail_a", JValue::of((double)c.joint_rail_a));
        o.set("end_a", JValue::of((double)c.joint_end_a));
        o.set("rail_b", JValue::of((double)c.joint_rail_b));
        if (!c.function.empty()) o.set("function", JValue::of(c.function));
        write_placement(&o, c.place);
        jc.push(std::move(o));
    }
    JValue& jm = root.set("mounts", JValue::make_array());
    for (const AluMount& m : mounts) {
        JValue o = JValue::make_object();
        o.set("id", JValue::of((double)m.id));
        o.set("source", JValue::of(m.source));
        o.set("rail", JValue::of((double)m.rail));
        o.set("face", JValue::of((double)m.face));
        o.set("slot", JValue::of((double)m.slot));
        o.set("t_mm", JValue::of(m.t_mm));
        o.set("flip", JValue::of(m.flip));
        JValue& jb = o.set("bolts", JValue::make_array());
        for (const AluBolt& b : m.bolts) {
            JValue bo = JValue::make_object();
            bo.set("pos", vec3(b.pos));
            bo.set("axis", vec3(b.axis));
            bo.set("dia_mm", JValue::of(b.dia_mm));
            bo.set("thread", JValue::of(b.thread));
            jb.push(std::move(bo));
        }
        jm.push(std::move(o));
    }
    JValue& jp = root.set("parts", JValue::make_array());
    for (const AluPart& p : parts) {
        JValue o = JValue::make_object();
        o.set("id", JValue::of((double)p.id));
        o.set("name", JValue::of(p.name));
        o.set("group", JValue::of(p.group));
        o.set("source", JValue::of(p.source));
        o.set("geometry", JValue::of(p.geometry));
        o.set("visible", JValue::of(p.visible));
        o.set("locked", JValue::of(p.locked));
        o.set("material", JValue::of((double)p.material));
        jp.push(std::move(o));
    }
    return json_save_file(path, root, err);
}

bool AluDoc::load(const std::string& path, AluDoc* out, std::string* err) {
    *out = AluDoc{};
    JValue root;
    if (!json_load_file(path, &root, err)) return false;
    if (!root.is_object() || (root.str("schema") != "2photon.aluframe/v1" &&
                             root.str("schema") != "2photon.aluframe/v2")) {
        if (err) *err = path + ": unsupported aluframe document";
        return false;
    }
    if (root.str("units", "mm") != "mm") {
        if (err) *err = "FRAME UNITS MUST BE MM";
        return false;
    }
    out->catalog_ref = root.str("catalog", "item");
    out->active_profile = root.str("active_profile", "item-8-4040");
    out->next_id = (uint32_t)root.num("next_id", 1);

    if (const JValue* arr = root.get("rails"); arr && arr->is_array()) {
        for (const JValue& j : arr->array) {
            if (!j.is_object()) continue;
            AluRail r;
            r.id = (uint32_t)j.num("id");
            r.profile = j.str("profile");
            r.name = j.str("name");
            r.group = j.str("group");
            r.visible = j.flag("visible", true); r.locked = j.flag("locked");
            r.length_mm = j.num("length_mm");
            r.function = j.str("function");
            if (!valid_function(r.function)) {
                if (err) *err = "UNKNOWN RAIL FUNCTION '" + r.function + "'";
                return false;
            }
            if (const JValue* source = j.get("sourcing")) {
                if (!read_sourcing(*source, &r.sourcing) || r.sourcing.profile_key != r.profile) {
                    if (err) *err = "INVALID RAIL SOURCING SNAPSHOT";
                    return false;
                }
            }
            read_placement(j, &r.place);
            out->rails.push_back(std::move(r));
        }
    }
    if (const JValue* arr = root.get("connectors"); arr && arr->is_array()) {
        for (const JValue& j : arr->array) {
            if (!j.is_object()) continue;
            AluConnector c;
            c.id = (uint32_t)j.num("id");
            c.part = j.str("part");
            c.joint_rail_a = (uint32_t)j.num("rail_a");
            c.joint_end_a = (int)j.num("end_a");
            c.joint_rail_b = (uint32_t)j.num("rail_b");
            c.function = j.str("function");
            if (!valid_function(c.function)) {
                if (err) *err = "UNKNOWN CONNECTOR FUNCTION '" + c.function + "'";
                return false;
            }
            read_placement(j, &c.place);
            out->connectors.push_back(std::move(c));
        }
    }
    if (const JValue* arr = root.get("mounts"); arr && arr->is_array()) {
        for (const JValue& j : arr->array) {
            if (!j.is_object()) continue;
            AluMount m;
            m.id = (uint32_t)j.num("id");
            m.source = j.str("source");
            m.rail = (uint32_t)j.num("rail");
            m.face = (int)j.num("face");
            m.slot = (int)j.num("slot");
            m.t_mm = j.num("t_mm");
            m.flip = j.flag("flip");
            if (const JValue* jb = j.get("bolts"); jb && jb->is_array()) {
                for (const JValue& e : jb->array) {
                    if (!e.is_object()) continue;
                    AluBolt b;
                    read_vec3(e, "pos", &b.pos);
                    read_vec3(e, "axis", &b.axis);
                    b.dia_mm = e.num("dia_mm");
                    b.thread = e.str("thread");
                    m.bolts.push_back(std::move(b));
                }
            }
            out->mounts.push_back(std::move(m));
        }
    }
    if (const JValue* arr = root.get("parts"); arr && arr->is_array()) {
        for (const JValue& j : arr->array) {
            AluPart p;
            p.id = (uint32_t)j.num("id");
            p.name = j.str("name"); p.group = j.str("group");
            p.source = j.str("source"); p.geometry = j.str("geometry");
            p.visible = j.flag("visible", true); p.locked = j.flag("locked");
            p.material = (int)j.num("material");
            if (!p.id || p.geometry.empty()) {
                if (err) *err = "PART NEEDS AN ID AND GEOMETRY SOURCE";
                return false;
            }
            out->parts.push_back(std::move(p));
        }
    }
    // ids must stay unique after a hand-edited file: bump next_id past the max.
    uint32_t max_id = 0;
    for (const AluRail& r : out->rails) max_id = std::max(max_id, r.id);
    for (const AluConnector& c : out->connectors) max_id = std::max(max_id, c.id);
    for (const AluMount& m : out->mounts) max_id = std::max(max_id, m.id);
    for (const AluPart& p : out->parts) max_id = std::max(max_id, p.id);
    if (out->next_id <= max_id) out->next_id = max_id + 1;
    return true;
}

// ---------------------------------------------------------------------------
// Joint detection — axis-aligned butt joints (ALUFRAME.md non-goals: miters
// and free angles come later)
// ---------------------------------------------------------------------------

std::vector<JointHit> detect_joints(const AluDoc& doc, const AluCatalog& cat,
                                    double tol_mm) {
    std::vector<JointHit> out;
    for (const AluRail& a : doc.rails) {
        const AluProfileSpec* pa = cat.profile(a.profile);
        if (!pa) continue;
        for (int end = 0; end < 2; ++end) {
            const glm::dvec3 cap = a.place.origin + a.place.axis * (end ? a.length_mm : 0.0);
            const glm::dvec3 dir = end ? a.place.axis : -a.place.axis; // outward
            for (const AluRail& b : doc.rails) {
                if (b.id == a.id) continue;
                const AluProfileSpec* pb = cat.profile(b.profile);
                if (!pb) continue;
                // Cap center must sit on B's surface: distance along B's axis
                // within [0, len]; radial offset near B's half extent.
                const glm::dvec3 rel = cap - b.place.origin;
                const double t = glm::dot(rel, b.place.axis);
                if (t < -tol_mm || t > b.length_mm + tol_mm) continue;
                const geom::PlaneFrame fb = b.place.plane();
                const double lx = glm::dot(rel, fb.x);
                const double ly = glm::dot(rel, fb.y);
                const double hw = pb->w_mm * 0.5, hh = pb->h_mm * 0.5;
                // A proper butt: the cap center lies ON one face plane of B
                // (|coord| == half extent) and inside the footprint of the
                // other direction.
                const bool butt_x = std::abs(std::abs(lx) - hw) <= tol_mm &&
                                    std::abs(ly) <= hh + tol_mm;
                const bool butt_y = std::abs(std::abs(ly) - hh) <= tol_mm &&
                                    std::abs(lx) <= hw + tol_mm;
                if (!butt_x && !butt_y) continue;
                // Head-on: A's outward end direction is perpendicular to B's
                // axis and drives into that face.
                if (std::abs(glm::dot(dir, b.place.axis)) > 0.05) continue;
                const glm::dvec3 face_n = butt_x ? fb.x * (lx > 0.0 ? 1.0 : -1.0)
                                                 : fb.y * (ly > 0.0 ? 1.0 : -1.0);
                if (glm::dot(dir, face_n) > -0.9) continue; // dir ≈ -face normal
                out.push_back({a.id, end, b.id});
            }
        }
    }
    return out;
}

} // namespace photon::alu
