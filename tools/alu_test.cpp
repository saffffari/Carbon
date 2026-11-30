// Headless self-test of the Aluframe core (ALUFRAME.md A0): JSON round-trip,
// catalog load, T-slot section validity and dimensions, rail solids through
// geom::evaluate with mandatory solid validation, joint detection, thread
// guessing, BOM aggregation, and .aluframe document round-trip. Exits
// non-zero on any failure.
#include "alu/bom.hpp"
#include "alu/catalog.hpp"
#include "alu/drag.hpp"
#include "alu/jsonio.hpp"
#include "alu/rail.hpp"
#include "alu/section.hpp"
#include "alu/part_mesh.hpp"
#include "primitives.hpp"
#include <fstream>
#include <iterator>
#include <glm/gtc/matrix_transform.hpp>
#include "geom/ops.hpp"
#include "geom/validate.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace photon;
using namespace photon::alu;

static int checks = 0, fails = 0;
#define CHECK(cond, msg)                                                         \
    do {                                                                         \
        ++checks;                                                                \
        if (!(cond)) {                                                           \
            ++fails;                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
        }                                                                        \
    } while (0)

static bool near(double a, double b, double tol) { return std::abs(a - b) <= tol; }

static void loop_bounds(const geom::Profile& p, glm::dvec2* lo, glm::dvec2* hi) {
    *lo = {1e300, 1e300};
    *hi = {-1e300, -1e300};
    for (const auto& loop : p.loops)
        for (const glm::dvec2& q : loop) {
            lo->x = std::min(lo->x, q.x);
            lo->y = std::min(lo->y, q.y);
            hi->x = std::max(hi->x, q.x);
            hi->y = std::max(hi->y, q.y);
        }
}

// A 40x40 rail record appended to `doc`.
static AluRail add_rail(AluDoc* doc, const glm::dvec3& origin, const glm::dvec3& axis, double len,
                        const char* profile = "item-8-4040") {
    AluRail r;
    r.id = doc->take_id();
    r.profile = profile;
    r.length_mm = len;
    r.place.origin = origin;
    r.place.axis = axis;
    doc->rails.push_back(r);
    return r;
}

static const RailSnap* find_snap(const std::vector<RailSnap>& v, RailSnapKind kind, double value,
                                 uint32_t rail = 0) {
    for (const RailSnap& s : v)
        if (s.kind == kind && std::abs(s.value - value) < 1e-6 && (!rail || s.rail == rail))
            return &s;
    return nullptr;
}

static bool has_value(const std::vector<RailSnap>& v, double value) {
    for (const RailSnap& s : v)
        if (std::abs(s.value - value) < 1e-6) return true;
    return false;
}

// Every rail and connector of `doc` evaluated into one mesh, as a frame
// document is materialized; `map` gets {record id, solid}.
static bool build_frame_mesh(const AluDoc& doc, const AluCatalog& cat, EditMesh* mesh,
                             std::vector<std::pair<uint32_t, uint32_t>>* map) {
    *mesh = EditMesh{};
    map->clear();
    for (const AluRail& r : doc.rails) {
        geom::ExtrudeProfile op;
        if (!make_rail_op(r, cat, &op)) return false;
        geom::OperationResult res = geom::evaluate(*mesh, op);
        if (!res.ok()) return false;
        *mesh = std::move(res.mesh);
        for (uint32_t s : res.new_bodies) map->push_back({r.id, s});
    }
    for (const AluConnector& c : doc.connectors) {
        geom::ExtrudeProfile op;
        if (!make_connector_op(c, cat, &op)) continue;
        geom::OperationResult res = geom::evaluate(*mesh, op);
        if (!res.ok()) return false;
        *mesh = std::move(res.mesh);
        for (uint32_t s : res.new_bodies) map->push_back({c.id, s});
    }
    return true;
}

static void solid_bounds(const EditMesh& em, uint32_t solid, glm::dvec3* lo, glm::dvec3* hi) {
    *lo = glm::dvec3(1e300);
    *hi = glm::dvec3(-1e300);
    for (uint32_t t = 0; t < (uint32_t)em.tris.size(); ++t) {
        if (em.tri_solid[t] != solid) continue;
        for (int k = 0; k < 3; ++k) {
            const glm::dvec3 p(em.pos[em.tris[t][k]]);
            *lo = glm::min(*lo, p);
            *hi = glm::max(*hi, p);
        }
    }
}

static double solid_volume(const EditMesh& em, uint32_t solid) {
    double v6 = 0.0;
    for (uint32_t t = 0; t < (uint32_t)em.tris.size(); ++t) {
        if (em.tri_solid[t] != solid) continue;
        const glm::uvec3& tr = em.tris[t];
        v6 += glm::dot(glm::dvec3(em.pos[tr.x]),
                       glm::cross(glm::dvec3(em.pos[tr.y]), glm::dvec3(em.pos[tr.z])));
    }
    return v6 / 6.0;
}

int main() {
    // --- jsonio --------------------------------------------------------------
    {
        JValue v;
        std::string err;
        CHECK(json_parse("{\"a\": [1, 2.5, -3e2], \"s\": \"q\\\"\\n\\u00e9\", "
                         "\"t\": true, \"n\": null}",
                         &v, &err),
              "json parses");
        CHECK(v.num("a", -1) == -1, "array is not a number");
        const JValue* a = v.get("a");
        CHECK(a && a->is_array() && a->array.size() == 3, "array read");
        CHECK(a && a->array[2].number == -300.0, "scientific number");
        CHECK(v.str("s") == "q\"\né", "escapes incl. \\u");
        CHECK(v.flag("t"), "bool read");

        const std::string out1 = json_write(v);
        JValue v2;
        CHECK(json_parse(out1, &v2, &err), "writer output re-parses");
        CHECK(json_write(v2) == out1, "write->parse->write is stable");

        CHECK(!json_parse("{\"a\":}", &v, &err) && !err.empty(), "parse error reported");
        CHECK(!json_parse("[1,2]tail", &v, &err), "trailing content rejected");
        double d = 0.1234567890123456789;
        JValue nv = JValue::of(d);
        JValue nb;
        CHECK(json_parse(json_write(nv), &nb, &err) && nb.number == d,
              "doubles round-trip exactly");
    }

    // --- catalog -------------------------------------------------------------
    AluCatalog cat;
    {
        std::string err;
        CHECK(AluCatalog::load(default_catalog_path(), &cat, &err), err.c_str());
        CHECK(cat.profiles.size() >= 5, "catalog has the profile roster");
        const AluProfileSpec* p = cat.profile("item-8-4040");
        CHECK(p && p->article_no == "0.0.026.03" && p->verified,
              "verified 40x40 article number");
        CHECK(cat.part("item-angle-set-8-4040") &&
                  cat.part("item-angle-set-8-4040")->article_no == "0.0.670.11",
              "verified angle set article number");
        CHECK(cat.find("tnut", 8, "M8") && cat.find("tnut", 8, "M8")->verified,
              "verified M8 T-nut");
        CHECK(cat.find("tnut", 8, "M6") != nullptr, "M6 T-nut exists (unverified)");
    }

    // --- thread guess --------------------------------------------------------
    CHECK(!std::strcmp(guess_thread(4.3), "M4"), "4.3 -> M4");
    CHECK(!std::strcmp(guess_thread(5.5), "M5"), "5.5 -> M5");
    CHECK(!std::strcmp(guess_thread(6.4), "M6"), "6.4 -> M6");
    CHECK(!std::strcmp(guess_thread(8.4), "M8"), "8.4 -> M8");
    CHECK(!std::strcmp(guess_thread(12.0), ""), "12 -> no guess");

    // --- section generation --------------------------------------------------
    {
        const AluProfileSpec* p = cat.profile("item-8-4040");
        geom::Profile s = make_section(*p);
        CHECK(!s.empty(), "4040 section generates");
        CHECK(geom::is_valid(s), "4040 section valid");
        CHECK(s.loops.size() == 2, "4040: outer + core bore");
        glm::dvec2 lo, hi;
        loop_bounds(s, &lo, &hi);
        CHECK(near(hi.x - lo.x, 40.0, 1e-9) && near(hi.y - lo.y, 40.0, 1e-9),
              "4040 bbox exactly 40x40");
        const double area = s.signed_area();
        CHECK(area > 350.0 && area < 1100.0, "4040 area plausible for an extrusion");

        const AluProfileSpec* p2 = cat.profile("item-8-8040");
        geom::Profile s2 = make_section(*p2);
        CHECK(!s2.empty() && geom::is_valid(s2), "8040 section valid");
        CHECK(s2.loops.size() == 3, "8040: outer + two bores");
        loop_bounds(s2, &lo, &hi);
        CHECK(near(hi.x - lo.x, 80.0, 1e-9) && near(hi.y - lo.y, 40.0, 1e-9),
              "8040 bbox exactly 80x40");

        const AluProfileSpec* owned = cat.profile("owned-2020-unverified");
        CHECK(owned != nullptr, "owned 2020 profile exists");
        geom::Profile owned_section = make_section(*owned);
        CHECK(!owned_section.empty() && geom::is_valid(owned_section),
              "owned 2020 section generates");
        loop_bounds(owned_section, &lo, &hi);
        CHECK(near(hi.x - lo.x, 20.0, 1e-9) && near(hi.y - lo.y, 20.0, 1e-9),
              "owned 2020 bbox exactly 20x20");

        // Degenerate parameters must fail closed, not emit garbage.
        AluProfileSpec bad = *p;
        bad.cavity_w_mm = 50.0; // wider than the face
        CHECK(make_section(bad).empty(), "oversized cavity fails closed");
        bad = *p;
        bad.throat_mm = 25.0; // slots meet in the middle
        CHECK(make_section(bad).empty(), "too-deep slots fail closed");

        const auto lines = slot_lines(*p);
        CHECK(lines.size() == 4, "4040 has four slot lines");
        CHECK(lines[0].face == 0 && near(lines[0].surface.y, 20.0, 1e-12),
              "top slot line on the +y surface");

        AluRail parent;
        parent.profile = p->key; parent.length_mm = 400.0;
        parent.place.origin = {0.0, 0.0, 0.0}; parent.place.axis = {1.0, 0.0, 0.0};
        glm::dvec3 seated;
        CHECK(seat_branch_origin(parent, *p, {150.0, 0.0, 0.0}, {0.0, 0.0, 1.0}, &seated) &&
                  near(seated.x, 150.0, 1e-9) && near(seated.y, 0.0, 1e-9) && near(seated.z, 20.0, 1e-9),
              "perpendicular branch start seats on the positive parent face");
        CHECK(seat_branch_origin(parent, *p, {150.0, 0.0, 0.0}, {0.0, 0.0, -1.0}, &seated) &&
                  near(seated.z, -20.0, 1e-9),
              "branch direction selects the matching outer face");
        CHECK(!seat_branch_origin(parent, *p, {400.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, &seated),
              "collinear end-to-end placement is not altered by branch seating");
        const auto lines2 = slot_lines(*p2);
        CHECK(lines2.size() == 6, "8040 has six slot lines");
    }

    // --- rail solid through the geometry boundary ---------------------------
    {
        AluRail r;
        r.id = 1;
        r.profile = "item-8-4040";
        r.length_mm = 480.0;
        r.place.origin = {0.0, 0.0, 0.0};
        r.place.axis = {1.0, 0.0, 0.0};
        geom::ExtrudeProfile op;
        CHECK(make_rail_op(r, cat, &op), "rail op builds");
        CHECK(near(op.distance, 480.0, 1e-12), "rail op length");

        EditMesh empty;
        geom::OperationResult res = geom::evaluate(empty, op);
        CHECK(res.ok(), "rail extrude evaluates");
        CHECK(res.new_bodies.size() == 1, "rail is one body");
        const geom::SolidValidation val = geom::validate_solids(res.mesh);
        CHECK(val.ok, val.detail.c_str());

        const double area = op.profile.signed_area();
        const double vol = solid_volume(res.mesh, res.new_bodies[0]);
        CHECK(near(vol, area * 480.0, area * 480.0 * 0.01),
              "rail volume = section area x length (1%)");

        // Off-axis placement lands where the record says.
        AluRail r2 = r;
        r2.place.origin = {100.0, 50.0, -20.0};
        r2.place.axis = {0.0, 0.0, 1.0};
        geom::ExtrudeProfile op2;
        CHECK(make_rail_op(r2, cat, &op2), "off-axis rail op builds");
        geom::OperationResult res2 = geom::evaluate(empty, op2);
        CHECK(res2.ok(), "off-axis rail evaluates");
        glm::dvec3 lo{1e300}, hi{-1e300};
        for (const glm::vec3& q : res2.mesh.pos) {
            lo = glm::min(lo, glm::dvec3(q));
            hi = glm::max(hi, glm::dvec3(q));
        }
        CHECK(near(lo.z, -20.0, 1e-3) && near(hi.z, 460.0, 1e-3),
              "off-axis rail spans origin.z .. origin.z+length");
        // The in-plane frame orientation is from_normal's choice; the section
        // is centered, so only the bbox center is placement-defined.
        CHECK(near((lo.x + hi.x) * 0.5, 100.0, 1e-3) &&
                  near((lo.y + hi.y) * 0.5, 50.0, 1e-3),
              "off-axis rail centered on the record origin");

        // Unknown profile / zero length fail closed.
        AluRail rbad = r;
        rbad.profile = "nope";
        CHECK(!make_rail_op(rbad, cat, &op), "unknown profile rejected");
        rbad = r;
        rbad.length_mm = 0.0;
        CHECK(!make_rail_op(rbad, cat, &op), "zero length rejected");
    }

    // --- connector solid -----------------------------------------------------
    {
        AluConnector c;
        c.id = 7;
        c.part = "item-angle-set-8-4040";
        geom::ExtrudeProfile op;
        CHECK(make_connector_op(c, cat, &op), "angle bracket op builds");
        EditMesh empty;
        geom::OperationResult res = geom::evaluate(empty, op);
        CHECK(res.ok(), "angle bracket evaluates");
        CHECK(geom::validate_solids(res.mesh).ok, "angle bracket is a valid solid");

        c.part = "item-fastening-set-8";
        CHECK(!make_connector_op(c, cat, &op), "fastening set has no solid (hidden)");
    }

    // --- joints --------------------------------------------------------------
    {
        AluDoc doc;
        // Vertical post standing on a horizontal beam along X.
        AluRail beam;
        beam.id = doc.take_id();
        beam.profile = "item-8-4040";
        beam.length_mm = 400.0;
        beam.place.origin = {0.0, 0.0, 0.0};
        beam.place.axis = {1.0, 0.0, 0.0};
        AluRail post;
        post.id = doc.take_id();
        post.profile = "item-8-4040";
        post.length_mm = 300.0;
        post.place.origin = {200.0, 0.0, 20.0}; // start cap ON the beam top face
        post.place.axis = {0.0, 0.0, 1.0};
        doc.rails = {beam, post};

        auto hits = detect_joints(doc, cat);
        CHECK(hits.size() == 1, "one butt joint detected");
        CHECK(!hits.empty() && hits[0].rail_a == post.id && hits[0].end_a == 0 &&
                  hits[0].rail_b == beam.id,
              "post start joins the beam");

        doc.rails[1].place.origin.z = 26.0; // 6 mm gap: not a joint
        CHECK(detect_joints(doc, cat).empty(), "gap breaks the joint");
        doc.rails[1].place.origin.z = 20.0;
        doc.rails[1].place.origin.x = 500.0; // off the end: not a joint
        CHECK(detect_joints(doc, cat).empty(), "off-end cap is no joint");
    }

    // --- document round-trip -------------------------------------------------
    {
        AluDoc doc;
        doc.active_profile = "item-8-8040";
        AluRail r;
        r.id = doc.take_id();
        r.profile = "item-8-4040";
        r.length_mm = 480.05;
        r.place.origin = {1.25, -2.5, 3.0};
        r.place.axis = {0.0, 1.0, 0.0};
        r.place.roll_deg = 45.0;
        r.name = "POST FRONT LEFT"; r.group = "FRAME/POSTS";
        doc.rails.push_back(r);
        AluConnector c;
        c.id = doc.take_id();
        c.part = "item-angle-set-8-4040";
        c.joint_rail_a = r.id;
        c.joint_end_a = 1;
        c.joint_rail_b = r.id;
        c.place.origin = {4.0, 5.0, 6.0};
        doc.connectors.push_back(c);
        AluMount m;
        m.id = doc.take_id();
        m.source = "parts/bracket \"v2\".stl";
        m.rail = r.id;
        m.face = 2;
        m.slot = 0;
        m.t_mm = 123.4;
        m.flip = true;
        m.bolts.push_back({{1.0, 2.0, 3.0}, {0.0, 0.0, 1.0}, 6.4, "M6"});
        m.bolts.push_back({{-1.0, 2.0, 3.0}, {0.0, 0.0, 1.0}, 6.4, ""});
        doc.mounts.push_back(m);
        AluPart part;
        part.id = doc.take_id(); part.name = "Printed bearing block";
        part.group = "SUPPORT/LOWER"; part.source = "original.step";
        part.geometry = "assets/block.carpart"; part.visible = false;
        doc.parts.push_back(part);

        const char* tmp = "/tmp/alu_test_roundtrip.aluframe";
        std::string err;
        CHECK(doc.save(tmp, &err), err.c_str());
        AluDoc back;
        CHECK(AluDoc::load(tmp, &back, &err), err.c_str());
        CHECK(back.rails.size() == 1 && back.connectors.size() == 1 &&
                  back.mounts.size() == 1,
              "counts survive");
        CHECK(back.active_profile == "item-8-8040", "active profile survives");
        CHECK(back.rails[0].length_mm == 480.05, "length bit-exact");
        CHECK(back.rails[0].place.roll_deg == 45.0, "roll survives");
        CHECK(back.rails[0].place.origin == glm::dvec3(1.25, -2.5, 3.0),
              "origin bit-exact");
        CHECK(back.mounts[0].source == "parts/bracket \"v2\".stl",
              "quoted path survives");
        CHECK(back.mounts[0].bolts.size() == 2 && back.mounts[0].bolts[0].thread == "M6",
              "bolts survive");
        CHECK(back.next_id == doc.next_id, "id counter survives");
        CHECK(back.rails[0].name == r.name && back.rails[0].group == r.group, "rail organization survives");
        CHECK(back.rails[0].sourcing.captured &&
              back.rails[0].sourcing.article_no == "0.0.026.03" &&
              !back.rails[0].sourcing.product_url.empty(), "legacy first save captures official rail source");
        CHECK(back.parts.size() == 1 && back.parts[0].name == part.name &&
              back.parts[0].group == part.group && !back.parts[0].visible &&
              back.parts[0].source == part.source && back.parts[0].geometry == part.geometry,
              "free component identity and visibility survive");
        std::remove(tmp);
    }

    // Source evidence is a per-rail snapshot, never a live catalog price.
    {
        AluCatalog quote = cat;
        for (auto& profile : quote.profiles) if (profile.key == "item-8-4040") {
            profile.price_eur_m = 23.5; // explicit test quote, not supplier data
            profile.price_region = "TEST REGION";
            profile.price_captured_at_utc = "2026-09-14T00:00:00Z";
        }
        AluRail rail; rail.id = 1; rail.profile = "item-8-4040"; rail.length_mm = 1000;
        CHECK(rail_sourcing_text(rail, cat).find("CATALOG FALLBACK") != std::string::npos,
              "legacy metadata fallback is visible");
        CHECK(capture_rail_sourcing(rail, quote), "source captured once");
        CHECK(!capture_rail_sourcing(rail, cat) && rail.sourcing.price_eur_m == 23.5,
              "catalog refresh cannot alter captured price");
        AluDoc doc; doc.rails = {rail}; doc.next_id = 2;
        auto bom = make_bom(doc, cat);
        CHECK(bom.lines.size() == 1 && near(bom.total_eur, 23.5, 1e-12) &&
              bom.lines[0].price_region == "TEST REGION", "BOM follows saved price evidence");
        const char* path = "/tmp/carbon-sourcing-roundtrip.aluframe";
        std::string error; AluDoc loaded;
        CHECK(doc.save(path, &error) && AluDoc::load(path, &loaded, &error), "source record round-trip");
        CHECK(loaded.rails.size() == 1 && loaded.rails[0].sourcing.price_eur_m == 23.5 &&
              loaded.rails[0].sourcing.price_captured_at_utc == "2026-09-14T00:00:00Z" &&
              loaded.rails[0].sourcing.price_region == "TEST REGION" &&
              loaded.rails[0].sourcing.product_url == rail.sourcing.product_url,
              "source URL date region and unit price survive");
        JValue old;
        CHECK(json_parse(R"({"schema":"2photon.aluframe/v2","units":"mm","rails":[{"id":1,"profile":"item-8-4040","length_mm":1000}]})",
                         &old, &error), "read legacy conversion fixture");
        CHECK(json_save_file(path, old, &error) && AluDoc::load(path, &loaded, &error) &&
              !loaded.rails[0].sourcing.captured, "old v2 records without source still open");
        std::remove(path);
    }

    {
        EditMesh mesh = EditMesh::from_mesh(make_box(12, 8, 3));
        mesh.append(EditMesh::from_mesh(make_box(2, 2, 2)));
        mesh.transform_verts(mesh.solid_verts(1), glm::translate(glm::mat4(1), glm::vec3(33, -4, 19)));
        mesh.set_material_solids({1}, 4);
        auto p = extract_part(mesh, {1});
        std::string err; EditMesh loaded;
        const char* path = "/tmp/carbon_part_roundtrip.carpart";
        CHECK(save_part_mesh(path, p, &err), "write component geometry");
        CHECK(load_part_mesh(path, &loaded, &err), "read component geometry");
        CHECK(loaded.pos == p.pos && loaded.tris == p.tris &&
              loaded.tri_solid == p.tri_solid && loaded.tri_material == p.tri_material,
              "moved component and material survive bit exactly");
        CHECK(loaded.solid_count == 1 && loaded.bmin.x > 30, "subset keeps only the placed part");
        auto prior = loaded.pos;
        std::fstream damage(path, std::ios::binary | std::ios::in | std::ios::out);
        damage.seekp(30); damage.put('x'); damage.close();
        CHECK(!load_part_mesh(path, &loaded, &err) && loaded.pos == prior,
              "damaged snapshot rejected without changing prior mesh");
        std::remove(path);
    }

    // --- BOM -----------------------------------------------------------------
    {
        // A 480 mm cube frame: 12 rails of one length, 8 corners x 1 bracket,
        // one mounted part with two M6 bolts.
        AluDoc doc;
        for (int i = 0; i < 12; ++i) {
            AluRail r;
            r.id = doc.take_id();
            r.profile = "item-8-4040";
            r.length_mm = 480.0;
            doc.rails.push_back(r);
        }
        for (int i = 0; i < 8; ++i) {
            AluConnector c;
            c.id = doc.take_id();
            c.part = "item-angle-set-8-4040";
            doc.connectors.push_back(c);
        }
        AluMount m;
        m.id = doc.take_id();
        m.source = "motor.stl";
        m.rail = doc.rails[0].id;
        m.bolts.push_back({{0, 0, 0}, {0, 0, 1}, 6.4, ""});   // guessed M6
        m.bolts.push_back({{10, 0, 0}, {0, 0, 1}, 6.4, "M6"}); // explicit M6
        doc.mounts.push_back(m);

        Bom bom = make_bom(doc, cat);
        const BomLine* rail_line = nullptr;
        const BomLine* set_line = nullptr;
        const BomLine* tnut_line = nullptr;
        const BomLine* screw_line = nullptr;
        for (const BomLine& l : bom.lines) {
            if (l.cut_mm > 0.0) rail_line = &l;
            if (l.article_no == "0.0.670.11") set_line = &l;
            if (l.desc.find("T-SLOT NUT 8 ST M6") != std::string::npos) tnut_line = &l;
            if (l.desc.find("ISO 7380 M6") != std::string::npos) screw_line = &l;
        }
        CHECK(rail_line && rail_line->qty == 12 && near(rail_line->cut_mm, 480.0, 1e-9),
              "12 cuts of 480 grouped");
        CHECK(rail_line && rail_line->article_no == "0.0.026.03" && rail_line->verified,
              "rail line carries the verified article");
        CHECK(set_line && set_line->qty == 8, "8 bracket sets");
        CHECK(tnut_line && tnut_line->qty == 2, "2 T-nuts from 2 bolts");
        CHECK(screw_line && screw_line->qty == 2, "2 screws from 2 bolts");
        CHECK(bom.unverified > 0, "unverified lines counted");

        // Two different cut lengths stay separate lines.
        doc.rails[0].length_mm = 200.0;
        Bom bom2 = make_bom(doc, cat);
        int rail_lines = 0;
        for (const BomLine& l : bom2.lines) rail_lines += l.cut_mm > 0.0;
        CHECK(rail_lines == 2, "two cut lengths, two lines");

        const char* csv = "/tmp/alu_test_bom.csv";
        const char* md = "/tmp/alu_test_bom.md";
        std::string err;
        CHECK(write_bom_csv(csv, bom, &err), "csv writes");
        CHECK(write_bom_md(md, bom, cat, "test frame", &err), "md writes");
        std::FILE* f = std::fopen(csv, "rb");
        char head[64] = {0};
        if (f) {
            (void)!std::fread(head, 1, sizeof head - 1, f);
            std::fclose(f);
        }
        CHECK(std::strstr(head, "article_no;qty;description") != nullptr, "csv header");
        std::remove(csv);
        std::remove(md);
    }

    // --- end connectors: cap / cube / foot -----------------------------------
    {
        AluRail r;
        r.id = 1;
        r.profile = "item-8-4040";
        r.length_mm = 300.0;
        r.place.origin = {10.0, 20.0, 30.0};
        r.place.axis = {0.0, 1.0, 0.0};
        const AluProfileSpec* spec = cat.profile(r.profile);
        CHECK(spec != nullptr, "profile for end connectors");
        CHECK(is_end_connector_kind("cap") && is_end_connector_kind("cube") &&
                  is_end_connector_kind("foot") && !is_end_connector_kind("angle-set"),
              "end connector kinds");
        const char* kinds[3] = {"item-cap-8-4040", "item-cube-8-4040", "item-foot-8-40"};
        const double depth[3] = {4.0, 40.0, 12.0};
        for (int k = 0; k < 3 && spec; ++k) {
            for (int end = 0; end < 2; ++end) {
                AluConnector c;
                c.id = 2 + k * 2 + end;
                c.part = kinds[k];
                c.joint_rail_a = r.id;
                c.joint_end_a = end;
                CHECK(end_connector_placement(r, end, *spec, &c.place), "end placement builds");
                const glm::dvec3 expect_origin = r.place.origin + r.place.axis * (end ? 300.0 : 0.0);
                CHECK(glm::length(c.place.origin - expect_origin) < 1e-9, "placement sits on the end face");
                CHECK(glm::dot(c.place.axis, r.place.axis) * (end ? 1.0 : -1.0) > 0.999,
                      "placement points outward");
                const geom::PlaneFrame pf = c.place.plane();
                const geom::PlaneFrame rf = r.place.plane();
                CHECK(std::abs(glm::dot(pf.x, rf.x)) > 0.999, "connector x follows the section x");
                geom::ExtrudeProfile op;
                CHECK(make_connector_op(c, cat, &op), "end connector op builds");
                CHECK(near(op.distance, depth[k], 1e-9), "end connector depth from the catalog");
                EditMesh empty;
                geom::OperationResult res = geom::evaluate(empty, op);
                CHECK(res.ok(), "end connector evaluates");
                CHECK(res.ok() && geom::validate_solids(res.mesh).ok, "end connector is a valid solid");
                if (res.ok()) {
                    // The solid lies entirely outside the rail, beyond the end face.
                    const double along_lo = glm::dot(glm::dvec3(res.mesh.bmin) - expect_origin, c.place.axis);
                    const double along_hi = glm::dot(glm::dvec3(res.mesh.bmax) - expect_origin, c.place.axis);
                    CHECK(std::min(along_lo, along_hi) > -1e-6 &&
                              near(std::max(along_lo, along_hi), depth[k], 1e-6),
                          "end connector occupies [0, t] outward");
                }
            }
        }
        AluConnector bad;
        bad.part = "item-tnut-8-st-m8";
        geom::ExtrudeProfile op;
        CHECK(!make_connector_op(bad, cat, &op), "a T-nut has no connector solid");
    }

    // --- gap between parallel rails ------------------------------------------
    {
        AluRail a, b;
        a.id = 1; b.id = 2;
        a.profile = b.profile = "item-8-4040";
        a.length_mm = b.length_mm = 400.0;
        a.place.axis = b.place.axis = {1.0, 0.0, 0.0};
        a.place.origin = {0.0, 0.0, 0.0};
        b.place.origin = {0.0, 100.0, 0.0}; // centers 100 apart, 40 wide: 60 clear
        double gap = 0.0;
        glm::dvec3 dir(0.0);
        CHECK(rail_gap(a, b, cat, &gap, &dir), "gap measures");
        CHECK(near(gap, 60.0, 1e-9), "clear gap = center distance minus half extents");
        CHECK(near(dir.y, 1.0, 1e-9), "gap direction points from a to b");
        glm::dvec3 delta(0.0);
        CHECK(rail_gap_translation(a, b, cat, 100.0, &delta), "gap translation builds");
        CHECK(near(delta.y, 40.0, 1e-9) && near(delta.x, 0.0, 1e-9) && near(delta.z, 0.0, 1e-9),
              "translation closes the difference along the gap direction");
        b.place.origin += delta;
        CHECK(rail_gap(a, b, cat, &gap, &dir) && near(gap, 100.0, 1e-9), "gap after move is the target");
        // Negative gap = overlap, still measurable.
        b.place.origin = {0.0, 30.0, 0.0};
        CHECK(rail_gap(a, b, cat, &gap, &dir) && near(gap, -10.0, 1e-9), "overlap is a negative gap");
        // Not parallel, or on the same line: refused.
        b.place.axis = {0.0, 1.0, 0.0};
        CHECK(!rail_gap(a, b, cat, &gap, &dir), "perpendicular rails have no gap");
        b.place.axis = {1.0, 0.0, 0.0};
        b.place.origin = {250.0, 0.0, 0.0};
        CHECK(!rail_gap(a, b, cat, &gap, &dir), "collinear rails have no side to measure");
        // Antiparallel rails are still parallel.
        b.place.axis = {-1.0, 0.0, 0.0};
        b.place.origin = {400.0, 0.0, 70.0};
        CHECK(rail_gap(a, b, cat, &gap, &dir) && near(gap, 30.0, 1e-9), "antiparallel rails measure");
    }

    // --- function tags: document round-trip and BOM lines ---------------------
    {
        AluDoc doc;
        AluRail r1, r2, r3;
        r1.id = doc.take_id(); r2.id = doc.take_id(); r3.id = doc.take_id();
        r1.profile = r2.profile = r3.profile = "item-8-4040";
        r1.length_mm = r2.length_mm = r3.length_mm = 480.0;
        r2.function = "slides";
        r3.function = "slides";
        doc.rails = {r1, r2, r3};
        AluConnector c;
        c.id = doc.take_id();
        c.part = "item-cap-8-4040";
        c.joint_rail_a = r1.id;
        c.joint_end_a = 1;
        c.function = "powered";
        doc.connectors.push_back(c);
        CHECK(valid_function("") && valid_function("fixed") && !valid_function("flying"),
              "function vocabulary");

        Bom bom = make_bom(doc, cat);
        int fixed_rails = 0, sliding_rails = 0;
        const BomLine* cap_line = nullptr;
        for (const BomLine& l : bom.lines) {
            if (l.cut_mm > 0.0 && l.function.empty()) fixed_rails += l.qty;
            if (l.cut_mm > 0.0 && l.function == "slides") sliding_rails += l.qty;
            if (l.desc.find("CAP 8 40X40") != std::string::npos) cap_line = &l;
        }
        CHECK(fixed_rails == 1 && sliding_rails == 2, "tagged rails are their own BOM line");
        CHECK(cap_line && cap_line->function == "powered" && cap_line->qty == 1,
              "connector tag reaches its BOM line");
        const char* md = "/tmp/alu_test_fn_bom.md";
        std::string err;
        CHECK(write_bom_md(md, bom, cat, "tags", &err), "tagged md writes");
        {
            std::ifstream f(md);
            std::string all((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            CHECK(all.find("SLIDES") != std::string::npos && all.find("POWERED") != std::string::npos,
                  "markdown shows the tags");
        }
        std::remove(md);

        const char* path = "/tmp/alu_test_fn.aluframe";
        CHECK(doc.save(path, &err), "tagged document saves");
        AluDoc back;
        CHECK(AluDoc::load(path, &back, &err), "tagged document loads");
        CHECK(back.rails.size() == 3 && back.rails[1].function == "slides" &&
                  back.rails[0].function.empty(),
              "rail tags round-trip");
        CHECK(back.connectors.size() == 1 && back.connectors[0].function == "powered",
              "connector tag round-trips");
        // A foreign tag is rejected, not silently kept.
        {
            std::ifstream f(path);
            std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            const size_t at = text.find("\"slides\"");
            CHECK(at != std::string::npos, "tag written");
            if (at != std::string::npos) text.replace(at, 8, "\"flying\"");
            std::ofstream o(path, std::ios::trunc); o << text;
        }
        CHECK(!AluDoc::load(path, &back, &err), "unknown tag refused on load");
        std::remove(path);
    }

    // --- rail handles: the rail grid ------------------------------------------
    {
        const AluProfileSpec* p4040 = cat.profile("item-8-4040");
        const AluProfileSpec* p8040 = cat.profile("item-8-8040");
        const AluProfileSpec* p3030 = cat.profile("item-6-3030");
        const AluProfileSpec* p2020 = cat.profile("owned-2020-unverified");
        CHECK(p4040 && near(line_module_mm(*p4040), 40.0, 1e-12), "line 8 module is 40 mm");
        CHECK(p4040 && near(rail_pitch_mm(*p4040), 20.0, 1e-12), "40x40 lives on the 20 mm lattice");
        CHECK(p8040 && near(rail_pitch_mm(*p8040), 20.0, 1e-12), "80x40 is line 8: 20 mm too");
        CHECK(p3030 && near(rail_pitch_mm(*p3030), 15.0, 1e-12), "line 6 30x30 lives on 15 mm");
        CHECK(p2020 && near(rail_pitch_mm(*p2020), 10.0, 1e-12), "line 5 20x20 lives on 10 mm");
        AluProfileSpec odd;
        odd.line = 7;
        odd.w_mm = 45.0;
        odd.h_mm = 90.0;
        CHECK(near(rail_pitch_mm(odd), 22.5, 1e-12), "unknown line: half the smaller side");
        // On its own lattice every face and every slot centre line of every
        // catalog profile is a whole number of pitches from the centre line.
        bool on_lattice = true;
        for (const AluProfileSpec& p : cat.profiles) {
            const double pitch = rail_pitch_mm(p);
            auto whole = [&](double v) { return near(v / pitch, std::round(v / pitch), 1e-9); };
            on_lattice &= whole(p.w_mm * 0.5) && whole(p.h_mm * 0.5);
            for (const SlotLine& sl : slot_lines(p))
                on_lattice &= whole(sl.surface.x) && whole(sl.surface.y);
        }
        CHECK(on_lattice, "faces and slot lines of every profile sit on its lattice");
        CHECK(near(quantize(233.0, 20.0), 240.0, 1e-12) && near(quantize(229.9, 20.0), 220.0, 1e-12) &&
                  near(quantize(-233.0, 20.0), -240.0, 1e-12),
              "quantize rounds to the nearest step");

        // An end drag far from every target lands on whole pitches; Alt is free.
        AluDoc doc;
        const AluRail lone = add_rail(&doc, {0.0, 0.0, 20.0}, {1.0, 0.0, 0.0}, 400.0);
        const auto none = rail_end_targets(doc, cat, lone, 1);
        CHECK(none.empty(), "a lone rail has nothing to snap to");
        RailSnap s = pick_end_snap(doc, cat, lone, 1, none, 447.3, 8.0, false);
        CHECK(s.kind == RailSnapKind::Grid && near(s.value, 440.0, 1e-9), "length quantizes to the pitch");
        CHECK(near(s.mine.x, 440.0, 1e-9), "the glyph sits on the moved end");
        s = pick_end_snap(doc, cat, lone, 1, none, 3.0, 8.0, false);
        CHECK(near(s.value, 20.0, 1e-9), "never shorter than one pitch on the grid");
        s = pick_end_snap(doc, cat, lone, 1, none, 447.3, 8.0, true);
        CHECK(s.kind == RailSnapKind::None && near(s.value, 447.3, 1e-9), "Alt drags free");
        s = pick_end_snap(doc, cat, lone, 0, none, 447.3, 8.0, false);
        CHECK(near(s.value, 440.0, 1e-9) && near(s.mine.x, -40.0, 1e-9),
              "the start end stretches away from the fixed end");
        const AluRail start_moved = rail_with_length(lone, 0, 440.0);
        CHECK(near(start_moved.place.origin.x, -40.0, 1e-9) &&
                  near(rail_end_point(start_moved, 1).x, 400.0, 1e-9),
              "rail_with_length keeps the other end where it is");
        // A slide puts the start plane (along) or centre line (across) on the lattice.
        AluDoc off;
        const AluRail q = add_rail(&off, {7.0, 113.0, 20.0}, {1.0, 0.0, 0.0}, 300.0);
        s = pick_slide_snap(off, cat, q, {0.0, 1.0, 0.0}, {}, 50.0, 2.0, false);
        CHECK(s.kind == RailSnapKind::Grid && near(q.place.origin.y + s.value, 160.0, 1e-9),
              "slid across, the centre line lands on the lattice");
        s = pick_slide_snap(off, cat, q, {1.0, 0.0, 0.0}, {}, 30.0, 2.0, false);
        CHECK(near(q.place.origin.x + s.value, 40.0, 1e-9), "slid along, the start lands on the lattice");
    }

    // --- rail handles: the plane a body handle slides in ---------------------------
    {
        AluDoc doc;
        const AluRail flat = add_rail(&doc, {0.0, 0.0, 20.0}, {-1.0, 0.0, 0.0}, 400.0);
        const AluRail post = add_rail(&doc, {0.0, 0.0, 0.0}, {0.0, 0.0, 1.0}, 400.0);
        glm::dvec3 d1, d2, n;
        rail_slide_plane(flat, glm::normalize(glm::dvec3(0.3, 0.8, -0.5)), &d1, &d2, &n);
        CHECK(near(d1.x, 1.0, 1e-9) && near(d2.y, 1.0, 1e-9) && near(std::abs(n.z), 1.0, 1e-9),
              "a horizontal rail slides along and across on its horizontal plane");
        rail_slide_plane(flat, glm::normalize(glm::dvec3(0.0, 1.0, -0.05)), &d1, &d2, &n);
        CHECK(near(d1.x, 1.0, 1e-9) && near(d2.z, 1.0, 1e-9) && near(std::abs(n.y), 1.0, 1e-9),
              "seen level, it slides in the upright plane through its axis (up and down)");
        rail_slide_plane(post, glm::normalize(glm::dvec3(0.5, 0.85, -0.3)), &d1, &d2, &n);
        CHECK(near(d1.z, 1.0, 1e-9) && near(d2.x, 1.0, 1e-9) && near(std::abs(n.y), 1.0, 1e-9),
              "a post slides in the upright plane that faces the viewer");
        rail_slide_plane(flat, glm::dvec3(1.0, 0.0, 0.0), &d1, &d2, &n);
        CHECK(near(std::abs(n.x), 1.0, 1e-9) && near(std::abs(glm::dot(d1, flat.place.axis)), 0.0, 1e-9) &&
                  near(std::abs(glm::dot(d2, flat.place.axis)), 0.0, 1e-9),
              "seen end-on, it slides across in both section directions");
    }

    // --- rail handles: magnetic targets -----------------------------------------
    {
        // JOINT: a rail stretched toward a crossing rail butts onto its near face.
        AluDoc doc;
        const AluRail base = add_rail(&doc, {0.0, 0.0, 20.0}, {1.0, 0.0, 0.0}, 600.0);
        const AluRail post = add_rail(&doc, {300.0, 20.0, 20.0}, {0.0, 1.0, 0.0}, 200.0);
        const AluRail cross = add_rail(&doc, {0.0, 400.0, 20.0}, {1.0, 0.0, 0.0}, 600.0);
        auto t = rail_end_targets(doc, cat, post, 1);
        CHECK(find_snap(t, RailSnapKind::Joint, 360.0, cross.id) != nullptr,
              "stretching toward a crossing rail offers the butt joint on its near face");
        CHECK(!has_value(t, 400.0), "never through the crossing rail to its far face");
        RailSnap s = pick_end_snap(doc, cat, post, 1, t, 353.0, 10.0, false);
        CHECK(s.kind == RailSnapKind::Joint && near(s.value, 360.0, 1e-9) && s.rail == cross.id,
              "near the face, the end snaps flush onto it");
        AluDoc joined = doc;
        joined.rails[1].length_mm = s.value;
        CHECK(detect_joints(joined, cat).size() == 2, "the snapped end is a joint detect_joints sees");
        s = pick_end_snap(doc, cat, post, 1, t, 333.0, 10.0, false);
        CHECK(s.kind == RailSnapKind::Grid && near(s.value, 340.0, 1e-9), "away from it, the grid");
        bool all_long = true;
        for (const RailSnap& c : t) all_long &= c.value >= 10.0;
        CHECK(all_long, "no target behind the fixed end or under 10 mm");
        CHECK(!find_snap(t, RailSnapKind::Joint, 0.0, base.id), "the rail it starts from is no target");

        // END / MID / RECT against a parallel rail beside it.
        AluDoc par;
        const AluRail p = add_rail(&par, {0.0, 0.0, 20.0}, {1.0, 0.0, 0.0}, 500.0);
        const AluRail r = add_rail(&par, {100.0, 300.0, 20.0}, {1.0, 0.0, 0.0}, 200.0);
        t = rail_end_targets(par, cat, r, 1);
        CHECK(find_snap(t, RailSnapKind::End, 400.0, p.id) != nullptr, "END: flush with the other rail's end");
        CHECK(find_snap(t, RailSnapKind::Mid, 150.0, p.id) != nullptr, "MID: flush with its middle");
        CHECK(find_snap(t, RailSnapKind::Rect, 500.0, p.id) != nullptr,
              "RECT: the opposite side's length closes the rectangle");
        CHECK(pick_end_snap(par, cat, r, 1, t, 497.0, 8.0, false).kind == RailSnapKind::Rect &&
                  pick_end_snap(par, cat, r, 1, t, 398.0, 8.0, false).kind == RailSnapKind::End,
              "the nearest target within the tolerance wins");

        // Collinear rails: end to end, never into one another.
        AluDoc line;
        const AluRail a = add_rail(&line, {0.0, 0.0, 20.0}, {1.0, 0.0, 0.0}, 200.0);
        const AluRail b = add_rail(&line, {300.0, 0.0, 20.0}, {1.0, 0.0, 0.0}, 200.0);
        t = rail_end_targets(line, cat, a, 1);
        CHECK(find_snap(t, RailSnapKind::End, 300.0, b.id) != nullptr, "collinear: end meets end");
        CHECK(!has_value(t, 500.0) && !has_value(t, 400.0) && !has_value(t, 200.0 + 200.0),
              "collinear: no target inside or past the other rail");

        // SLOT and TRACK on a rail it rests on: a rail laid across the top of another.
        AluDoc stack;
        const AluRail under = add_rail(&stack, {100.0, 0.0, 20.0}, {0.0, 1.0, 0.0}, 400.0);
        const AluRail over = add_rail(&stack, {0.0, 200.0, 60.0}, {1.0, 0.0, 0.0}, 60.0);
        t = rail_end_targets(stack, cat, over, 1);
        CHECK(find_snap(t, RailSnapKind::Slot, 100.0, under.id) != nullptr,
              "SLOT: the end over the centre line of the top slot it rests on");
        CHECK(find_snap(t, RailSnapKind::Track, 80.0, under.id) != nullptr &&
                  find_snap(t, RailSnapKind::Track, 120.0, under.id) != nullptr,
              "TRACK: flush with either face of the rail underneath");
        CHECK(pick_end_snap(stack, cat, over, 1, t, 104.0, 6.0, false).kind == RailSnapKind::Slot,
              "a stacked rail snaps onto the slot");

        // Slides: side against side, flush ends, and another rail's end on its face.
        AluDoc side;
        const AluRail s1 = add_rail(&side, {0.0, 0.0, 20.0}, {1.0, 0.0, 0.0}, 400.0);
        const AluRail s2 = add_rail(&side, {37.0, 100.0, 20.0}, {1.0, 0.0, 0.0}, 400.0);
        auto across = rail_slide_targets(side, cat, s2, {0.0, 1.0, 0.0});
        CHECK(find_snap(across, RailSnapKind::Face, -60.0, s1.id) != nullptr,
              "FACE: slid across until it lies against its neighbour");
        s = pick_slide_snap(side, cat, s2, {0.0, 1.0, 0.0}, across, -57.0, 6.0, false);
        CHECK(s.kind == RailSnapKind::Face && near(s.value, -60.0, 1e-9), "the side snaps flush");
        CHECK(pick_slide_snap(side, cat, s2, {0.0, 1.0, 0.0}, across, -98.0, 6.0, false).kind !=
                  RailSnapKind::Track,
              "centre lines in line would put one rail inside the other: refused");
        auto along = rail_slide_targets(side, cat, s2, {1.0, 0.0, 0.0});
        CHECK(find_snap(along, RailSnapKind::End, -37.0, s1.id) != nullptr,
              "END: slid along until the ends are flush");
        AluDoc tee;
        const AluRail bar = add_rail(&tee, {40.0, 300.0, 20.0}, {1.0, 0.0, 0.0}, 200.0);
        const AluRail leg = add_rail(&tee, {100.0, 70.0, 20.0}, {0.0, 1.0, 0.0}, 200.0);
        auto toward = rail_slide_targets(tee, cat, bar, {0.0, 1.0, 0.0});
        // bar's -Y face is at y = 280, the leg's end at y = 270
        CHECK(find_snap(toward, RailSnapKind::Joint, -10.0, leg.id) != nullptr,
              "JOINT: slid until another rail's end butts onto its face");
        s = pick_slide_snap(tee, cat, bar, {0.0, 1.0, 0.0}, toward, -13.0, 6.0, false);
        CHECK(s.kind == RailSnapKind::Joint && near(s.value, -10.0, 1e-9), "and it snaps there");
    }

    // --- rail handles: connectors and mounts follow --------------------------------
    {
        AluDoc f;
        const AluRail A = add_rail(&f, {0.0, 0.0, 20.0}, {1.0, 0.0, 0.0}, 600.0);
        const AluRail B = add_rail(&f, {0.0, 400.0, 20.0}, {1.0, 0.0, 0.0}, 480.0);
        const AluRail C = add_rail(&f, {20.0, 20.0, 20.0}, {0.0, 1.0, 0.0}, 360.0);
        const AluRail D = add_rail(&f, {580.0, 20.0, 20.0}, {0.0, 1.0, 0.0}, 200.0);
        const AluRail M = add_rail(&f, {40.0, 120.0, 20.0}, {1.0, 0.0, 0.0}, 520.0);
        const auto joints = detect_joints(f, cat);
        CHECK(joints.size() == 5, "the test frame has five butt joints");
        const AluPartSpec* angle = cat.part("item-angle-set-8-4040");
        const AluProfileSpec* spec = cat.profile("item-8-4040");
        CHECK(angle && spec, "angle set and profile in the catalog");
        uint32_t bracket_mc = 0, bracket_md = 0, cap = 0;
        for (const JointHit& h : joints) {
            AluConnector c;
            c.id = f.take_id();
            c.part = angle->key;
            c.joint_rail_a = h.rail_a;
            c.joint_end_a = h.end_a;
            c.joint_rail_b = h.rail_b;
            CHECK(bracket_placement(*f.rail(h.rail_a), h.end_a, *f.rail(h.rail_b), *spec, *angle, 0,
                                    &c.place),
                  "bracket placement builds");
            if (h.rail_a == M.id && h.rail_b == C.id) bracket_mc = c.id;
            if (h.rail_a == M.id && h.rail_b == D.id) bracket_md = c.id;
            f.connectors.push_back(c);
        }
        {
            // The corner of C's foot on A: against C's +X side, on A's top... face, centred on z.
            for (const AluConnector& c : f.connectors)
                if (c.joint_rail_a == C.id && c.joint_end_a == 0) {
                    CHECK(glm::length(c.place.origin - glm::dvec3(40.0, 20.0, 0.0)) < 1e-9 &&
                              glm::length(c.place.axis - glm::dvec3(0.0, 0.0, 1.0)) < 1e-12,
                          "bracket corner against the rail's side, centred on the joint");
                    CHECK(bracket_side(c.place, A) == 1, "its leg runs along +A, where A has room");
                }
        }
        {
            const AluPartSpec* cap_part = cat.part("item-cap-8-4040");
            AluConnector c;
            c.id = f.take_id();
            c.part = cap_part ? cap_part->key : "";
            c.joint_rail_a = D.id;
            c.joint_end_a = 1;
            CHECK(cap_part && end_connector_placement(D, 1, *spec, &c.place), "cap on D's free end");
            cap = c.id;
            f.connectors.push_back(c);
        }
        AluMount mount;
        mount.id = f.take_id();
        mount.rail = M.id;
        mount.t_mm = 100.0;
        mount.bolts.push_back({});
        f.mounts.push_back(mount);
        auto conn = [](const AluDoc& d, uint32_t id) -> const AluConnector* {
            for (const AluConnector& c : d.connectors) if (c.id == id) return &c;
            return nullptr;
        };
        auto motion = [](const RailEditPlan& p, uint32_t id) -> const BodyMotion* {
            for (const BodyMotion& m : p.motions) if (m.id == id) return &m;
            return nullptr;
        };
        auto apply = [](const glm::dmat4& m, const glm::dvec3& p) {
            return glm::dvec3(m * glm::dvec4(p, 1.0));
        };
        std::string why;

        // Stretch D's free end 200 -> 300: the cap rides the end, nothing else moves.
        RailEditPlan plan;
        CHECK(plan_rail_edit(f, cat, {rail_with_length(D, 1, 300.0)}, &plan, &why), why.c_str());
        CHECK(plan.follow.moved.size() == 1 && plan.follow.moved[0] == cap && plan.follow.unseated.empty(),
              "stretching an end moves its cap and only its cap");
        CHECK(conn(plan.after, cap) &&
                  glm::length(conn(plan.after, cap)->place.origin - glm::dvec3(580.0, 320.0, 20.0)) < 1e-9,
              "the cap sits on the new end face");
        const BodyMotion* md = motion(plan, D.id);
        CHECK(md && glm::length(apply(md->matrix, {580.0, 220.0, 20.0}) - glm::dvec3(580.0, 320.0, 20.0)) < 1e-9 &&
                  glm::length(apply(md->matrix, {600.0, 20.0, 40.0}) - glm::dvec3(600.0, 20.0, 40.0)) < 1e-9,
              "the rail's solid stretches from its fixed end");
        const BodyMotion* mc = motion(plan, cap);
        CHECK(mc && glm::length(apply(mc->matrix, {580.0, 220.0, 20.0}) - glm::dvec3(580.0, 320.0, 20.0)) < 1e-9,
              "the cap's solid moves with the end");
        CHECK(f.rail(D.id)->length_mm == 200.0 && glm::length(conn(f, cap)->place.origin -
                                                              glm::dvec3(580.0, 220.0, 20.0)) < 1e-9,
              "planning never touches the document it starts from");

        // Slide the crossbar M 100 up its posts: both brackets come along.
        CHECK(plan_rail_edit(f, cat, {rail_moved(M, {0.0, 100.0, 0.0})}, &plan, &why), why.c_str());
        CHECK(plan.follow.unseated.empty() && plan.follow.moved.size() == 2,
              "sliding a crossbar along its posts keeps both joints");
        const BodyMotion* mb = motion(plan, bracket_mc);
        CHECK(mb && glm::length(apply(mb->matrix, conn(f, bracket_mc)->place.origin) -
                                (conn(f, bracket_mc)->place.origin + glm::dvec3(0.0, 100.0, 0.0))) < 1e-9,
              "the bracket on the long post slides with it");
        CHECK(conn(plan.after, bracket_md) && bracket_side(conn(f, bracket_md)->place, D) == 1 &&
                  bracket_side(conn(plan.after, bracket_md)->place, D) == -1,
              "near the post's end the bracket's leg turns to the side with room");
        CHECK(plan.follow.riding.size() == 1 && motion(plan, mount.id) &&
                  glm::length(apply(motion(plan, mount.id)->matrix, {140.0, 140.0, 20.0}) -
                              glm::dvec3(140.0, 240.0, 20.0)) < 1e-9,
              "a part mounted on the crossbar rides along");
        CHECK(detect_joints(plan.after, cat).size() == 5, "the frame did not come apart");

        // Pull it off its posts: both joints go, and say so.
        CHECK(plan_rail_edit(f, cat, {rail_moved(M, {30.0, 0.0, 0.0})}, &plan, &why), why.c_str());
        CHECK(plan.follow.unseated.size() == 2 && !conn(plan.after, bracket_mc) && !conn(plan.after, bracket_md),
              "brackets whose joint is gone are unseated");
        CHECK(motion(plan, bracket_mc) && motion(plan, bracket_mc)->erase, "their solids go too");

        // Cut it shorter from the start: the left joint goes, the mount stays put
        // (and is released when its seat is no longer on the rail).
        CHECK(plan_rail_edit(f, cat, {rail_with_length(M, 0, 480.0)}, &plan, &why), why.c_str());
        CHECK(plan.follow.unseated.size() == 1 && conn(plan.after, bracket_md) && plan.follow.released.empty() &&
                  near(plan.after.mounts[0].t_mm, 60.0, 1e-9),
              "re-cut from the start: the mount keeps its place, measured from the new start");
        CHECK(plan_rail_edit(f, cat, {rail_with_length(M, 0, 400.0)}, &plan, &why), why.c_str());
        CHECK(plan.follow.released.size() == 1 && plan.after.mounts.empty(), "a seat cut off is released");
        CHECK(!plan_rail_edit(f, cat, {rail_with_length(M, 1, 4.0)}, &plan, &why) &&
                  why.find("10 MM") != std::string::npos,
              "a rail under 10 mm is refused");

        // Undo of a drag: the plan's motions carry the mesh exactly onto the
        // edited records, and the document it started from is the undo step.
        EditMesh mesh0;
        std::vector<std::pair<uint32_t, uint32_t>> map0;
        CHECK(build_frame_mesh(f, cat, &mesh0, &map0), "test frame materializes");
        const std::string before_path = "/tmp/alu_test_drag_before.aluframe";
        const std::string after_path = "/tmp/alu_test_drag_after.aluframe";
        auto text = [](const std::string& p) {
            std::ifstream in(p);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        };
        std::string err;
        f.mounts.clear(); // mounted parts are imported meshes; this check is rails + connectors
        CHECK(f.save(before_path, &err), err.c_str());
        const std::string saved_before = text(before_path);
        const Bom bom_before = make_bom(f, cat);
        // The crossbar slid 60 up its posts while D is stretched 100 taller:
        // two rails, two brackets and a cap move, nothing is unseated.
        const std::vector<AluRail> edit = {rail_moved(M, {0.0, 60.0, 0.0}), rail_with_length(D, 1, 300.0)};
        CHECK(plan_rail_edit(f, cat, edit, &plan, &why), why.c_str());
        CHECK(plan.motions.size() == 5 && plan.follow.unseated.empty(), "five solids move, none go");
        EditMesh mesh1 = mesh0;
        std::vector<uint32_t> erase;
        bool ops_ok = true;
        for (const BodyMotion& m : plan.motions) {
            std::vector<uint32_t> solids;
            for (const auto& [id, sid] : map0) if (id == m.id) solids.push_back(sid);
            if (m.erase) { erase.insert(erase.end(), solids.begin(), solids.end()); continue; }
            geom::OperationResult res = geom::evaluate(mesh1, geom::TransformBodies{solids, m.matrix});
            ops_ok &= res.ok();
            if (res.ok()) mesh1 = std::move(res.mesh);
        }
        CHECK(ops_ok && erase.empty(), "the drag's motions evaluate through the geometry boundary");
        EditMesh regen;
        std::vector<std::pair<uint32_t, uint32_t>> map1;
        CHECK(build_frame_mesh(plan.after, cat, &regen, &map1), "edited frame materializes");
        bool same = map0.size() == map1.size();
        for (const auto& [id, sid] : map0) {
            uint32_t sid1 = ~0u;
            for (const auto& [id1, s1] : map1) if (id1 == id) sid1 = s1;
            glm::dvec3 lo0, hi0, lo1, hi1;
            solid_bounds(mesh1, sid, &lo0, &hi0);
            solid_bounds(regen, sid1, &lo1, &hi1);
            same &= sid1 != ~0u && glm::length(lo0 - lo1) < 1e-3 && glm::length(hi0 - hi1) < 1e-3;
        }
        CHECK(same, "after the motions every solid matches its regenerated record");
        CHECK(text(before_path) == saved_before && f.save(after_path, &err) && text(after_path) == saved_before,
              "the pre-drag document is untouched: undo restores it bit for bit");
        const Bom bom_after = make_bom(plan.after, cat);
        bool bom_same = bom_before.lines.size() == bom_after.lines.size();
        for (size_t i = 0; bom_same && i < bom_before.lines.size(); ++i)
            bom_same &= bom_before.lines[i].cut_mm == bom_after.lines[i].cut_mm &&
                        bom_before.lines[i].qty == bom_after.lines[i].qty;
        CHECK(!bom_same, "the BOM follows the drag");
        RailEditPlan again;
        CHECK(plan_rail_edit(f, cat, edit, &again, &why) && again.motions.size() == plan.motions.size(),
              "redo replays the same plan");
        CHECK(plan.after.save(after_path, &err) && again.after.save(before_path, &err) &&
                  text(after_path) == text(before_path),
              "redo lands on the same records");
        std::remove(before_path.c_str());
        std::remove(after_path.c_str());

        // The GPU end-drag preview moves one end ring of the rail: a rail solid
        // has vertices on its two end planes only.
        bool rings_only = true;
        for (const auto& [id, sid] : map0) {
            const AluRail* r = f.rail(id);
            if (!r) continue;
            const glm::dvec3 u = glm::normalize(r->place.axis);
            for (uint32_t t = 0; t < (uint32_t)mesh0.tris.size(); ++t) {
                if (mesh0.tri_solid[t] != sid) continue;
                for (int k = 0; k < 3; ++k) {
                    const double s = glm::dot(glm::dvec3(mesh0.pos[mesh0.tris[t][k]]) - r->place.origin, u);
                    rings_only &= near(s, 0.0, 1e-3) || near(s, r->length_mm, 1e-3);
                }
            }
        }
        CHECK(rings_only, "rail solids have vertices on their end planes only");
    }

    std::printf("alu_test: %d checks, %d failures\n", checks, fails);
    return fails > 0 ? 1 : 0;
}
