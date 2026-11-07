// Headless self-test of the Aluframe core (ALUFRAME.md A0): JSON round-trip,
// catalog load, T-slot section validity and dimensions, rail solids through
// geom::evaluate with mandatory solid validation, joint detection, thread
// guessing, BOM aggregation, and .aluframe document round-trip. Exits
// non-zero on any failure.
#include "alu/bom.hpp"
#include "alu/catalog.hpp"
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

    std::printf("alu_test: %d checks, %d failures\n", checks, fails);
    return fails > 0 ? 1 : 0;
}
