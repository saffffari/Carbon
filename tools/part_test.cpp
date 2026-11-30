// Headless self-test of sketch features (src/sketch/part.*, part_json.*):
// replay through geom::evaluate, plane references that follow an edited
// feature, Add/Cut/Intersect/Through, refusal without partial results, stable
// body identity, material provenance, face matching, .carbon-part round trip
// and rejection of malformed documents. Exits non-zero on any failure.
#include "geom/validate.hpp"
#include "primitives.hpp"
#include "sketch/part.hpp"
#include "sketch/part_json.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace photon;
using namespace photon::sketch;

static int checks = 0, fails = 0;
#define CHECK(cond, msg)                                                         \
    do {                                                                         \
        ++checks;                                                                \
        if (!(cond)) {                                                           \
            ++fails;                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
        }                                                                        \
    } while (0)

static bool near(double a, double b, double tol = 1e-3) { return std::fabs(a - b) <= tol; }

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

static void solid_bounds(const EditMesh& em, uint32_t solid, glm::dvec3* lo, glm::dvec3* hi) {
    *lo = glm::dvec3(1e300);
    *hi = glm::dvec3(-1e300);
    for (uint32_t v : em.solid_verts(solid)) {
        *lo = glm::min(*lo, glm::dvec3(em.pos[v]));
        *hi = glm::max(*hi, glm::dvec3(em.pos[v]));
    }
}

static uint32_t body_count(const EditMesh& em) {
    std::vector<uint8_t> present(em.solid_count, 0);
    for (uint32_t s : em.tri_solid)
        if (s < present.size()) present[s] = 1;
    uint32_t n = 0;
    for (uint8_t p : present) n += p;
    return n;
}

static Relation rel(RelationKind kind, Ref a, Ref b = Ref::none(), double value = 0.0) {
    Relation r;
    r.kind = kind;
    r.a = a;
    r.b = b;
    r.value = value;
    return r;
}

// A w x h rectangle with one corner on the origin, fully defined. Returns the
// ids of its bottom and right lines.
static Sketch rect_sketch(double w, double h, uint32_t* bottom = nullptr,
                          uint32_t* right = nullptr) {
    Sketch s;
    const std::vector<uint32_t> lines = s.add_rectangle({0, 0}, {w * 0.9, h * 1.1});
    s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[0]), Ref::none(), w));
    s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[1]), Ref::none(), h));
    s.add_relation(rel(RelationKind::Coincident, Ref::point(s.entity(lines[0])->a),
                       Ref::point(kOrigin)));
    if (bottom) *bottom = lines[0];
    if (right) *right = lines[1];
    return s;
}

static Sketch hole_sketch(double x, double y, double diameter) {
    Sketch s;
    const uint32_t c = s.add_circle(s.add_point({x + 1.0, y - 2.0}), diameter * 0.4);
    s.add_relation(rel(RelationKind::Diameter, Ref::entity(c), Ref::none(), diameter));
    s.add_relation(rel(RelationKind::DistanceX, Ref::point(kOrigin), Ref::entity(c), x));
    s.add_relation(rel(RelationKind::DistanceY, Ref::point(kOrigin), Ref::entity(c), y));
    return s;
}

static bool valid_solids(const EditMesh& em) { return geom::validate_solids(em).ok; }

int main() {
    const EditMesh empty;

    // --- one feature: a plate from a sketch on XY ---------------------------------
    Part part;
    uint32_t plate_bottom = 0, plate_right = 0;
    uint32_t f_plate = 0;
    {
        Feature f;
        f.name = "PLATE";
        f.sketch = rect_sketch(100, 60, &plate_bottom, &plate_right);
        f.mode = FeatureMode::NewBody;
        f.distance = 6.35;
        f.material = 2;
        f_plate = part.add(f);
        const ReplayResult r = replay(empty, part);
        CHECK(r.ok && body_count(r.mesh) == 1, "plate replays to one body");
        CHECK(valid_solids(r.mesh), "plate is a closed solid");
        CHECK(near(solid_volume(r.mesh, r.states[0].created), 100 * 60 * 6.35),
              "plate volume");
        CHECK(!r.mesh.tri_material.empty() && r.mesh.tri_material[0] == 2,
              "feature material lands on the new body");
        CHECK(r.states.size() == 1 && r.states[0].created == 0, "state records the body");
    }

    // --- sketch on the plate's top (cap reference), cut a through hole -------------
    uint32_t f_hole = 0;
    {
        const ReplayResult base = replay(empty, part);
        // Pick the top face the way the app would: by centre and normal.
        const PlaneRef top = match_face(part, base.states, {50, 30, 6.35}, {0, 0, 1}, 0, 1e-4);
        CHECK(top.kind == PlaneKind::FeatureCap && top.feature == f_plate && top.end && !top.flip,
              "top face matches the plate's end cap");
        const PlaneRef bottom = match_face(part, base.states, {50, 30, 0}, {0, 0, -1}, 0, 1e-4);
        CHECK(bottom.kind == PlaneKind::FeatureCap && !bottom.end && bottom.flip,
              "bottom face matches the start cap, flipped");
        const PlaneRef side = match_face(part, base.states, {100, 30, 3}, {1, 0, 0}, 0, 1e-4);
        CHECK(side.kind == PlaneKind::FeatureSide && side.feature == f_plate &&
                  side.entity == plate_right,
              "side face matches the swept right line");
        {
            // After a cut is sketched on the top face, that face still belongs
            // to the plate: the cut's own sketch plane is not a face it made.
            Part with_cut = part;
            Feature cut;
            cut.plane = top;
            cut.sketch = hole_sketch(70, 40, 4.0);
            cut.mode = FeatureMode::Cut;
            cut.distance = -3.0;
            cut.targets = {{f_plate, kNone}};
            const uint32_t f_cut = with_cut.add(cut);
            const ReplayResult cut_states = replay(empty, with_cut);
            const PlaneRef again =
                match_face(with_cut, cut_states.states, {50, 30, 6.35}, {0, 0, 1}, 0, 1e-4);
            CHECK(cut_states.ok && again.kind == PlaneKind::FeatureCap && again.feature == f_plate &&
                      again.end,
                  "the top face keeps the plate's name after a pocket is cut in it");
            const PlaneRef floor =
                match_face(with_cut, cut_states.states, {70, 40, 3.35}, {0, 0, 1}, 0, 1e-4);
            CHECK(floor.kind == PlaneKind::FeatureCap && floor.feature == f_cut && floor.end,
                  "the pocket floor is the cut's end cap");
        }
        const PlaneRef other = match_face(part, base.states, {50, 30, 2}, {0, 0, 1}, 0, 1e-4);
        CHECK(other.kind == PlaneKind::Fixed, "a plane that is not a face of it stays fixed");
        const PlaneRef wrong_body = match_face(part, base.states, {50, 30, 6.35}, {0, 0, 1}, 7,
                                               1e-4);
        CHECK(wrong_body.kind == PlaneKind::Fixed, "a face of another body is never guessed");

        Feature f;
        f.name = "HOLE";
        f.plane = top;
        f.sketch = hole_sketch(20, 15, 5.0);
        f.mode = FeatureMode::Cut;
        f.distance = -1.0;
        f.through = true;
        f.targets = {{f_plate, kNone}};
        f_hole = part.add(f);
        const ReplayResult r = replay(empty, part);
        CHECK(r.ok && valid_solids(r.mesh), "through hole replays to a valid solid");
        const double hole = 3.14159265358979 * 2.5 * 2.5 * 6.35;
        CHECK(near(solid_volume(r.mesh, 0), 100 * 60 * 6.35 - hole, 0.5), "hole volume removed");
        CHECK(r.states[1].distance > 6.35, "through spans the plate with a margin");
        CHECK(body_count(r.mesh) == 1 && r.states[1].bodies == std::vector<uint32_t>{0},
              "the cut keeps the body's identity");
        CHECK(r.mesh.tri_material[0] == 2, "material survives the cut");
    }

    // --- retype the plate's thickness: the hole's plane follows --------------------
    {
        Part edited = part;
        edited.feature(f_plate)->distance = 12.0;
        const ReplayResult r = replay(empty, edited);
        CHECK(r.ok && valid_solids(r.mesh), "thicker plate replays");
        CHECK(near(r.states[1].frame.origin.z, 12.0), "the hole sketch moved to the new top");
        const double hole = 3.14159265358979 * 2.5 * 2.5 * 12.0;
        CHECK(near(solid_volume(r.mesh, 0), 100 * 60 * 12.0 - hole, 1.0),
              "the hole still goes through");
        glm::dvec3 lo, hi;
        solid_bounds(r.mesh, 0, &lo, &hi);
        CHECK(near(hi.z, 12.0) && near(lo.z, 0.0), "plate is 12 thick");

        // Retype a sketch dimension: the plate grows, the hole stays put.
        Part wider = part;
        Sketch& sk = wider.feature(f_plate)->sketch;
        uint32_t width_rel = 0;
        for (const Relation& x : sk.relations)
            if (x.kind == RelationKind::Distance && x.a == Ref::entity(plate_bottom))
                width_rel = x.id;
        CHECK(sk.set_value(width_rel, 150.0), "retype the plate width");
        const ReplayResult w = replay(empty, wider);
        solid_bounds(w.mesh, 0, &lo, &hi);
        CHECK(w.ok && near(hi.x, 150.0) && near(hi.y, 60.0), "plate is 150 wide");
    }

    // --- a second body on a side face; add, intersect -------------------------------
    {
        Part p = part;
        const ReplayResult base = replay(empty, p);
        const PlaneRef side = match_face(p, base.states, {100, 30, 3}, {1, 0, 0}, 0, 1e-4);
        Feature boss;
        boss.name = "BOSS";
        boss.plane = side;
        boss.sketch = rect_sketch(10, 6.35);
        boss.mode = FeatureMode::Add;
        boss.distance = 8.0;
        boss.targets = {{f_plate, kNone}};
        const uint32_t f_boss = p.add(boss);
        ReplayResult r = replay(empty, p);
        CHECK(r.ok && valid_solids(r.mesh) && body_count(r.mesh) == 1, "boss joins the plate");
        glm::dvec3 lo, hi;
        solid_bounds(r.mesh, 0, &lo, &hi);
        CHECK(near(hi.x, 108.0), "boss sticks 8 out of the side face");

        // The side reference follows the plate's width.
        Sketch& sk = p.feature(f_plate)->sketch;
        for (const Relation& x : sk.relations)
            if (x.kind == RelationKind::Distance && x.a == Ref::entity(plate_bottom))
                sk.set_value(x.id, 130.0);
        r = replay(empty, p);
        solid_bounds(r.mesh, 0, &lo, &hi);
        CHECK(r.ok && near(hi.x, 138.0), "boss rides the side face when the plate widens");

        // A separate body, then Intersect trims it against a block.
        Feature post;
        post.name = "POST";
        post.plane.kind = PlaneKind::Origin;
        post.plane.axis = 0;
        post.plane.offset = 20.0;
        post.sketch = hole_sketch(30, 30, 20.0);
        post.mode = FeatureMode::NewBody;
        post.distance = 40.0;
        const uint32_t f_post = p.add(post);
        r = replay(empty, p);
        CHECK(r.ok && body_count(r.mesh) == 2 && r.states.back().created == 1,
              "new body gets the next id and leaves the plate alone");
        CHECK(near(r.states.back().frame.origin.z, 20.0), "offset plane sits 20 above XY");
        Feature trim;
        trim.name = "TRIM";
        trim.plane.kind = PlaneKind::Origin;
        trim.plane.axis = 0;
        trim.plane.offset = 30.0;
        trim.sketch = rect_sketch(200, 200);
        trim.mode = FeatureMode::Intersect;
        trim.distance = 10.0;
        trim.targets = {{f_post, kNone}};
        p.add(trim);
        r = replay(empty, p);
        CHECK(r.ok && valid_solids(r.mesh), "intersect replays");
        solid_bounds(r.mesh, 1, &lo, &hi);
        CHECK(near(lo.z, 30.0) && near(hi.z, 40.0), "intersect keeps the slab between 30 and 40");
        solid_bounds(r.mesh, 0, &lo, &hi);
        CHECK(near(hi.z, 6.35), "the plate is untouched by the intersect");

        // Dependencies guard removal.
        std::string why;
        CHECK(!p.remove(f_plate, &why) && !why.empty(), "a feature others depend on stays");
        CHECK(!p.remove(f_post, &why), "a feature whose body is targeted stays");
        CHECK(p.remove(f_boss, &why), "an independent feature can go");
        CHECK(replay(empty, p).ok, "the list still replays after removal");
    }

    // --- refusal: nothing partial comes back ------------------------------------------
    {
        Part bad = part;
        bad.feature(f_hole)->targets = {{99, kNone}};
        ReplayResult r = replay(empty, bad);
        CHECK(!r.ok && r.failed_feature == f_hole && r.mesh.empty(),
              "missing target refuses and returns no mesh");
        CHECK(r.message.find("F2") != std::string::npos, "the message names the feature");

        bad = part;
        bad.feature(f_hole)->through = false;
        bad.feature(f_hole)->distance = 0.0;
        r = replay(empty, bad);
        CHECK(!r.ok && r.status == geom::OpStatus::InvalidParams, "zero depth refuses");

        bad = part;
        Sketch open;
        open.add_line(open.add_point({0, 0}), open.add_point({10, 0}));
        bad.feature(f_hole)->sketch = open;
        r = replay(empty, bad);
        CHECK(!r.ok && r.status == geom::OpStatus::OpenProfile, "open profile refuses");

        bad = part;
        bad.feature(f_hole)->through = false;
        bad.feature(f_hole)->distance = 5.0; // a blind cut pointing away from the plate
        r = replay(empty, bad);
        CHECK(!r.ok && r.status == geom::OpStatus::NoEffect, "a cut that removes nothing refuses");

        // Through does not care which way the depth pointed.
        Part either = part;
        either.feature(f_hole)->distance = 5.0;
        r = replay(empty, either);
        CHECK(r.ok && near(solid_volume(r.mesh, 0),
                           100 * 60 * 6.35 - 3.14159265358979 * 6.25 * 6.35, 0.5),
              "a through cut goes through whichever way it was dragged");

        bad = part;
        bad.feature(f_hole)->plane.feature = 77;
        r = replay(empty, bad);
        CHECK(!r.ok && r.status == geom::OpStatus::InvalidTargets, "missing plane feature refuses");

        // A cut that would remove the whole body.
        bad = part;
        Feature wipe;
        wipe.plane.kind = PlaneKind::Origin;
        wipe.mode = FeatureMode::Cut;
        wipe.distance = 50.0;
        wipe.targets = {{f_plate, kNone}};
        Sketch cover; // a rectangle that swallows the plate
        cover.add_rectangle({-200, -200}, {300, 300});
        wipe.sketch = cover;
        bad.add(wipe);
        r = replay(empty, bad);
        CHECK(!r.ok && r.status == geom::OpStatus::EmptyResult, "removing the whole body refuses");
    }

    // --- a seed body is targeted by its solid id and survives ---------------------------
    {
        const EditMesh seed = EditMesh::from_mesh(make_box(40, 40, 10));
        Part p;
        Feature f;
        f.name = "DRILL";
        f.plane.kind = PlaneKind::Origin;
        f.plane.offset = 10.0;
        f.sketch = hole_sketch(0, 0, 6.0);
        f.mode = FeatureMode::Cut;
        f.distance = -1.0;
        f.through = true;
        f.targets = {{0, 0}};
        p.add(f);
        const ReplayResult r = replay(seed, p);
        CHECK(r.ok && valid_solids(r.mesh), "cut into an imported body replays");
        CHECK(near(solid_volume(r.mesh, 0), 40 * 40 * 10 - 3.14159265358979 * 9 * 10, 1.0),
              "seed body lost the hole's volume");
        CHECK(body_feature(r.states, 0) == 0, "a seed body has no creating feature");
    }

    // --- one body of a part as a geometry asset ------------------------------------------------
    {
        Part p = part;
        Feature post;
        post.plane.kind = PlaneKind::Origin;
        post.plane.offset = 20.0;
        post.sketch = hole_sketch(30, 30, 20.0);
        post.mode = FeatureMode::NewBody;
        post.distance = 40.0;
        const uint32_t f_post = p.add(post);
        EditMesh all, one;
        std::string why;
        CHECK(part_mesh(p, 0, &all, &why) && body_count(all) == 2, "the whole part is two bodies");
        CHECK(part_mesh(p, f_post, &one, &why) && body_count(one) == 1 && one.solid_count == 1,
              "one feature's body comes out alone as solid 0");
        glm::dvec3 lo, hi;
        solid_bounds(one, 0, &lo, &hi);
        CHECK(near(lo.z, 20.0) && near(hi.z, 60.0) && valid_solids(one),
              "it keeps its place in the part and is a closed solid");
        CHECK(part_mesh(p, f_plate, &one, &why) &&
                  near(solid_volume(one, 0), 100 * 60 * 6.35 - 3.14159265358979 * 6.25 * 6.35, 0.5),
              "a body carries the cuts later features made in it");
        CHECK(!part_mesh(p, f_hole, &one, &why) && !why.empty(), "a cut feature creates no body");
        CHECK(!part_mesh(p, 99, &one, &why), "an unknown feature is refused");
    }

    // --- determinism ------------------------------------------------------------------------
    {
        const ReplayResult a = replay(empty, part), b = replay(empty, part);
        CHECK(a.ok && b.ok && a.mesh.pos.size() == b.mesh.pos.size() &&
                  std::memcmp(a.mesh.pos.data(), b.mesh.pos.data(),
                              a.mesh.pos.size() * sizeof(glm::vec3)) == 0 &&
                  a.mesh.tris.size() == b.mesh.tris.size() &&
                  std::memcmp(a.mesh.tris.data(), b.mesh.tris.data(),
                              a.mesh.tris.size() * sizeof(glm::uvec3)) == 0,
              "replay is deterministic");
    }

    // --- .carbon-part round trip -------------------------------------------------------------
    {
        Part p = part;
        p.name = "test part";
        p.features[1].fixed_loops.push_back({{60, 40}, {70, 40}, {70, 50}, {60, 50}});
        const alu::JValue json = part_to_json(p);
        Part back;
        std::string why;
        CHECK(part_from_json(json, &back, &why), "document parses back");
        CHECK(alu::json_write(part_to_json(back)) == alu::json_write(json),
              "round trip is exact");
        const ReplayResult a = replay(empty, p), b = replay(empty, back);
        CHECK(a.ok && b.ok && near(solid_volume(a.mesh, 0), solid_volume(b.mesh, 0), 1e-9),
              "the reloaded part replays to the same solid");
        CHECK(near(solid_volume(a.mesh, 0), 100 * 60 * 6.35 - 3.14159265358979 * 6.25 * 6.35 -
                                               10 * 10 * 6.35, 0.5),
              "the fixed loop is cut too");

        const std::filesystem::path dir =
            std::filesystem::temp_directory_path() / "carbon-part-test";
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        const std::string path = (dir / "plate.carbon-part").string();
        CHECK(save_part(path, p, &why), "save to a new path");
        CHECK(!save_part(path, p, &why), "an existing file is never replaced");
        Part loaded;
        CHECK(load_part(path, &loaded, &why) && loaded.features.size() == 2, "load from disk");
        std::filesystem::remove_all(dir);

        // Malformed documents are rejected whole.
        auto mutate = [&](const char* what, auto&& change) {
            alu::JValue broken = part_to_json(p);
            change(broken);
            Part out;
            out.name = "untouched";
            std::string err;
            const bool ok = part_from_json(broken, &out, &err);
            ++checks;
            if (ok || out.name != "untouched" || err.empty()) {
                ++fails;
                std::fprintf(stderr, "FAIL: malformed document accepted: %s\n", what);
            }
        };
        auto member = [](alu::JValue& o, const char* key) -> alu::JValue& {
            for (size_t i = 0; i < o.keys.size(); ++i)
                if (o.keys[i] == key) return o.array[i];
            return o;
        };
        mutate("wrong schema", [&](alu::JValue& d) { member(d, "schema") = alu::JValue::of("x"); });
        mutate("wrong units", [&](alu::JValue& d) { member(d, "units") = alu::JValue::of("in"); });
        mutate("zero distance", [&](alu::JValue& d) {
            member(member(d, "features").array[0], "distance") = alu::JValue::of(0.0);
        });
        mutate("unknown mode", [&](alu::JValue& d) {
            member(member(d, "features").array[0], "mode") = alu::JValue::of("revolve");
        });
        mutate("duplicate feature id", [&](alu::JValue& d) {
            member(member(d, "features").array[1], "id") = alu::JValue::of(1.0);
        });
        mutate("plane on a later feature", [&](alu::JValue& d) {
            member(member(member(d, "features").array[1], "plane"), "feature") =
                alu::JValue::of(9.0);
        });
        mutate("relation on a missing entity", [&](alu::JValue& d) {
            alu::JValue& sk = member(member(d, "features").array[0], "sketch");
            member(member(sk, "relations").array[0], "a") = alu::JValue::of("L99");
        });
        mutate("conflicting relations", [&](alu::JValue& d) {
            alu::JValue& sk = member(member(d, "features").array[0], "sketch");
            alu::JValue r = alu::JValue::make_object();
            r.set("id", alu::JValue::of(90.0));
            r.set("kind", alu::JValue::of("vertical"));
            r.set("a", alu::JValue::of("L1"));
            member(sk, "relations").push(std::move(r));
        });
        mutate("cut without a target", [&](alu::JValue& d) {
            member(member(d, "features").array[1], "targets") = alu::JValue::make_array();
        });
        mutate("non-finite point", [&](alu::JValue& d) {
            alu::JValue& sk = member(member(d, "features").array[0], "sketch");
            member(sk, "points").array[0].array[1] = alu::JValue::of("nan");
        });
    }

    // --- arcs, splines and the new relations through replay and .carbon-part -----------------
    {
        Part p;
        p.name = "curves";
        Feature f;
        f.name = "ROUNDED";
        {
            Sketch& s = f.sketch;
            const std::vector<uint32_t> lines = s.add_rectangle({0, 0}, {60, 40});
            s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[0]), Ref::none(), 60.0));
            s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[1]), Ref::none(), 40.0));
            s.add_relation(rel(RelationKind::Coincident, Ref::point(s.entity(lines[0])->a), Ref::point(kOrigin)));
            std::vector<uint32_t> corners;
            for (uint32_t l : lines) corners.push_back(s.entity(l)->a);
            for (uint32_t c : corners) s.fillet(c, 6.0);
            // A closed spline hole, its first point fixed, and a hole tangent
            // to the bottom line with its centre on the vertical midline.
            const uint32_t q0 = s.add_point({20, 15});
            const uint32_t q1 = s.add_point({30, 12});
            const uint32_t q2 = s.add_point({36, 20});
            const uint32_t q3 = s.add_point({26, 28});
            s.add_spline({q0, q1, q2, q3, q0});
            Relation fx = rel(RelationKind::Fix, Ref::point(q0), Ref::none(), 20.0);
            fx.value2 = 15.0;
            s.add_relation(fx);
            const uint32_t hc = s.add_point({48, 9});
            const uint32_t hole = s.add_circle(hc, 3.0);
            s.add_relation(rel(RelationKind::Tangent, Ref::entity(lines[0]), Ref::entity(hole)));
            s.add_relation(rel(RelationKind::Radius, Ref::entity(hole), Ref::none(), 3.0));
            const uint32_t axis = s.add_line(s.add_point({50, -5}), s.add_point({50, 45}), true);
            s.add_relation(rel(RelationKind::Vertical, Ref::entity(axis)));
            const uint32_t m = s.add_point({52, 30});
            Relation sym = rel(RelationKind::Symmetric, Ref::point(m), Ref::entity(hole));
            sym.c = Ref::entity(axis);
            s.add_relation(sym);
        }
        f.mode = FeatureMode::NewBody;
        f.distance = 5.0;
        p.add(f);
        int open = -1;
        const geom::Profile prof = p.features[0].sketch.profile(&open);
        CHECK(prof.loops.size() == 3 && open == 0, "rounded plate, spline hole, tangent hole: three loops");
        const ReplayResult a = replay(empty, p);
        const double plate = 60 * 40 - 4 * (36 - 3.14159265358979 * 9);
        CHECK(a.ok && valid_solids(a.mesh), "a sketch with arcs and splines replays to a valid solid");
        const double v = a.ok ? solid_volume(a.mesh, 0) : 0.0;
        CHECK(v < plate * 5.0 - 3.14159265358979 * 9 * 5.0 * 0.99 && v > plate * 5.0 * 0.85,
              "both holes are cut from the rounded plate");
        const alu::JValue json = part_to_json(p);
        const std::string text = alu::json_write(json);
        CHECK(text.find("\"kind\": \"arc\"") != std::string::npos &&
                  text.find("\"kind\": \"spline\"") != std::string::npos &&
                  text.find("\"pts\"") != std::string::npos && text.find("\"value2\"") != std::string::npos &&
                  text.find("\"symmetric\"") != std::string::npos,
              "arcs, splines, c, pts and value2 are written");
        Part back;
        std::string why;
        CHECK(part_from_json(json, &back, &why), "the curved part parses back");
        CHECK(alu::json_write(part_to_json(back)) == text, "and round trips exactly");
        const ReplayResult b = replay(empty, back);
        CHECK(b.ok && near(solid_volume(b.mesh, 0), v, 1e-9), "the reloaded part replays to the same solid");

        auto member = [](alu::JValue& o, const char* key) -> alu::JValue& {
            for (size_t i = 0; i < o.keys.size(); ++i)
                if (o.keys[i] == key) return o.array[i];
            return o;
        };
        auto rejected = [&](const char* what, auto&& change) {
            alu::JValue broken = part_to_json(p);
            change(member(member(broken, "features").array[0], "sketch"));
            Part out;
            std::string err;
            ++checks;
            if (part_from_json(broken, &out, &err) || err.empty()) {
                ++fails;
                std::fprintf(stderr, "FAIL: malformed curve accepted: %s\n", what);
            }
        };
        auto first_of = [&](alu::JValue& sk, const char* list, const char* kind) -> alu::JValue& {
            for (alu::JValue& row : member(sk, list).array)
                if (row.str("kind") == kind) return row;
            return sk;
        };
        rejected("arc without a centre", [&](alu::JValue& sk) {
            member(first_of(sk, "entities", "arc"), "c") = alu::JValue::of(9999.0);
        });
        rejected("spline naming a missing point", [&](alu::JValue& sk) {
            member(first_of(sk, "entities", "spline"), "pts").array[1] = alu::JValue::of(9999.0);
        });
        rejected("tangent side 3", [&](alu::JValue& sk) {
            member(first_of(sk, "relations", "tangent"), "value") = alu::JValue::of(3.0);
        });
        rejected("symmetric without its line", [&](alu::JValue& sk) {
            member(first_of(sk, "relations", "symmetric"), "c") = alu::JValue::of("P9999");
        });
        rejected("a second fix holding the same point elsewhere", [&](alu::JValue& sk) {
            alu::JValue extra = first_of(sk, "relations", "fix");
            member(extra, "id") = alu::JValue::of(900.0);
            member(extra, "value") = alu::JValue::of(1000.0);
            member(sk, "relations").push(std::move(extra));
        });
    }

    // --- files written before arcs read unchanged ---------------------------------------------
    {
        // A point coincident with a circle used to mean its centre; such a
        // file keeps that meaning (the relation names the centre point now).
        const char* old = R"({"points": [[1, 12, 7], [2, 12, 7], [3, 40, 7]],
            "entities": [{"id": 1, "kind": "circle", "a": 1, "radius": 3},
                         {"id": 2, "kind": "line", "a": 2, "b": 3}],
            "relations": [{"id": 1, "kind": "coincident", "a": "P2", "b": "C1"},
                          {"id": 2, "kind": "horizontal", "a": "L2"},
                          {"id": 3, "kind": "diameter", "a": "C1", "value": 6}],
            "next": [4, 3, 4]})";
        alu::JValue value;
        std::string why;
        Sketch s;
        CHECK(alu::json_parse(old, &value, &why) && sketch_from_json(value, &s, &why), "an old sketch loads");
        CHECK(s.relations.size() == 3 && s.relations[0].b == Ref::point(1) && near(s.at(2).x, 12.0, 1e-12) &&
                  near(s.at(2).y, 7.0, 1e-12) && near(s.entity(1)->size, 3.0, 1e-12),
              "its point-circle coincident still means the centre; nothing moved");
        // Written today, a point on a circle stays on the circle.
        Sketch t;
        const uint32_t c = t.add_circle(t.add_point({0, 0}), 5.0);
        const uint32_t q = t.add_point({4, 4});
        t.add_relation(rel(RelationKind::Coincident, Ref::point(q), Ref::entity(c)));
        Sketch t2;
        CHECK(sketch_from_json(sketch_to_json(t), &t2, &why) && t2.relations[0].b == Ref::entity(c) &&
                  near(glm::length(t2.at(q) - t2.at(t2.entity(c)->a)), t2.entity(c)->size, 1e-9) &&
                  t2.at(q) == t.at(q),
              "a point on a circle round trips as a point on a circle");
        // A hand-written tangent without its side takes it from the geometry.
        const char* hand = R"({"points": [[1, 0, 0], [2, 50, 0], [3, 20, -8]],
            "entities": [{"id": 1, "kind": "line", "a": 1, "b": 2},
                         {"id": 2, "kind": "circle", "a": 3, "radius": 8}],
            "relations": [{"id": 1, "kind": "tangent", "a": "C2", "b": "L1"}]})";
        Sketch h;
        CHECK(alu::json_parse(hand, &value, &why) && sketch_from_json(value, &h, &why) &&
                  h.relations[0].value == -1.0,
              "a tangent written without its side takes the side the circle is on");
    }

    std::printf("part_test: %d checks, %d failed\n", checks, fails);
    return fails == 0 ? 0 : 1;
}
