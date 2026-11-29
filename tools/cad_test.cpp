// Headless contract of the exact modeling core (src/cad/): typed
// expressions and parameters, every timeline feature evaluated through the
// OpenCASCADE adapter, stable topological names that survive upstream edits,
// failures that leave the rest of the timeline standing, the rollback
// marker, incremental replay, .carbon round trip, exact STEP round trip and
// tessellation for the viewport. Exits non-zero on any failure.
#include "cad/document_json.hpp"
#include "cad/model.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace photon;
using namespace photon::cad;

static int checks = 0, fails = 0;
#define CHECK(cond, msg)                                                         \
    do {                                                                         \
        ++checks;                                                                \
        if (!(cond)) {                                                           \
            ++fails;                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
        }                                                                        \
    } while (0)

static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }
static const double kPi = 3.14159265358979323846;

// --- builders ------------------------------------------------------------------

static Feature sketch_rect(PlaneRef plane, glm::dvec2 a, glm::dvec2 b) {
    SketchF s;
    s.plane = plane;
    s.sketch.add_rectangle(a, b);
    return Feature{0, "", false, s};
}

static Feature sketch_circle(PlaneRef plane, glm::dvec2 c, double r) {
    SketchF s;
    s.plane = plane;
    const uint32_t p = s.sketch.add_point(c);
    s.sketch.add_circle(p, r);
    return Feature{0, "", false, s};
}

static Feature extrude(uint32_t sketch, double d, Op op = Op::NewBody, std::vector<BodyKey> targets = {}) {
    ExtrudeF e;
    e.profile.sketch = sketch;
    e.distance = Expr(d);
    e.op = op;
    e.targets = targets;
    return Feature{0, "", false, e};
}

static double total_volume(const Model& m) {
    double v = 0.0;
    for (const BodyInfo& b : m.bodies()) v += b.volume;
    return v;
}

static double body_volume(const Model& m, BodyKey k) {
    const int i = m.body_index(k);
    return i < 0 ? -1.0 : m.bodies()[(size_t)i].volume;
}

static int face_named(const Model& m, uint32_t body, const std::string& name) {
    for (uint32_t f = 0; f < m.face_count(body); ++f)
        if (m.face_name(body, f) == name) return (int)f;
    return -1;
}

// Edges of `body` whose name contains every fragment.
static std::vector<EdgeRef> edges_with(const Model& m, uint32_t body, std::vector<std::string> frags) {
    std::vector<EdgeRef> out;
    for (uint32_t e = 0; e < m.edge_count(body); ++e) {
        const std::string n = m.edge_name(body, e);
        bool all = true;
        for (const std::string& f : frags)
            if (n.find(f) == std::string::npos) all = false;
        if (!all) continue;
        EdgeInfo info;
        m.edge_info(body, e, &info);
        out.push_back(m.edge_ref(body, e, info.mid));
    }
    return out;
}

static Evaluation run(const Document& doc) {
    Evaluation ev = evaluate(doc);
    if (!ev.ok) std::fprintf(stderr, "  (evaluation: %s)\n", ev.message.c_str());
    return ev;
}

static void test_expressions() {
    double v = 0.0;
    std::string err;
    Lookup none = [](const std::string&, double*, Dim*) { return false; };
    CHECK(eval("12.5", Dim::Length, 1.0, none, &v) && near(v, 12.5, 1e-12), "plain number");
    CHECK(eval("1 in", Dim::Length, 1.0, none, &v) && near(v, 25.4, 1e-12), "inch suffix");
    CHECK(eval("2", Dim::Length, 25.4, none, &v) && near(v, 50.8, 1e-12), "bare number in document inches");
    CHECK(eval("(10 + 2) * 3 / 4", Dim::Length, 1.0, none, &v) && near(v, 9.0, 1e-12), "arithmetic");
    CHECK(eval("2 ^ 3", Dim::Scalar, 1.0, none, &v) && near(v, 8.0, 1e-12), "power");
    CHECK(eval("sqrt(16) + abs(-2)", Dim::Scalar, 1.0, none, &v) && near(v, 6.0, 1e-12), "functions");
    CHECK(eval("90 deg", Dim::Angle, 1.0, none, &v) && near(v, 90.0, 1e-12), "degrees");
    CHECK(eval("pi rad", Dim::Angle, 1.0, none, &v) && near(v, 180.0, 1e-9), "radians");
    CHECK(eval("cos(60)", Dim::Scalar, 1.0, none, &v) && near(v, 0.5, 1e-12), "trig in degrees");
    CHECK(!eval("5 mm", Dim::Angle, 1.0, none, &v, &err), "length refused as angle");
    CHECK(!eval("width", Dim::Length, 1.0, none, &v, &err) && err.find("UNKNOWN") != std::string::npos,
          "unknown name refused");
    CHECK(!eval("2.5", Dim::Count, 1.0, none, &v, &err), "fractional count refused");
    CHECK(!eval("1 / 0", Dim::Scalar, 1.0, none, &v, &err), "division by zero refused");
    CHECK(!eval("3 +", Dim::Scalar, 1.0, none, &v, &err), "dangling operator refused");

    std::vector<Parameter> ps = {{"width", "120", Dim::Length, "", 0.0},
                                 {"half", "width / 2 + 3", Dim::Length, "", 0.0},
                                 {"n", "4", Dim::Count, "", 0.0}};
    CHECK(resolve_parameters(&ps, 1.0, &err), "parameters resolve");
    CHECK(near(ps[1].value, 63.0, 1e-12), "parameter refers to another (bare number = document units)");
    std::vector<Parameter> cyc = {{"a", "b + 1", Dim::Length, "", 0.0}, {"b", "a + 1", Dim::Length, "", 0.0}};
    CHECK(!resolve_parameters(&cyc, 1.0, &err) && err.find("ITSELF") != std::string::npos, "cycle refused");
    CHECK(!valid_name("sin") && !valid_name("2x") && valid_name("wall_t"), "parameter names");
    CHECK(referenced_names("a * b + sqrt(c)") == std::vector<std::string>({"a", "b", "c"}), "references listed");
}

int main() {
    test_expressions();
    if (!kernel_available()) {
        std::printf("cad_test: %d checks, %d failures (kernel not built: exact tests skipped)\n", checks, fails);
        return fails ? 1 : 0;
    }
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "carbon_cad_test";
    std::filesystem::create_directories(tmp);

    // --- a plate: sketch, extrude, named faces ----------------------------------------
    Document doc;
    doc.params.push_back({"len", "40", Dim::Length, "", 0.0});
    doc.params.push_back({"thick", "10", Dim::Length, "", 0.0});
    const uint32_t s1 = doc.add(sketch_rect(PlaneRef{}, {0, 0}, {40, 20}));
    Feature ex1 = extrude(s1, 10.0);
    std::get<ExtrudeF>(ex1.data).distance.text = "thick";
    const uint32_t e1 = doc.add(ex1);
    const BodyKey plate{e1, 0};
    {
        Evaluation ev = run(doc);
        CHECK(ev.ok, "plate builds");
        CHECK(ev.model.bodies().size() == 1, "one body");
        CHECK(near(body_volume(ev.model, plate), 40 * 20 * 10, 1e-6), "plate volume");
        CHECK(face_named(ev.model, 0, "F2.end") >= 0 && face_named(ev.model, 0, "F2.start") >= 0, "cap names");
        int sides = 0;
        for (uint32_t f = 0; f < ev.model.face_count(0); ++f)
            if (ev.model.face_name(0, f).rfind("F2.side.L", 0) == 0) ++sides;
        CHECK(sides == 4, "four side faces named after their sketch lines");
        FaceInfo top;
        CHECK(ev.model.face_info(0, (uint32_t)face_named(ev.model, 0, "F2.end"), &top) &&
                  top.type == SurfaceType::Plane && near(top.frame.z.z, 1.0, 1e-9) && near(top.frame.origin.z, 10, 1e-9),
              "top face is the plane z = 10, normal up");
        CHECK(ev.model.bodies()[0].closed, "plate is a closed solid");
    }

    // --- sketch on the top face, cut a circle through ---------------------------------
    PlaneRef on_top;
    on_top.kind = PlaneKind::Face;
    on_top.face = FaceRef{plate, "F2.end", {20, 10, 10}, {0, 0, 1}};
    const uint32_t s2 = doc.add(sketch_circle(on_top, {10, 10}, 3.0));
    Feature cut = extrude(s2, -10.0, Op::Cut);
    std::get<ExtrudeF>(cut.data).extent = Extent::Through;
    const uint32_t e2 = doc.add(cut);
    {
        Evaluation ev = run(doc);
        CHECK(ev.ok, "through cut builds");
        CHECK(near(body_volume(ev.model, plate), 8000 - kPi * 9 * 10, 1e-3), "hole removes a cylinder");
        bool wall = false;
        for (uint32_t f = 0; f < ev.model.face_count(0); ++f)
            if (ev.model.face_name(0, f).rfind("F4.side.C", 0) == 0) wall = true;
        CHECK(wall, "hole wall named after the circle");
        CHECK(face_named(ev.model, 0, "F2.end") >= 0, "top face keeps its name through the cut");
    }

    // --- fillet the top long edges, then retype the thickness ---------------------------
    {
        Evaluation ev = run(doc);
        auto tops = edges_with(ev.model, 0, {"F2.end", "F2.side.L"});
        CHECK(tops.size() == 4, "four top edges found by name");
        FilletF f;
        f.edges = tops;
        f.radius = Expr(2.0);
        doc.add(Feature{0, "", false, f});
        Evaluation ev2 = run(doc);
        CHECK(ev2.ok, "fillet builds");
        CHECK(body_volume(ev2.model, plate) < body_volume(ev.model, plate), "fillet removes material");
        int blends = 0;
        for (uint32_t k = 0; k < ev2.model.face_count(0); ++k)
            if (ev2.model.face_name(0, k).find(".fillet.") != std::string::npos) ++blends;
        CHECK(blends == 4, "fillet faces named after their edges");
    }
    const double before = run(doc).model.bodies()[0].volume;
    doc.params[1].expr = "16"; // thick: the fillet must still find its edges
    {
        Evaluation ev = run(doc);
        CHECK(ev.ok, "retyped thickness replays through the fillet");
        CHECK(ev.model.bodies()[0].volume > before, "thicker plate");
        FaceInfo top;
        CHECK(ev.model.face_info(0, (uint32_t)face_named(ev.model, 0, "F2.end"), &top) &&
                  near(top.frame.origin.z, 16, 1e-9),
              "the sketch-on-face moved with the top");
    }
    doc.params[1].expr = "10";

    // --- failure leaves the rest standing; rollback marker ------------------------------
    {
        Document bad = doc;
        FilletF f;
        Evaluation ev = run(bad);
        f.edges = edges_with(ev.model, 0, {"F2.start", "F2.side.L"});
        f.radius = Expr(50.0);
        const uint32_t fb = bad.add(Feature{0, "", false, f});
        Evaluation ev2 = evaluate(bad);
        CHECK(!ev2.ok && ev2.failed == fb, "an impossible fillet fails by name");
        CHECK(ev2.results.back().state == FeatureState::Failed && !ev2.results.back().message.empty(),
              "the failure has a status line");
        CHECK(ev2.model.bodies().size() == 1 && near(ev2.model.bodies()[0].volume, ev.model.bodies()[0].volume, 1e-6),
              "the failed feature changed nothing");
        bad.marker = 2;
        Evaluation ev3 = evaluate(bad);
        CHECK(ev3.ok && near(ev3.model.bodies()[0].volume, 8000, 1e-6), "rolled back to the plate");
        CHECK(ev3.results[2].state == FeatureState::RolledBack, "later features are rolled back");
        bad.marker = bad.features.size();
        bad.features.back().suppressed = true;
        CHECK(evaluate(bad).ok, "suppressing the failed feature clears the failure");
    }

    // --- incremental replay ---------------------------------------------------------------
    {
        Document d = doc;
        std::vector<std::pair<uint32_t, std::string>> errs;
        resolve(&d, &errs);
        Evaluator ev;
        Evaluation a = ev.run(d, errs);
        Evaluation b = ev.run(d, errs);
        CHECK(a.ok && b.ok && b.replayed == 0, "unchanged document replays nothing");
        std::get<FilletF>(d.features.back().data).radius = Expr(1.5);
        Evaluation c = ev.run(d, errs);
        CHECK(c.ok && c.replayed == 1, "retyping the last feature replays only it");
    }

    // --- chamfer, shell, press pull, delete face --------------------------------------------
    {
        Document d;
        PrimitiveF box;
        box.a = Expr(30.0);
        box.b = Expr(30.0);
        box.c = Expr(30.0);
        const uint32_t b1 = d.add(Feature{0, "", false, box});
        const BodyKey k{b1, 0};
        Evaluation ev = run(d);
        CHECK(ev.ok && near(body_volume(ev.model, k), 27000, 1e-6), "box primitive");
        CHECK(face_named(ev.model, 0, "F1.top") >= 0 && face_named(ev.model, 0, "F1.bottom") >= 0, "box face words");
        ChamferF ch;
        ch.edges = edges_with(ev.model, 0, {"F1.top", "F1.front"});
        ch.distance = Expr(2.0);
        CHECK(ch.edges.size() == 1, "one top-front edge");
        d.add(Feature{0, "", false, ch});
        Evaluation ev2 = run(d);
        CHECK(ev2.ok && near(body_volume(ev2.model, k), 27000 - 0.5 * 2 * 2 * 30, 1e-6), "chamfer removes a prism");

        ShellF sh;
        sh.body = k;
        sh.faces = {FaceRef{k, "F1.top", {15, 15, 30}, {0, 0, 1}}};
        sh.thickness = Expr(2.0);
        const uint32_t shid = d.add(Feature{0, "", false, sh});
        Evaluation ev3 = run(d);
        CHECK(ev3.ok, "shell builds");
        CHECK(body_volume(ev3.model, k) < 27000 * 0.5, "shell hollows the box");
        bool inner = false;
        for (uint32_t f = 0; f < ev3.model.face_count(0); ++f)
            if (ev3.model.face_name(0, f).rfind("F" + std::to_string(shid) + ".inner.", 0) == 0) inner = true;
        CHECK(inner, "inner walls named after the faces they offset");

        Document p;
        const uint32_t pb = p.add(Feature{0, "", false, box});
        PressPullF pp;
        pp.face = FaceRef{{pb, 0}, "F1.top", {15, 15, 30}, {0, 0, 1}};
        pp.distance = Expr(5.0);
        p.add(Feature{0, "", false, pp});
        PlaneRef top;
        top.kind = PlaneKind::Face;
        top.face = FaceRef{{pb, 0}, "F1.top", {15, 15, 35}, {0, 0, 1}};
        const uint32_t sk = p.add(sketch_circle(top, {15, 15}, 4));
        p.add(extrude(sk, 3.0, Op::Join));
        Evaluation evp = run(p);
        CHECK(evp.ok && near(body_volume(evp.model, {pb, 0}), 30 * 30 * 35 + kPi * 16 * 3, 1e-3),
              "press pull, then a boss on the pulled face");
        std::get<PressPullF>(p.features[1].data).distance = Expr(-5.0);
        Evaluation evq = run(p);
        CHECK(evq.ok && near(body_volume(evq.model, {pb, 0}), 30 * 30 * 25 + kPi * 16 * 3, 1e-3),
              "pushing instead keeps the boss on the same face");

        // Delete the chamfer face: the body heals back to a box.
        Document q = d;
        q.features.resize(2);
        q.marker = 2;
        Evaluation evd = run(q);
        int chf = -1;
        for (uint32_t f = 0; f < evd.model.face_count(0); ++f)
            if (evd.model.face_name(0, f).find(".chamfer.") != std::string::npos) chf = (int)f;
        CHECK(chf >= 0, "chamfer face found");
        DeleteFaceF del;
        FaceInfo fi;
        evd.model.face_info(0, (uint32_t)chf, &fi);
        del.faces = {evd.model.face_ref(0, (uint32_t)chf, fi.center)};
        q.add(Feature{0, "", false, del});
        Evaluation eve = run(q);
        CHECK(eve.ok && near(body_volume(eve.model, k), 27000, 1e-4), "delete face heals the chamfer away");
    }

    // --- shell after booleans and a fillet (a compound-wrapped solid) -----------------------
    {
        Document d;
        PrimitiveF box;
        box.a = Expr(80.0);
        box.b = Expr(40.0);
        box.c = Expr(20.0);
        const uint32_t b1 = d.add(Feature{0, "", false, box});
        const BodyKey k{b1, 0};
        PlaneRef top;
        top.kind = PlaneKind::Face;
        top.face = FaceRef{k, "F1.top", {40, 20, 20}, {0, 0, 1}};
        const uint32_t sk = d.add(sketch_circle(top, {30, 20}, 6.0));
        Feature cut = extrude(sk, -5.0, Op::Cut);
        std::get<ExtrudeF>(cut.data).extent = Extent::Through;
        d.add(cut);
        Evaluation ev = run(d);
        FilletF f;
        f.edges = edges_with(ev.model, 0, {"F1.front", "F1.top"});
        f.radius = Expr(3.0);
        d.add(Feature{0, "", false, f});
        Evaluation ev2 = run(d);
        ShellF sh;
        sh.body = k;
        sh.faces = {FaceRef{k, "F1.front", {40, 0, 8}, {0, -1, 0}}};
        sh.thickness = Expr(2.0);
        d.add(Feature{0, "", false, sh});
        Evaluation ev3 = run(d);
        CHECK(ev2.ok && ev3.ok, "shell after a cut and a fillet builds");
        CHECK(ev3.ok && body_volume(ev3.model, k) < 0.5 * body_volume(ev2.model, k),
              "and really hollows the body");
    }

    // --- revolve, sweep, loft ------------------------------------------------------------
    {
        Document d;
        PlaneRef xz;
        xz.kind = PlaneKind::XZ;
        const uint32_t s = d.add(sketch_rect(xz, {10, 0}, {15, 20}));
        RevolveF r;
        r.profile.sketch = s;
        r.axis.kind = AxisKind::Z;
        r.angle = Expr(360.0);
        d.add(Feature{0, "", false, r});
        Evaluation ev = run(d);
        CHECK(ev.ok && near(total_volume(ev.model), kPi * (15 * 15 - 10 * 10) * 20, 1e-2), "revolved ring volume");
        std::get<RevolveF>(d.features[1].data).angle = Expr(90.0);
        Evaluation ev2 = run(d);
        CHECK(ev2.ok && near(total_volume(ev2.model), kPi * (225 - 100) * 20 / 4, 1e-2), "quarter revolve");
        CHECK(face_named(ev2.model, 0, "F2.start") >= 0 && face_named(ev2.model, 0, "F2.end") >= 0,
              "partial revolve has named caps");
    }
    {
        Document d;
        PlaneRef yz;
        yz.kind = PlaneKind::YZ;
        const uint32_t prof = d.add(sketch_circle(yz, {0, 0}, 2.0));
        CurveF path;
        path.kind = CurveKind::Polyline;
        path.points = {{0, 0, 0}, {50, 0, 0}};
        const uint32_t pc = d.add(Feature{0, "", false, path});
        SweepF sw;
        sw.profile.sketch = prof;
        sw.path.feature = pc;
        d.add(Feature{0, "", false, sw});
        Evaluation ev = run(d);
        CHECK(ev.ok && near(total_volume(ev.model), kPi * 4 * 50, 1e-2), "swept rod volume");
    }
    {
        Document d;
        const uint32_t a = d.add(sketch_rect(PlaneRef{}, {-10, -10}, {10, 10}));
        PlaneRef up;
        up.offset = Expr(30.0);
        const uint32_t b = d.add(sketch_rect(up, {-5, -5}, {5, 5}));
        LoftF l;
        l.sections = {ProfileRef{a, {}}, ProfileRef{b, {}}};
        l.ruled = true;
        d.add(Feature{0, "", false, l});
        Evaluation ev = run(d);
        // Frustum of a square pyramid: h/3 (A1 + A2 + sqrt(A1 A2)).
        CHECK(ev.ok && near(total_volume(ev.model), 30.0 / 3.0 * (400 + 100 + 200), 1e-2), "ruled loft volume");
    }

    // --- hole with counterbore, combine, mirror, pattern, move, split ----------------------
    {
        Document d;
        PrimitiveF box;
        box.a = Expr(40.0);
        box.b = Expr(40.0);
        box.c = Expr(10.0);
        const uint32_t b1 = d.add(Feature{0, "", false, box});
        const BodyKey k{b1, 0};
        HoleF h;
        h.face = FaceRef{k, "F1.top", {20, 20, 10}, {0, 0, 1}};
        h.points = {{20, 20, 10}};
        h.diameter = Expr(5.0);
        h.head = HoleHead::Counterbore;
        h.head_diameter = Expr(9.0);
        h.head_depth = Expr(4.0);
        d.add(Feature{0, "", false, h});
        Evaluation ev = run(d);
        const double expect = 16000 - kPi * 2.5 * 2.5 * 6 - kPi * 4.5 * 4.5 * 4;
        CHECK(ev.ok && near(body_volume(ev.model, k), expect, 1e-2), "counterbored through hole volume");

        PrimitiveF cyl;
        cyl.kind = PrimitiveKind::Cylinder;
        cyl.frame.origin = {0, 0, 0};
        cyl.a = Expr(10.0);
        cyl.b = Expr(30.0);
        const uint32_t c1 = d.add(Feature{0, "", false, cyl});
        CombineF cb;
        cb.target = k;
        cb.tools = {{c1, 0}};
        cb.op = Op::Cut;
        d.add(Feature{0, "", false, cb});
        Evaluation ev2 = run(d);
        CHECK(ev2.ok && ev2.model.bodies().size() == 1, "combine consumes the tool");
        CHECK(near(body_volume(ev2.model, k), expect - kPi * 25 * 10 / 4, 1e-2), "corner cut by a quarter cylinder");

        MirrorF mi;
        mi.bodies = {k};
        mi.plane.kind = PlaneKind::YZ;
        const uint32_t m1 = d.add(Feature{0, "", false, mi});
        Evaluation ev3 = run(d);
        CHECK(ev3.ok && ev3.model.bodies().size() == 2, "mirror adds a body");
        const int mb = ev3.model.body_index({m1, 0});
        CHECK(mb >= 0 && near(ev3.model.bodies()[(size_t)mb].bmax.x, 0.0, 1e-6) &&
                  near(ev3.model.bodies()[(size_t)mb].bmin.x, -40.0, 1e-6),
              "mirror lands across YZ");

        PatternF pa;
        pa.bodies = {{m1, 0}};
        pa.direction = {0, 1, 0};
        pa.spacing = Expr(50.0);
        pa.count = Expr(3.0);
        const uint32_t p1 = d.add(Feature{0, "", false, pa});
        Evaluation ev4 = run(d);
        CHECK(ev4.ok && ev4.model.bodies().size() == 4, "linear pattern of three");
        const int pb = ev4.model.body_index({p1, 1});
        CHECK(pb >= 0 && near(ev4.model.bodies()[(size_t)pb].bmin.y, 100.0, 1e-6), "third instance at 100");

        MoveF mv;
        mv.bodies = {k};
        mv.matrix = glm::dmat4(1.0);
        mv.matrix[3] = glm::dvec4(0, 0, 25, 1);
        d.add(Feature{0, "", false, mv});
        SplitF sp;
        sp.body = k;
        sp.plane.kind = PlaneKind::YZ;
        sp.plane.offset = Expr(20.0);
        const uint32_t s1x = d.add(Feature{0, "", false, sp});
        Evaluation ev5 = run(d);
        CHECK(ev5.ok, "move then split build");
        const int kk = ev5.model.body_index(k), kn = ev5.model.body_index({s1x, 0});
        CHECK(kk >= 0 && kn >= 0, "split keeps the body and adds the other half");
        if (kk >= 0) CHECK(near(ev5.model.bodies()[(size_t)kk].bmin.z, 25.0, 1e-6), "moved up 25");
        if (kk >= 0) CHECK(ev5.model.bodies()[(size_t)kk].bmin.x >= 20.0 - 1e-6, "positive side keeps the body");
    }

    // --- Rhino side: curves and surfaces ---------------------------------------------------
    {
        Document d;
        CurveF c1;
        c1.kind = CurveKind::Interpolate;
        c1.points = {{0, 0, 0}, {10, 5, 0}, {20, 0, 0}, {30, -5, 0}};
        const uint32_t k1 = d.add(Feature{0, "", false, c1});
        CurveF c2 = c1;
        for (auto& p : c2.points) p.z = 20.0;
        const uint32_t k2 = d.add(Feature{0, "", false, c2});
        SurfaceF lo;
        lo.kind = SurfaceKind::Loft;
        lo.curves = {CurveRef{k1, 0, {}}, CurveRef{k2, 0, {}}};
        const uint32_t sf = d.add(Feature{0, "", false, lo});
        Evaluation ev = run(d);
        CHECK(ev.ok && ev.model.bodies().size() == 1 && ev.model.bodies()[0].kind == BodyKind::Surface,
              "loft between two curves is a surface");
        CHECK(ev.model.bodies()[0].area > 30 * 20, "loft surface area");
        ThickenF th;
        th.body = {sf, 0};
        th.thickness = Expr(2.0);
        d.add(Feature{0, "", false, th});
        Evaluation ev2 = run(d);
        CHECK(ev2.ok && ev2.model.bodies()[0].kind == BodyKind::Solid && ev2.model.bodies()[0].volume > 0,
              "thickened surface is a solid");

        Document r;
        CurveF circ;
        circ.kind = CurveKind::Circle;
        circ.radius = Expr(5.0);
        const uint32_t ci = r.add(Feature{0, "", false, circ});
        SurfaceF ext;
        ext.kind = SurfaceKind::Extrude;
        ext.curves = {CurveRef{ci, 0, {}}};
        ext.direction = {0, 0, 1};
        ext.distance = Expr(10.0);
        const uint32_t tube = r.add(Feature{0, "", false, ext});
        CapF cap;
        cap.bodies = {{tube, 0}};
        r.add(Feature{0, "", false, cap});
        Evaluation evr = run(r);
        CHECK(evr.ok && evr.model.bodies()[0].kind == BodyKind::Solid &&
                  near(evr.model.bodies()[0].volume, kPi * 25 * 10, 1e-2),
              "extruded circle, capped, is a cylinder");

        Document pl;
        CurveF sq;
        sq.kind = CurveKind::Polyline;
        sq.closed = true;
        sq.points = {{0, 0, 0}, {10, 0, 0}, {10, 10, 0}, {0, 10, 0}};
        const uint32_t sqk = pl.add(Feature{0, "", false, sq});
        SurfaceF pf;
        pf.kind = SurfaceKind::Planar;
        pf.curves = {CurveRef{sqk, 0, {}}};
        pl.add(Feature{0, "", false, pf});
        SurfaceF patch = pf;
        patch.kind = SurfaceKind::Patch;
        pl.add(Feature{0, "", false, patch});
        Evaluation evp = run(pl);
        CHECK(evp.ok && evp.model.bodies().size() == 2 && near(evp.model.bodies()[0].area, 100, 1e-6),
              "planar surface and patch from one closed curve");

        CurveF hx;
        hx.kind = CurveKind::Helix;
        hx.radius = Expr(5.0);
        hx.pitch = Expr(2.0);
        hx.turns = Expr(3.0);
        Document hd;
        hd.add(Feature{0, "", false, hx});
        Evaluation evh = run(hd);
        CHECK(evh.ok, "helix curve builds");
        Tessellation tz = evh.model.tessellate();
        CHECK(!tz.curves.empty(), "curves tessellate for display");
    }

    // --- .carbon round trip, exact STEP round trip, tessellation --------------------------------
    {
        const std::string path = (tmp / "plate.carbon").string();
        std::filesystem::remove(path);
        std::string err;
        CHECK(save_document(path, doc, false, &err), "save .carbon");
        CHECK(!save_document(path, doc, false, &err), "save-as refuses an existing file");
        Document back;
        CHECK(load_document(path, &back, &err), "load .carbon");
        CHECK(back.features.size() == doc.features.size() && back.params.size() == 2, "timeline round trip");
        Evaluation a = run(doc), b = run(back);
        CHECK(a.ok && b.ok && near(a.model.bodies()[0].volume, b.model.bodies()[0].volume, 1e-9),
              "reloaded document builds the same body");

        const std::string step = (tmp / "plate.step").string();
        CHECK(a.model.export_step(step, {}, &err), "exact STEP export");
        ImportF im;
        CHECK(import_file(step, &im, &err) && !im.brep.empty(), "STEP import as exact BREP");
        Document imported;
        imported.add(Feature{0, "", false, im});
        Evaluation c = run(imported);
        CHECK(c.ok && c.model.bodies().size() == 1 && near(c.model.bodies()[0].volume, a.model.bodies()[0].volume, 1e-3),
              "STEP round trip keeps the exact volume");
        // Edit the import: fillet one of its edges (Fusion base feature, then features).
        FilletF f;
        f.edges = {c.model.edge_ref(0, 0, glm::dvec3(0.0))};
        EdgeInfo ei;
        c.model.edge_info(0, 0, &ei);
        f.edges[0].point = ei.mid;
        f.radius = Expr(0.5);
        imported.add(Feature{0, "", false, f});
        Evaluation c2 = run(imported);
        CHECK(c2.ok && c2.model.bodies()[0].volume < c.model.bodies()[0].volume, "an imported body is editable");

        Tessellation t = a.model.tessellate();
        CHECK(!t.mesh.empty() && t.mesh.solid_count == 1, "tessellates to one viewport solid");
        bool seeded = !t.mesh.faces.empty();
        for (const auto& face : t.mesh.faces)
            if (face.seed == EditMesh::kNone || face.seed >= t.face_body.size()) seeded = false;
        CHECK(seeded, "every viewport face knows its exact face");
        CHECK(t.mesh.faces.size() == a.model.face_count(0), "one viewport face per exact face");
        CHECK(!t.edges.empty(), "exact edges tessellate");
        const std::string stl = (tmp / "plate.stl").string();
        CHECK(a.model.export_stl(stl, {}, 3.0, &err) && std::filesystem::file_size(stl) > 84, "STL from exact");
        Document bad;
        CHECK(!load_document((tmp / "missing.carbon").string(), &bad, &err), "missing file refused");
    }

    // --- references across documents: dependents block removal ----------------------------------
    {
        Document d = doc;
        std::string err;
        CHECK(!d.remove(s1, &err) && !err.empty(), "a sketch in use cannot be removed");
        CHECK(d.remove(d.features.back().id, &err), "the last feature can be removed");
        CHECK(d.dependents(e1).size() >= 1, "the plate has dependents");
    }

    std::printf("cad_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
