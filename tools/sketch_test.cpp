// Headless self-test of the parametric sketch core (src/sketch/sketch.*):
// every relation kind, degrees of freedom, least-change behaviour, refusal of
// conflicting and redundant relations with bit-for-bit restoration, profile
// extraction, the text grammar and determinism; arcs, splines and polygons;
// tangent, concentric, midpoint, symmetric, fix and collinear; relation_for;
// drag (with a timing loop), trim and fillet. Exits non-zero on any failure.
#include "sketch/sketch.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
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

static bool near(double a, double b, double tol = 1e-6) { return std::fabs(a - b) <= tol; }

static bool same(const Sketch& a, const Sketch& b) {
    if (a.points.size() != b.points.size() || a.entities.size() != b.entities.size() ||
        a.relations.size() != b.relations.size())
        return false;
    for (size_t i = 0; i < a.points.size(); ++i)
        if (a.points[i].id != b.points[i].id ||
            std::memcmp(&a.points[i].p, &b.points[i].p, sizeof(glm::dvec2)) != 0)
            return false;
    for (size_t i = 0; i < a.entities.size(); ++i)
        if (a.entities[i].id != b.entities[i].id ||
            std::memcmp(&a.entities[i].size, &b.entities[i].size, sizeof(double)) != 0)
            return false;
    for (size_t i = 0; i < a.relations.size(); ++i)
        if (a.relations[i].id != b.relations[i].id ||
            a.relations[i].value != b.relations[i].value)
            return false;
    return true;
}

static Relation rel(RelationKind kind, Ref a, Ref b = Ref::none(), double value = 0.0) {
    Relation r;
    r.kind = kind;
    r.a = a;
    r.b = b;
    r.value = value;
    return r;
}

static double length(const Sketch& s, uint32_t line) {
    const Entity* e = s.entity(line);
    return glm::length(s.at(e->b) - s.at(e->a));
}

// ---------------------------------------------------------------------------------
// Arcs, splines, polygons, the new relations, relation_for, drag, trim, fillet.
// ---------------------------------------------------------------------------------

static const double kPi = 3.14159265358979323846;

static double cross(const glm::dvec2& a, const glm::dvec2& b) { return a.x * b.y - a.y * b.x; }

static Relation rel3(RelationKind kind, Ref a, Ref b, Ref c) {
    Relation r = rel(kind, a, b);
    r.c = c;
    return r;
}

static Relation fixr(uint32_t p, double x, double y) {
    Relation r = rel(RelationKind::Fix, Ref::point(p), Ref::none(), x);
    r.value2 = y;
    return r;
}

// The angle between a line and an arc's tangent at one of its ends, folded to
// [0, pi/2]: 0 when they are tangent there.
static double kink(const Sketch& s, uint32_t line, uint32_t arc, uint32_t at_point) {
    const Entity* l = s.entity(line);
    const Entity* a = s.entity(arc);
    const glm::dvec2 d = glm::normalize(s.at(l->b) - s.at(l->a));
    const glm::dvec2 r = s.at(at_point) - s.at(a->c);
    const glm::dvec2 t = glm::normalize(glm::dvec2(-r.y, r.x));
    return std::asin(std::min(1.0, std::fabs(cross(d, t)))); // well conditioned near 0
}

static int count_kind(const Sketch& s, RelationKind k, Ref names = Ref::none()) {
    int n = 0;
    for (const Relation& r : s.relations)
        if (r.kind == k && (!names.valid() || r.a == names || r.b == names || r.c == names)) ++n;
    return n;
}

static const Relation* find_kind(const Sketch& s, RelationKind k, Ref names) {
    for (const Relation& r : s.relations)
        if (r.kind == k && (r.a == names || r.b == names || r.c == names)) return &r;
    return nullptr;
}

// Format, parse back: same kind, names and values.
static bool round_trips(const Sketch& s, const Relation& r) {
    const std::string row = format_relation(s, r);
    Relation back;
    std::string why;
    if (!parse_relation(s, row, 1.0, &back, &why)) {
        std::fprintf(stderr, "  \"%s\" does not parse: %s\n", row.c_str(), why.c_str());
        return false;
    }
    const bool ok = back.kind == r.kind && back.a == r.a && back.b == r.b && back.c == r.c &&
                    near(back.value, r.value, 1e-4) && near(back.value2, r.value2, 1e-4);
    if (!ok) std::fprintf(stderr, "  \"%s\" reads back differently\n", row.c_str());
    return ok;
}

// B-spline evaluation from OpenCASCADE-style poles, knots and multiplicities,
// written independently of the sketch code (Cox-de Boor recursion).
static double basis(const std::vector<double>& U, int i, int p, double t) {
    if (p == 0) return U[(size_t)i] <= t && t < U[(size_t)i + 1] ? 1.0 : 0.0;
    double v = 0.0;
    if (U[(size_t)(i + p)] > U[(size_t)i])
        v += (t - U[(size_t)i]) / (U[(size_t)(i + p)] - U[(size_t)i]) * basis(U, i, p - 1, t);
    if (U[(size_t)(i + p + 1)] > U[(size_t)i + 1])
        v += (U[(size_t)(i + p + 1)] - t) / (U[(size_t)(i + p + 1)] - U[(size_t)i + 1]) *
             basis(U, i + 1, p - 1, t);
    return v;
}

static glm::dvec2 bspline_at(const std::vector<glm::dvec2>& poles, const std::vector<double>& knots,
                             const std::vector<int>& mults, bool periodic, double t) {
    std::vector<double> U;
    std::vector<glm::dvec2> P = poles;
    if (!periodic) {
        for (size_t i = 0; i < knots.size(); ++i)
            for (int k = 0; k < mults[i]; ++k) U.push_back(knots[i]);
    } else {
        // BSplCLib::KnotSequence of a periodic cubic with simple knots.
        const size_t m = poles.size();
        const double T = knots.back() - knots.front();
        U = {knots[m - 3] - T, knots[m - 2] - T, knots[m - 1] - T};
        for (double k : knots) U.push_back(k);
        for (int i = 1; i <= 3; ++i) U.push_back(knots[(size_t)i] + T);
        for (int i = 0; i < 3; ++i) P.push_back(poles[(size_t)i]);
    }
    glm::dvec2 out(0.0);
    for (size_t i = 0; i < P.size(); ++i) out += basis(U, (int)i, 3, t) * P[i];
    return out;
}

static void test_arcs() {
    Sketch s;
    const uint32_t c = s.add_point({10, 10}), a = s.add_point({20, 10}), b = s.add_point({10, 25});
    const uint32_t arc = s.add_arc(c, a, b);
    CHECK(arc != kNone && near(s.entity(arc)->size, 10.0), "arc radius comes from its start");
    CHECK(near(s.at(b).x, 10.0) && near(s.at(b).y, 20.0), "arc end moved onto the circle along its ray");
    CHECK(near(s.arc_sweep(*s.entity(arc)), 0.5 * kPi), "counter-clockwise quarter from start to end");
    CHECK(s.analyze().dof == 5, "a free arc has 5 dof");
    Ref ref;
    CHECK(ref_label(s, Ref::entity(arc)) == "A1" && parse_ref(s, "a1", &ref) && ref == Ref::entity(arc) &&
              !parse_ref(s, "C1", &ref),
          "arc labels: A");
    SolveReport rep;
    uint32_t rid = 0;
    CHECK(s.add_relation(rel(RelationKind::Radius, Ref::entity(arc), Ref::none(), 15.0), &rid, &rep),
          "arc radius dimension");
    CHECK(near(s.entity(arc)->size, 15.0) && near(glm::length(s.at(a) - s.at(c)), 15.0) &&
              near(glm::length(s.at(b) - s.at(c)), 15.0),
          "both ends lie on the dimensioned circle");
    CHECK(rep.dof == 4, "the radius takes one dof");
    CHECK(near(s.measure(RelationKind::Radius, Ref::entity(arc), Ref::none()), 15.0) &&
              near(s.measure(RelationKind::Diameter, Ref::entity(arc), Ref::none()), 30.0),
          "arc radius and diameter measured");
    std::string why;
    CHECK(!s.add_relation(rel(RelationKind::Diameter, Ref::entity(arc), Ref::none(), 20.0), nullptr,
                          nullptr, &why),
          "one driving size per arc");
    CHECK(s.set_value(rid, 12.0) && near(glm::length(s.at(b) - s.at(c)), 12.0), "arc radius retyped");
    const uint32_t circle = s.add_circle(s.add_point({60, 10}), 4.0);
    CHECK(s.add_relation(rel(RelationKind::Equal, Ref::entity(arc), Ref::entity(circle))) &&
              near(s.entity(circle)->size, 12.0),
          "equal arc and circle radii");
    const uint32_t p = s.add_point({10, -5});
    CHECK(s.add_relation(rel(RelationKind::Coincident, Ref::point(p), Ref::entity(arc))) &&
              near(glm::length(s.at(p) - s.at(c)), 12.0),
          "a point on an arc lies on its full circle");
    const uint32_t q = s.add_point({60, 30});
    CHECK(s.add_relation(rel(RelationKind::Coincident, Ref::entity(circle), Ref::point(q))) &&
              near(glm::length(s.at(q) - s.at(s.entity(circle)->a)), 12.0),
          "a point on a circle, named in either order");
    CHECK(format_entity(s, *s.entity(arc)) == "A1 arc P2 P3 centre P1 radius 12", "arc row");
    const uint32_t line = s.add_line(s.add_point({0, 0}), s.add_point({5, 5}));
    CHECK(!s.add_relation(rel(RelationKind::Equal, Ref::entity(arc), Ref::entity(line))),
          "equal arc and line is refused");
    CHECK(s.add_arc(c, c, a) == kNone && s.add_arc(c, a, a) == kNone && s.add_arc(c, a, 999) == kNone,
          "degenerate arcs are not created");
    const size_t before = s.points.size();
    CHECK(s.remove_entity(arc) && s.points.size() == before - 3 && s.point(p) != nullptr &&
              count_kind(s, RelationKind::Coincident) == 1,
          "removing an arc drops its centre and ends and the relations naming it; p stays");
}

static void test_tangent_line_arc() {
    Sketch s;
    const uint32_t p0 = s.add_point({0, 0}), p1 = s.add_point({40, 1});
    const uint32_t l = s.add_line(p0, p1);
    const uint32_t c = s.add_point({41, 12}), e = s.add_point({52, 13});
    const uint32_t arc = s.add_arc(c, p1, e); // starts where the line ends
    CHECK(arc != kNone, "arc from the line's end");
    CHECK(s.add_relation(rel(RelationKind::Horizontal, Ref::entity(l))), "line horizontal");
    uint32_t tid = 0;
    CHECK(s.add_relation(rel(RelationKind::Tangent, Ref::entity(arc), Ref::entity(l)), &tid),
          "tangent applies with the curve named first");
    const Relation* t = s.relation(tid);
    CHECK(t && t->a == Ref::entity(l) && t->value == 1.0 && t->value2 == 0.0,
          "stored line first, centre on its left");
    CHECK(kink(s, l, arc, p1) < 1e-7, "tangent at the shared end");
    uint32_t did = 0, rid = 0;
    CHECK(s.add_relation(rel(RelationKind::Distance, Ref::entity(l), Ref::none(), 40.0), &did), "length");
    CHECK(s.add_relation(rel(RelationKind::Radius, Ref::entity(arc), Ref::none(), 10.0), &rid), "radius");
    CHECK(s.add_relation(rel(RelationKind::Coincident, Ref::point(p0), Ref::point(kOrigin))), "anchor");
    CHECK(s.set_value(did, 65.0), "retype the length");
    CHECK(kink(s, l, arc, p1) < 1e-7 && near(s.at(p1).x, 65.0) && near(s.at(c).y - s.at(p1).y, 10.0) &&
              near(s.at(c).x, 65.0),
          "still tangent at the end after the retype, centre still on its side");
    CHECK(s.set_value(rid, 30.0), "retype the radius");
    CHECK(kink(s, l, arc, p1) < 1e-7 && near(s.at(c).y, 30.0) && near(s.at(c).x, 65.0),
          "tangency survives the radius retype");
    CHECK(near(s.residual(*s.relation(tid)), 0.0, 1e-7), "the tangent measures as held");
    CHECK(round_trips(s, *s.relation(tid)), "tangent row round trips");
}

static void test_new_relations() {
    std::string why;
    // --- tangent: line and circle, side kept; circles outside and inside --------
    {
        Sketch s;
        const uint32_t l = s.add_line(s.add_point({0, 0}), s.add_point({100, 0}));
        const uint32_t c = s.add_circle(s.add_point({50, 14}), 10.0);
        uint32_t id = 0;
        CHECK(s.add_relation(rel(RelationKind::Tangent, Ref::entity(l), Ref::entity(c)), &id),
              "tangent line and circle");
        const glm::dvec2 a = s.at(s.entity(l)->a), b = s.at(s.entity(l)->b);
        const double off = cross(glm::normalize(b - a), s.at(s.entity(c)->a) - a);
        CHECK(near(off, s.entity(c)->size, 1e-7), "centre one radius off the line, on the side it was drawn");
        CHECK(near(s.residual(*s.relation(id)), 0.0, 1e-7) && round_trips(s, *s.relation(id)),
              "tangent measured and round tripped");

        Sketch t;
        const uint32_t ta = t.add_point({0, 0}), tb = t.add_point({100, 0});
        const uint32_t tl = t.add_line(ta, tb);
        const uint32_t tc = t.add_point({50, 30});
        const uint32_t circle = t.add_circle(tc, 10.0);
        t.add_relation(fixr(ta, 0, 0));
        t.add_relation(fixr(tb, 100, 0));
        t.add_relation(fixr(tc, 50, 30));
        t.add_relation(rel(RelationKind::Radius, Ref::entity(circle), Ref::none(), 10.0));
        const Sketch before = t;
        CHECK(!t.add_relation(rel(RelationKind::Tangent, Ref::entity(tl), Ref::entity(circle)), nullptr,
                              nullptr, &why) &&
                  same(t, before),
              "a tangent the fixed geometry cannot reach is refused and changes nothing");
    }
    {
        Sketch s;
        const uint32_t c1 = s.add_circle(s.add_point({0, 0}), 10.0);
        const uint32_t c2 = s.add_circle(s.add_point({25, 3}), 8.0);
        const uint32_t c3 = s.add_circle(s.add_point({2, 1}), 4.0);
        uint32_t ext = 0, in = 0;
        CHECK(s.add_relation(rel(RelationKind::Tangent, Ref::entity(c1), Ref::entity(c2)), &ext) &&
                  s.relation(ext)->value == 1.0,
              "circles drawn apart touch outside");
        CHECK(s.add_relation(rel(RelationKind::Tangent, Ref::entity(c1), Ref::entity(c3)), &in) &&
                  s.relation(in)->value == -1.0 && s.relation(in)->value2 == 1.0,
              "a circle drawn inside touches inside (the first is the larger)");
        auto centre = [&](uint32_t e) { return s.at(s.entity(e)->a); };
        CHECK(near(glm::length(centre(c1) - centre(c2)), s.entity(c1)->size + s.entity(c2)->size, 1e-7),
              "outside: centres one radius sum apart");
        CHECK(near(glm::length(centre(c1) - centre(c3)), s.entity(c1)->size - s.entity(c3)->size, 1e-7),
              "inside: centres one radius difference apart");
        CHECK(s.add_relation(rel(RelationKind::Radius, Ref::entity(c3), Ref::none(), 6.0)) &&
                  near(glm::length(centre(c1) - centre(c3)), s.entity(c1)->size - 6.0, 1e-7),
              "a retyped radius keeps the inside configuration");
        CHECK(round_trips(s, *s.relation(ext)) && round_trips(s, *s.relation(in)), "circle tangents round trip");
    }
    // --- concentric ---------------------------------------------------------------
    {
        Sketch s;
        const uint32_t cp = s.add_point({0, 0});
        const uint32_t c1 = s.add_circle(cp, 10.0);
        const uint32_t ap = s.add_point({3, 2});
        const uint32_t arc = s.add_arc(ap, s.add_point({9, 2}), s.add_point({3, 8}));
        uint32_t id = 0;
        CHECK(s.add_relation(rel(RelationKind::Concentric, Ref::entity(c1), Ref::entity(arc)), &id),
              "concentric circle and arc");
        CHECK(glm::length(s.at(cp) - s.at(ap)) < 1e-7, "one centre");
        CHECK(near(s.residual(*s.relation(id)), 0.0, 1e-7) && round_trips(s, *s.relation(id)),
              "concentric measured and round tripped");
        Sketch t;
        const uint32_t p1 = t.add_point({0, 0}), p2 = t.add_point({20, 0});
        const uint32_t k1 = t.add_circle(p1, 3.0), k2 = t.add_circle(p2, 5.0);
        t.add_relation(fixr(p1, 0, 0));
        t.add_relation(fixr(p2, 20, 0));
        const Sketch before = t;
        CHECK(!t.add_relation(rel(RelationKind::Concentric, Ref::entity(k1), Ref::entity(k2))) &&
                  same(t, before),
              "concentric between fixed centres is refused");
    }
    // --- midpoint ---------------------------------------------------------------------
    {
        Sketch s;
        const uint32_t l = s.add_line(s.add_point({0, 0}), s.add_point({40, 10}));
        const uint32_t p = s.add_point({15, 15});
        uint32_t id = 0;
        CHECK(s.add_relation(rel(RelationKind::Midpoint, Ref::entity(l), Ref::point(p)), &id),
              "midpoint of a line (named in either order)");
        const glm::dvec2 mid = 0.5 * (s.at(s.entity(l)->a) + s.at(s.entity(l)->b));
        CHECK(glm::length(s.at(p) - mid) < 1e-7 && s.relation(id)->a == Ref::point(p), "the point sits in the middle");
        CHECK(near(s.residual(*s.relation(id)), 0.0, 1e-7) && round_trips(s, *s.relation(id)),
              "midpoint measured and round tripped");
        const uint32_t ac = s.add_point({100, 0});
        const uint32_t arc = s.add_arc(ac, s.add_point({110, 0}), s.add_point({100, 10}));
        s.add_relation(fixr(ac, 100, 0));
        s.add_relation(rel(RelationKind::Radius, Ref::entity(arc), Ref::none(), 10.0));
        const uint32_t q = s.add_point({103, 3});
        uint32_t aid = 0;
        CHECK(s.add_relation(rel(RelationKind::Midpoint, Ref::point(q), Ref::entity(arc)), &aid), "midpoint of an arc");
        const double h = 10.0 / std::sqrt(2.0);
        CHECK(near(s.at(q).x, 100 + h, 1e-6) && near(s.at(q).y, h, 1e-6), "halfway round the arc");
        CHECK(round_trips(s, *s.relation(aid)), "arc midpoint round trips");
        const Sketch before = s;
        const uint32_t fixed = s.add_point({50, 50});
        s.add_relation(fixr(fixed, 50, 50));
        const Sketch with_fix = s;
        s.add_relation(fixr(s.entity(l)->a, 0, 0));
        s.add_relation(fixr(s.entity(l)->b, 40, 10));
        const Sketch pinned = s;
        CHECK(!s.add_relation(rel(RelationKind::Midpoint, Ref::point(fixed), Ref::entity(l))) && same(s, pinned),
              "midpoint of a fixed line at a fixed point elsewhere is refused");
        (void)before;
        (void)with_fix;
    }
    // --- symmetric ----------------------------------------------------------------------
    {
        Sketch s;
        const uint32_t axis = s.add_line(s.add_point({0, -20}), s.add_point({1, 20}));
        const uint32_t p1 = s.add_point({-12, 5}), p2 = s.add_point({10, 7});
        uint32_t id = 0;
        CHECK(s.add_relation(rel3(RelationKind::Symmetric, Ref::point(p1), Ref::point(p2), Ref::entity(axis)),
                             &id),
              "symmetric about a line");
        const glm::dvec2 a0 = s.at(s.entity(axis)->a), a1 = s.at(s.entity(axis)->b);
        const glm::dvec2 d = glm::normalize(a1 - a0), m = 0.5 * (s.at(p1) + s.at(p2));
        CHECK(near(cross(d, m - a0), 0.0, 1e-7) && near(glm::dot(s.at(p2) - s.at(p1), d), 0.0, 1e-7),
              "mirrored: midpoint on the line, pair square to it");
        CHECK(near(s.residual(*s.relation(id)), 0.0, 1e-7) && round_trips(s, *s.relation(id)) &&
                  format_relation(s, *s.relation(id)) == "symmetric P3 P4 L1",
              "symmetric measured and round tripped with three names");
        const uint32_t c1 = s.add_circle(s.add_point({-30, -4}), 2.0);
        const uint32_t c2 = s.add_circle(s.add_point({28, -2}), 2.0);
        CHECK(s.add_relation(rel3(RelationKind::Symmetric, Ref::entity(c1), Ref::entity(c2), Ref::entity(axis))),
              "two circles symmetric by their centres");
        Sketch t;
        const uint32_t xa = t.add_point({0, 0}), xb = t.add_point({10, 0});
        const uint32_t xl = t.add_line(xa, xb);
        const uint32_t q1 = t.add_point({2, 3}), q2 = t.add_point({5, -3});
        for (uint32_t p : {xa, xb, q1, q2}) t.add_relation(fixr(p, t.at(p).x, t.at(p).y));
        const Sketch before = t;
        CHECK(!t.add_relation(rel3(RelationKind::Symmetric, Ref::point(q1), Ref::point(q2), Ref::entity(xl))) &&
                  same(t, before),
              "symmetric between fixed points that are not mirrored is refused");
        CHECK(!t.add_relation(rel(RelationKind::Symmetric, Ref::point(q1), Ref::point(q2))),
              "symmetric without a line is refused");
    }
    // --- fix ------------------------------------------------------------------------------
    {
        Sketch s;
        const uint32_t pa = s.add_point({3, 4}); // P1 (separate statements: ids in order)
        const uint32_t pb = s.add_point({30, 5});
        const uint32_t l = s.add_line(pa, pb);
        uint32_t id = 0;
        SolveReport rep;
        CHECK(s.add_relation(fixr(pa, 10, 20), &id, &rep), "fix a point");
        CHECK(near(s.at(pa).x, 10.0) && near(s.at(pa).y, 20.0) && rep.dof == 2, "held at (10, 20), the line keeps 2 dof");
        CHECK(s.add_relation(rel(RelationKind::Distance, Ref::entity(l), Ref::none(), 50.0)) &&
                  near(s.at(pa).x, 10.0) && near(s.at(pa).y, 20.0) && near(length(s, l), 50.0),
              "a length moves only the free end");
        CHECK(format_relation(s, *s.relation(id)) == "fix P1 10 20" && round_trips(s, *s.relation(id)),
              "fix row round trips");
        const Sketch before = s;
        CHECK(!s.add_relation(fixr(pb, 100, 100)) && same(s, before), "a fix the length cannot reach is refused");
        CHECK(!s.add_relation(fixr(kOrigin, 0, 0), nullptr, nullptr, &why), "the origin is already fixed");
        Relation r;
        CHECK(parse_relation(s, "fix P2 1 2", 25.4, &r, &why) && near(r.value, 25.4) && near(r.value2, 50.8),
              "fix in display units");
        CHECK(parse_relation(s, "fix P2", 1.0, &r, &why) && near(r.value, s.at(pb).x) && near(r.value2, s.at(pb).y),
              "fix without numbers holds the point where it is");
        CHECK(!parse_relation(s, "fix P2 3", 1.0, &r, &why), "fix needs both coordinates");
    }
    // --- collinear --------------------------------------------------------------------------
    {
        Sketch s;
        const uint32_t l1 = s.add_line(s.add_point({0, 0}), s.add_point({20, 1}));
        const uint32_t l2 = s.add_line(s.add_point({30, 4}), s.add_point({50, 2}));
        uint32_t id = 0;
        CHECK(s.add_relation(rel(RelationKind::Collinear, Ref::entity(l1), Ref::entity(l2)), &id), "collinear");
        const glm::dvec2 a = s.at(s.entity(l1)->a), d = glm::normalize(s.at(s.entity(l1)->b) - a);
        CHECK(near(cross(d, s.at(s.entity(l2)->a) - a), 0.0, 1e-7) && near(cross(d, s.at(s.entity(l2)->b) - a), 0.0, 1e-7),
              "both lines on one carrier");
        CHECK(near(s.residual(*s.relation(id)), 0.0, 1e-7) && round_trips(s, *s.relation(id)),
              "collinear measured and round tripped");
        Sketch t;
        const uint32_t k1 = t.add_line(t.add_point({0, 0}), t.add_point({20, 0}));
        const uint32_t k2 = t.add_line(t.add_point({0, 8}), t.add_point({20, 8}));
        t.add_relation(rel(RelationKind::Parallel, Ref::entity(k1), Ref::entity(k2)));
        t.add_relation(rel(RelationKind::Distance, Ref::entity(k1), Ref::entity(k2), 10.0));
        const Sketch before = t;
        CHECK(!t.add_relation(rel(RelationKind::Collinear, Ref::entity(k1), Ref::entity(k2))) && same(t, before),
              "collinear lines held 10 apart is refused");
    }
    // --- point on a circle: refused where it cannot be -----------------------------------------
    {
        Sketch s;
        const uint32_t p = s.add_point({0, 0}), cp = s.add_point({50, 0});
        const uint32_t c = s.add_circle(cp, 10.0);
        s.add_relation(fixr(p, 0, 0));
        s.add_relation(fixr(cp, 50, 0));
        s.add_relation(rel(RelationKind::Radius, Ref::entity(c), Ref::none(), 10.0));
        const Sketch before = s;
        CHECK(!s.add_relation(rel(RelationKind::Coincident, Ref::point(p), Ref::entity(c))) && same(s, before),
              "a fixed point off a fixed circle cannot lie on it");
        uint32_t id = 0;
        const uint32_t q = s.add_point({55, 12});
        CHECK(s.add_relation(rel(RelationKind::Coincident, Ref::point(q), Ref::entity(c)), &id) &&
                  near(glm::length(s.at(q) - s.at(cp)), 10.0, 1e-7) && round_trips(s, *s.relation(id)),
              "point on a circle applied, measured, round tripped");
    }
    // --- candidates offer the new pairs ----------------------------------------------------------
    {
        Sketch s;
        const uint32_t l1 = s.add_line(s.add_point({0, 0}), s.add_point({40, 3}));
        const uint32_t l2 = s.add_line(s.add_point({5, 20}), s.add_point({30, 31}));
        const uint32_t c = s.add_circle(s.add_point({20, 40}), 3.0);
        const uint32_t arc = s.add_arc(s.add_point({60, 0}), s.add_point({70, 0}), s.add_point({60, 10}));
        const uint32_t p = s.add_point({12, 9});
        auto has = [](const std::vector<Relation>& v, RelationKind k) {
            for (const Relation& r : v)
                if (r.kind == k) return true;
            return false;
        };
        CHECK(has(candidates(s, Ref::entity(l1), Ref::entity(l2)), RelationKind::Collinear), "two lines offer collinear");
        const std::vector<Relation> lc = candidates(s, Ref::entity(c), Ref::entity(l1));
        CHECK(has(lc, RelationKind::Tangent) && lc.front().a == Ref::entity(l1), "line and circle offer tangent, line first");
        const std::vector<Relation> cc = candidates(s, Ref::entity(c), Ref::entity(arc));
        CHECK(has(cc, RelationKind::Tangent) && has(cc, RelationKind::Concentric) && has(cc, RelationKind::Equal),
              "circle and arc offer tangent, concentric, equal");
        CHECK(has(candidates(s, Ref::point(p), Ref::entity(l1)), RelationKind::Midpoint), "point and line offer midpoint");
        const std::vector<Relation> pa = candidates(s, Ref::point(p), Ref::entity(arc));
        CHECK(has(pa, RelationKind::Midpoint) && has(pa, RelationKind::Coincident), "point and arc offer midpoint, on-arc");
        CHECK(has(candidates(s, Ref::point(p), Ref::none()), RelationKind::Fix), "a point offers fix");
        const std::vector<Relation> one = candidates(s, Ref::entity(arc), Ref::none());
        CHECK(has(one, RelationKind::Radius) && !has(one, RelationKind::Horizontal), "an arc offers its radius");
    }
}

static void test_relation_for() {
    Sketch s;
    const uint32_t l1 = s.add_line(s.add_point({0, 0}), s.add_point({40, 3}));
    const uint32_t l2 = s.add_line(s.add_point({5, 20}), s.add_point({30, 31}));
    const uint32_t c1 = s.add_circle(s.add_point({60, 10}), 5.0);
    const uint32_t ar = s.add_arc(s.add_point({20, 60}), s.add_point({30, 60}), s.add_point({20, 70}));
    const uint32_t sl = s.add_slot(s.add_point({80, 0}), s.add_point({100, 0}), 4.0);
    const uint32_t sp = s.add_spline({s.add_point({0, 90}), s.add_point({20, 100}), s.add_point({40, 90})});
    const uint32_t p = s.add_point({12, 40}), q = s.add_point({-12, 44});
    const Ref L1 = Ref::entity(l1), L2 = Ref::entity(l2), C = Ref::entity(c1), A = Ref::entity(ar);
    const Ref S = Ref::entity(sl), N = Ref::entity(sp), P = Ref::point(p), Q = Ref::point(q);
    const Ref O = Ref::point(kOrigin), X = Ref::none();
    struct Case {
        RelationKind kind;
        std::vector<Ref> sel;
        bool ok;
        Ref a, b, c;
        const char* what;
    };
    const std::vector<Case> cases = {
        {RelationKind::Coincident, {L1, P}, true, P, L1, X, "coincident: point first"},
        {RelationKind::Coincident, {C, P}, true, P, C, X, "coincident: point on a circle"},
        {RelationKind::Coincident, {P, Q}, true, P, Q, X, "coincident: two points"},
        {RelationKind::Coincident, {L1, C}, true, C, L1, X, "coincident: a centre on a line"},
        {RelationKind::Coincident, {L1, L2}, false, X, X, X, "coincident: two lines"},
        {RelationKind::Coincident, {N, P}, false, X, X, X, "coincident: a spline"},
        {RelationKind::Horizontal, {L1}, true, L1, X, X, "horizontal: a line"},
        {RelationKind::Horizontal, {P, C}, true, P, C, X, "horizontal: two points"},
        {RelationKind::Horizontal, {A}, false, X, X, X, "horizontal: an arc alone"},
        {RelationKind::Vertical, {S}, true, S, X, X, "vertical: a slot"},
        {RelationKind::Vertical, {P}, false, X, X, X, "vertical: one point"},
        {RelationKind::Parallel, {L1, L2}, true, L1, L2, X, "parallel"},
        {RelationKind::Parallel, {L1, C}, false, X, X, X, "parallel: a circle"},
        {RelationKind::Perpendicular, {L2, L1}, true, L2, L1, X, "perpendicular"},
        {RelationKind::Perpendicular, {L1}, false, X, X, X, "perpendicular: one line"},
        {RelationKind::Equal, {L1, L2}, true, L1, L2, X, "equal lines"},
        {RelationKind::Equal, {C, A}, true, C, A, X, "equal circle and arc"},
        {RelationKind::Equal, {L1, C}, false, X, X, X, "equal line and circle"},
        {RelationKind::Distance, {L1}, true, L1, X, X, "distance: length"},
        {RelationKind::Distance, {L1, P}, true, P, L1, X, "distance: point to line"},
        {RelationKind::Distance, {P, Q}, true, P, Q, X, "distance: two points"},
        {RelationKind::Distance, {C}, false, X, X, X, "distance: a circle alone"},
        {RelationKind::DistanceX, {P}, true, O, P, X, "dx from the origin"},
        {RelationKind::DistanceX, {P, Q}, true, P, Q, X, "dx between points"},
        {RelationKind::DistanceX, {L1}, false, X, X, X, "dx: a line"},
        {RelationKind::DistanceY, {C}, true, O, C, X, "dy of a centre"},
        {RelationKind::DistanceY, {N}, false, X, X, X, "dy: a spline"},
        {RelationKind::Angle, {L1, L2}, true, L1, L2, X, "angle"},
        {RelationKind::Angle, {L1, P}, false, X, X, X, "angle: a point"},
        {RelationKind::Diameter, {C}, true, C, X, X, "diameter of a circle"},
        {RelationKind::Diameter, {L1}, false, X, X, X, "diameter: a line"},
        {RelationKind::Radius, {A}, true, A, X, X, "radius of an arc"},
        {RelationKind::Radius, {N}, false, X, X, X, "radius: a spline"},
        {RelationKind::Tangent, {C, L1}, true, L1, C, X, "tangent: line first"},
        {RelationKind::Tangent, {A, C}, true, A, C, X, "tangent: arc and circle"},
        {RelationKind::Tangent, {L1, L2}, false, X, X, X, "tangent: two lines"},
        {RelationKind::Tangent, {P, C}, false, X, X, X, "tangent: a point"},
        {RelationKind::Concentric, {C, A}, true, C, A, X, "concentric"},
        {RelationKind::Concentric, {C, L1}, false, X, X, X, "concentric: a line"},
        {RelationKind::Midpoint, {L1, P}, true, P, L1, X, "midpoint: point first"},
        {RelationKind::Midpoint, {A, Q}, true, Q, A, X, "midpoint of an arc"},
        {RelationKind::Midpoint, {P, C}, false, X, X, X, "midpoint: a circle has none"},
        {RelationKind::Midpoint, {A, L1}, false, X, X, X, "midpoint: two curves"},
        {RelationKind::Symmetric, {P, L2, Q}, true, P, Q, L2, "symmetric: line last"},
        {RelationKind::Symmetric, {P, Q}, false, X, X, X, "symmetric: no line"},
        {RelationKind::Symmetric, {L1, L2, P}, false, X, X, X, "symmetric: two lines"},
        {RelationKind::Fix, {P}, true, P, X, X, "fix a point"},
        {RelationKind::Fix, {O}, false, X, X, X, "fix: the origin"},
        {RelationKind::Fix, {L1}, false, X, X, X, "fix: a line"},
        {RelationKind::Collinear, {L1, L2}, true, L1, L2, X, "collinear"},
        {RelationKind::Collinear, {L1, A}, false, X, X, X, "collinear: an arc"},
    };
    bool kinds_seen[18][2] = {};
    for (const Case& k : cases) {
        Relation r;
        const bool ok = relation_for(s, k.kind, k.sel, &r);
        kinds_seen[(int)k.kind][k.ok ? 1 : 0] = true;
        bool good = ok == k.ok;
        if (good && ok) good = r.kind == k.kind && r.a == k.a && r.b == k.b && r.c == k.c;
        ++checks;
        if (!good) {
            ++fails;
            std::fprintf(stderr, "FAIL: relation_for %s\n", k.what);
        }
    }
    bool every = true;
    for (int k = 0; k < 18; ++k) every &= kinds_seen[k][0] && kinds_seen[k][1];
    CHECK(every, "relation_for is exercised right and wrong for every kind");
    Relation r;
    CHECK(relation_for(s, RelationKind::Distance, {L1}, &r) && near(r.value, length(s, l1)), "a length is measured");
    CHECK(relation_for(s, RelationKind::Fix, {P}, &r) && near(r.value, 12.0) && near(r.value2, 40.0),
          "fix takes the point's position");
    CHECK(relation_for(s, RelationKind::Tangent, {L1, C}, &r) && r.value == 1.0, "tangent takes the side the centre is on");
    CHECK(s.add_relation(rel(RelationKind::Horizontal, L1)) && !relation_for(s, RelationKind::Horizontal, {L1}, &r),
          "a relation the sketch already has is not offered");
    CHECK(s.add_relation(rel(RelationKind::Radius, A, X, 10.0)) && !relation_for(s, RelationKind::Diameter, {A}, &r),
          "a sized arc takes no second size");
    CHECK(!relation_for(s, RelationKind::Parallel, {L1, L1}, &r) && !relation_for(s, RelationKind::Fix, {}, &r) &&
              !relation_for(s, RelationKind::Symmetric, {P, Q, L1, L2}, &r) &&
              !relation_for(s, RelationKind::Distance, {Ref::entity(99)}, &r),
          "repeated, empty, oversized and missing selections");
}

static void test_drag() {
    {
        Sketch s;
        const uint32_t a = s.add_point({0, 0}), b = s.add_point({40, 0});
        const uint32_t l = s.add_line(a, b);
        s.add_relation(rel(RelationKind::Horizontal, Ref::entity(l)));
        SolveReport rep;
        CHECK(s.drag(Ref::point(b), {40, 0}, {55, 12}, &rep) && rep.ok, "drag a line's end");
        CHECK(near(s.at(a).y, s.at(b).y, 1e-7), "a horizontal line dragged by its end stays horizontal");
        CHECK(near(s.at(b).x, 55.0) && near(s.at(b).y, 12.0), "the dragged end reaches the pointer");
        CHECK(near(s.at(a).x, 0.0), "the other end moves only where it must");
        CHECK(rep.dof == -1 && rep.rank == -1, "a drag leaves rank to analyze()");
    }
    {
        Sketch s;
        const uint32_t p = s.add_point({5, 5});
        s.add_relation(fixr(p, 5, 5));
        CHECK(s.drag(Ref::point(p), {5, 5}, {30, -7}), "drag a fixed point");
        CHECK(near(s.at(p).x, 5.0, 1e-7) && near(s.at(p).y, 5.0, 1e-7), "a fixed point stays put");
        const std::vector<uint32_t> lines = s.add_rectangle({0, 0}, {30, 20});
        s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[0]), Ref::none(), 30.0));
        s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[1]), Ref::none(), 20.0));
        s.add_relation(rel(RelationKind::Coincident, Ref::point(s.entity(lines[0])->a), Ref::point(kOrigin)));
        const uint32_t corner = s.entity(lines[1])->b;
        CHECK(s.analyze().dof == 0 && s.drag(Ref::point(corner), {30, 20}, {44, 31}) &&
                  near(s.at(corner).x, 30.0, 1e-7) && near(s.at(corner).y, 20.0, 1e-7),
              "a fully defined corner does not move");
        CHECK(s.drag(Ref::entity(lines[2]), {15, 20}, {18, 26}) && near(s.at(corner).y, 20.0, 1e-7),
              "a fully defined side does not move either");
        CHECK(!s.drag(Ref::point(kOrigin), {0, 0}, {1, 1}) && !s.drag(Ref::entity(99), {0, 0}, {1, 1}),
              "the origin and missing things cannot be dragged");
    }
    {
        Sketch s;
        const uint32_t a = s.add_point({0, 0}), b = s.add_point({100, 0});
        const uint32_t l = s.add_line(a, b);
        s.add_relation(fixr(a, 0, 0));
        s.add_relation(fixr(b, 100, 0));
        const uint32_t p = s.add_point({30, 0});
        s.add_relation(rel(RelationKind::Coincident, Ref::point(p), Ref::entity(l)));
        CHECK(s.drag(Ref::point(p), {30, 0}, {40, 25}) && near(s.at(p).x, 40.0, 1e-6) && near(s.at(p).y, 0.0, 1e-7),
              "a point on a fixed line slides as far as the line allows");
    }
    {
        Sketch s;
        const uint32_t l = s.add_line(s.add_point({0, 0}), s.add_point({10, 0}));
        CHECK(s.drag(Ref::entity(l), {5, 0}, {8, 4}) && near(s.at(s.entity(l)->a).x, 3.0) &&
                  near(s.at(s.entity(l)->a).y, 4.0) && near(s.at(s.entity(l)->b).x, 13.0),
              "a free line translates by the pointer move");
        const uint32_t cp = s.add_point({50, 50});
        const uint32_t c = s.add_circle(cp, 3.0);
        CHECK(s.drag(Ref::entity(c), {53, 50}, {50, 57}) && near(s.entity(c)->size, 7.0) && near(s.at(cp).x, 50.0) &&
                  near(s.at(cp).y, 50.0),
              "a circle's rim takes the pointer's radius, the centre stays");
        const uint32_t ac = s.add_point({0, 50}), as = s.add_point({10, 50}), ae = s.add_point({0, 60});
        const uint32_t arc = s.add_arc(ac, as, ae);
        CHECK(s.drag(Ref::entity(arc), {7, 57}, {0, 20 + 50}) && near(s.entity(arc)->size, 20.0) &&
                  near(s.at(as).x, 20.0) && near(s.at(as).y, 50.0) && near(s.at(ae).x, 0.0) && near(s.at(ae).y, 70.0) &&
                  near(s.at(ac).x, 0.0) && near(s.at(ac).y, 50.0),
              "an arc's rim scales it about its fixed centre");
    }
    {
        // Tangency and the radius hold while the arc's free end is dragged round.
        Sketch s;
        const uint32_t p0 = s.add_point({0, 0}), p1 = s.add_point({30, 0});
        const uint32_t l = s.add_line(p0, p1);
        const uint32_t c = s.add_point({30, 10}), e = s.add_point({40, 10});
        const uint32_t arc = s.add_arc(c, p1, e);
        s.add_relation(rel(RelationKind::Tangent, Ref::entity(l), Ref::entity(arc)));
        s.add_relation(rel(RelationKind::Radius, Ref::entity(arc), Ref::none(), 10.0));
        s.add_relation(fixr(p0, 0, 0));
        bool ok = true;
        glm::dvec2 from = s.at(e);
        for (int k = 1; k <= 20; ++k) {
            const glm::dvec2 to = from + glm::dvec2(0.4, 0.9);
            ok &= s.drag(Ref::point(e), from, to);
            from = to;
        }
        CHECK(ok && kink(s, l, arc, p1) < 1e-7 && near(s.entity(arc)->size, 10.0, 1e-7),
              "tangency and radius hold through twenty drags");
    }
    {
        // Timing: about fifty entities in one connected piece, every drag
        // solving all of it.
        Sketch s;
        std::vector<uint32_t> pts = {s.add_point({0, 0})};
        for (int i = 0; i < 20; ++i) {
            const glm::dvec2 last = s.at(pts.back());
            const glm::dvec2 step = i % 2 == 0 ? glm::dvec2(10.0 + i, 0.4) : glm::dvec2(0.3, 8.0 + i);
            pts.push_back(s.add_point(last + step));
        }
        std::vector<uint32_t> lines;
        for (int i = 0; i < 20; ++i) lines.push_back(s.add_line(pts[(size_t)i], pts[(size_t)i + 1]));
        s.add_relation(fixr(pts[0], 0, 0));
        for (int i = 0; i < 20; ++i) {
            s.add_relation(rel(i % 2 == 0 ? RelationKind::Horizontal : RelationKind::Vertical,
                               Ref::entity(lines[(size_t)i])));
            if (i % 4 == 0)
                s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[(size_t)i]), Ref::none(),
                                   length(s, lines[(size_t)i])));
        }
        int rounded = 0;
        for (int i = 1; i < 20; i += 2) rounded += s.fillet(pts[(size_t)i], 2.0) ? 1 : 0;
        std::vector<uint32_t> rings;
        for (int i = 0; i < 20; ++i) {
            const Entity* l = s.entity(lines[(size_t)i]);
            const glm::dvec2 mid = 0.5 * (s.at(l->a) + s.at(l->b));
            const uint32_t centre = s.add_point(mid + glm::dvec2(0.5, 0.5));
            rings.push_back(s.add_circle(centre, 1.0 + 0.05 * i));
            s.add_relation(rel(RelationKind::Midpoint, Ref::point(centre), Ref::entity(lines[(size_t)i])));
            if (i > 0) s.add_relation(rel(RelationKind::Equal, Ref::entity(rings[0]), Ref::entity(rings.back())));
        }
        s.add_relation(rel(RelationKind::Diameter, Ref::entity(rings[0]), Ref::none(), 1.5));
        CHECK(rounded == 10 && s.entities.size() == 50, "fifty entities: twenty lines, ten fillets, twenty circles");
        const SolveReport a = s.analyze();
        const uint32_t tip = pts.back();
        const int moves = 400;
        bool ok = true;
        glm::dvec2 from = s.at(tip);
        const auto t0 = std::chrono::steady_clock::now();
        for (int k = 0; k < moves; ++k) {
            const double ang = 2.0 * kPi * k / 100.0;
            const glm::dvec2 to = s.at(tip) + glm::dvec2(std::cos(ang), std::sin(ang)) * 0.6;
            ok &= s.drag(Ref::point(tip), from, to);
            from = to;
        }
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / moves;
        std::printf("sketch_test: drag %.3f ms per move (%zu entities, %d unknowns, %d equations)\n", ms,
                    s.entities.size(), a.unknowns, a.equations);
        CHECK(ok, "every drag of the staircase succeeds");
        CHECK(s.analyze().ok, "every relation still holds after the drags");
#ifdef NDEBUG // optimized builds (the default RelWithDebInfo); a debug build only reports it
        CHECK(ms < 1.0, "a drag of ~50 connected entities takes under a millisecond");
#endif
    }
}

static void test_trim() {
    std::string why;
    {
        Sketch s;
        const std::vector<uint32_t> rect = s.add_rectangle({0, 0}, {40, 20}); // bottom, right, top, left
        const uint32_t l = s.add_line(s.add_point({-10, 10}), s.add_point({50, 10}));
        s.add_relation(rel(RelationKind::Horizontal, Ref::entity(l)));
        s.add_relation(rel(RelationKind::Distance, Ref::entity(l), Ref::none(), 60.0));
        const size_t n = s.entities.size();
        CHECK(s.trim(l, {20, 10}, &why), "trim the part of a line inside a rectangle");
        CHECK(s.entities.size() == n + 1, "the line is two pieces now");
        const Entity* left = s.entity(l);
        const Entity* right = &s.entities.back();
        CHECK(near(s.at(left->a).x, -10) && near(s.at(left->b).x, 0) && near(s.at(right->a).x, 40) &&
                  near(s.at(right->b).x, 50) && near(s.at(right->a).y, 10),
              "the pieces end on the rectangle's sides");
        CHECK(count_kind(s, RelationKind::Coincident, Ref::entity(rect[3])) == 1 &&
                  count_kind(s, RelationKind::Coincident, Ref::entity(rect[1])) == 1,
              "each cut end lies on the side that cut it");
        CHECK(find_kind(s, RelationKind::Collinear, Ref::entity(right->id)) != nullptr,
              "the pieces stay on one carrier");
        CHECK(find_kind(s, RelationKind::Horizontal, Ref::entity(l)) != nullptr &&
                  count_kind(s, RelationKind::Distance, Ref::entity(l)) == 0,
              "horizontal carries over, the length does not");
        const uint32_t right_id = right->id;
        // The right side moves: the cut end follows it.
        const uint32_t side_end = s.entity(rect[1])->a;
        CHECK(s.drag(Ref::entity(rect[1]), {40, 10}, {45, 10}) &&
                  near(s.at(s.entity(right_id)->a).x, s.at(side_end).x, 1e-7),
              "a cut end follows its cutter");
        // A piece with nothing crossing its inside is removed whole.
        CHECK(s.trim(right_id, {48, 10}, &why) && s.entity(right_id) == nullptr,
              "a piece nothing crosses goes whole");
    }
    {
        Sketch s;
        s.add_rectangle({0, 0}, {40, 20});
        const uint32_t a = s.add_point({-10, 5}), b = s.add_point({20, 5});
        const uint32_t l = s.add_line(a, b);
        CHECK(s.trim(l, {-5, 5}) && s.entity(l) && near(s.at(s.entity(l)->a).x, 0.0) && s.entity(l)->b == b &&
                  s.point(a) == nullptr,
              "trimming the outside end shortens the line to the side, its old end goes");
    }
    {
        Sketch s;
        const uint32_t c = s.add_circle(s.add_point({0, 0}), 10.0);
        s.add_line(s.add_point({-20, 4}), s.add_point({20, 4}));
        s.add_relation(rel(RelationKind::Diameter, Ref::entity(c), Ref::none(), 20.0));
        CHECK(s.trim(c, {0, 10}, &why), "trim the cap of a circle above a line");
        const Entity* e = s.entity(c);
        CHECK(e && e->kind == EntityKind::Arc, "the circle became an arc with the same id");
        CHECK(near(s.at(e->a).y, 4.0) && near(s.at(e->b).y, 4.0) && s.at(e->a).x < 0.0 && s.at(e->b).x > 0.0,
              "it runs counter-clockwise from the left crossing round below to the right one");
        CHECK(near(s.arc_sweep(*e), kPi + 2.0 * std::asin(0.4), 1e-9), "the larger part is left");
        CHECK(near(s.measure(RelationKind::Diameter, Ref::entity(c), Ref::none()), 20.0) &&
                  count_kind(s, RelationKind::Diameter, Ref::entity(c)) == 1,
              "its diameter carries over");
        CHECK(count_kind(s, RelationKind::Coincident) == 2 && s.analyze().ok, "both ends lie on the line");
    }
    {
        Sketch s;
        const uint32_t ac = s.add_point({0, 0});
        const uint32_t arc = s.add_arc(ac, s.add_point({10, 0}), s.add_point({-10, 0.0001}));
        s.add_line(s.add_point({0, -5}), s.add_point({0, 20}));
        const size_t n = s.entities.size();
        CHECK(s.trim(arc, {std::cos(1.4) * 10, std::sin(1.4) * 10}) && s.entities.size() == n,
              "trim an arc's end piece: one arc remains");
        Sketch t;
        const uint32_t tc = t.add_point({0, 0});
        const uint32_t ta = t.add_arc(tc, t.add_point({10, 0}), t.add_point({-10, 0.0001}));
        t.add_line(t.add_point({3, -5}), t.add_point({3, 20}));
        t.add_line(t.add_point({-3, -5}), t.add_point({-3, 20}));
        CHECK(t.trim(ta, {0, 10}) && t.entities.size() == 4 && t.entities.back().kind == EntityKind::Arc &&
                  t.entities.back().c == tc && find_kind(t, RelationKind::Equal, Ref::entity(ta)) != nullptr,
              "trim an arc's middle: two arcs on one centre with equal radii");
    }
    {
        Sketch s;
        const uint32_t l = s.add_line(s.add_point({0, 0}), s.add_point({10, 0}));
        const uint32_t c = s.add_circle(s.add_point({100, 100}), 3.0);
        CHECK(s.trim(l, {5, 0}) && s.entity(l) == nullptr, "nothing crosses a line: the whole line is removed");
        CHECK(s.trim(c, {103, 100}) && s.entity(c) == nullptr, "nothing crosses a circle: it is removed whole");
        CHECK(!s.trim(99, {0, 0}, &why), "a missing entity is refused");
        Sketch t;
        const uint32_t sl = t.add_slot(t.add_point({0, 0}), t.add_point({20, 0}), 4.0);
        t.add_line(t.add_point({10, -10}), t.add_point({10, 10}));
        const Sketch before = t;
        CHECK(!t.trim(sl, {10, 2}, &why) && same(t, before), "a crossed slot is refused");
    }
}

static void test_fillet() {
    std::string why;
    Sketch s;
    const std::vector<uint32_t> rect = s.add_rectangle({0, 0}, {40, 20});
    uint32_t width = 0;
    s.add_relation(rel(RelationKind::Distance, Ref::entity(rect[0]), Ref::none(), 40.0), &width);
    s.add_relation(rel(RelationKind::Distance, Ref::entity(rect[1]), Ref::none(), 20.0));
    s.add_relation(rel(RelationKind::Coincident, Ref::point(s.entity(rect[0])->a), Ref::point(kOrigin)));
    const double area0 = std::fabs(s.profile().signed_area());
    const uint32_t corner = s.entity(rect[1])->b; // top right
    uint32_t arc = 0;
    CHECK(s.fillet(corner, 5.0, &arc, &why), "fillet a rectangle corner");
    CHECK(arc != 0 && s.entity(arc) && s.entity(arc)->kind == EntityKind::Arc && near(s.entity(arc)->size, 5.0),
          "a 5 mm arc");
    const Relation* rad = find_kind(s, RelationKind::Radius, Ref::entity(arc));
    CHECK(count_kind(s, RelationKind::Tangent, Ref::entity(arc)) == 2 && rad && near(rad->value, 5.0),
          "two tangents and a radius dimension");
    int open = -1;
    const geom::Profile p = s.profile(&open);
    CHECK(p.loops.size() == 1 && open == 0 && geom::is_valid(p), "still one closed loop");
    const double drop = area0 - std::fabs(p.signed_area());
    // Within the arc's tessellation (18 chords on the quarter: 0.025 mm^2 of
    // segment area); the exact drop is checked on the B-rep in cad_test.
    CHECK(near(drop, 25.0 - kPi * 25.0 / 4.0, 0.05), "the area drops by r^2 - pi r^2 / 4");
    const Entity* right = s.entity(rect[1]);
    const Entity* top = s.entity(rect[2]);
    CHECK(kink(s, rect[1], arc, right->b) < 1e-7 && kink(s, rect[2], arc, top->a) < 1e-7, "tangent at both ends");
    CHECK(s.point(corner) != nullptr && s.analyze().dof == 0,
          "the corner stays (its height is a distance to it now): still fully defined");
    CHECK(s.set_value(width, 60.0) && near(s.at(corner).x, 60.0, 1e-7) && near(s.entity(arc)->size, 5.0, 1e-7) &&
              kink(s, rect[2], arc, s.entity(rect[2])->a) < 1e-7,
          "the width retyped after the fillet still drives it");
    const Sketch before = s;
    CHECK(!s.fillet(s.entity(rect[0])->b, 30.0, nullptr, &why) && same(s, before) && !why.empty(),
          "a radius that does not fit is refused and changes nothing");
    CHECK(!s.fillet(s.entity(arc)->c, 1.0) && !s.fillet(kOrigin, 1.0) && !s.fillet(corner, -1.0),
          "an arc centre, the origin and a negative radius are refused");

    // A line meeting an arc at a corner.
    Sketch t;
    const uint32_t q = t.add_point({0, 0}), pc = t.add_point({30, 0});
    const uint32_t line = t.add_line(q, pc);
    const uint32_t ac = t.add_point({40, 0});
    const uint32_t big = t.add_arc(ac, pc, t.add_point({40, -10}));
    uint32_t round = 0;
    CHECK(t.fillet(pc, 3.0, &round, &why), "fillet a line and an arc");
    const Entity* fe = t.entity(round);
    CHECK(fe && near(fe->size, 3.0) && count_kind(t, RelationKind::Tangent, Ref::entity(round)) == 2,
          "tangent to both, radius 3");
    const uint32_t touch_line = t.entity(line)->b, touch_arc = t.entity(big)->a;
    CHECK(kink(t, line, round, touch_line) < 1e-7, "tangent to the line where it ends");
    const glm::dvec2 u0 = t.at(touch_arc) - t.at(ac), u1 = t.at(touch_arc) - t.at(fe->c);
    CHECK(std::fabs(cross(glm::normalize(u0), glm::normalize(u1))) < 1e-7 &&
              near(glm::length(t.at(ac) - t.at(fe->c)), 13.0, 1e-7),
          "tangent to the arc from outside where it now starts");
    CHECK(t.point(pc) == nullptr, "an unnamed corner goes away");
}

static void test_polygon() {
    Sketch s;
    const std::vector<uint32_t> lines = s.add_polygon({10, 5}, {30, 5}, 6);
    CHECK(lines.size() == 6, "six sides");
    int open = -1;
    const geom::Profile p = s.profile(&open);
    CHECK(p.loops.size() == 1 && open == 0, "one closed hexagon (its circle is construction)");
    CHECK(near(std::fabs(p.signed_area()), 1.5 * std::sqrt(3.0) * 400.0, 1e-6), "hexagon area 3 sqrt(3) / 2 R^2");
    CHECK(s.analyze().dof == 4, "place, size and turn remain free");
    CHECK(s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[0]), Ref::none(), 12.0)), "one side dimensioned");
    bool equal = true;
    for (uint32_t l : lines) equal &= near(length(s, l), 12.0, 1e-7);
    CHECK(equal && near(std::fabs(s.profile().signed_area()), 1.5 * std::sqrt(3.0) * 144.0, 1e-5),
          "every side follows");
    const Entity* side = s.entity(lines[2]);
    const glm::dvec2 mid = 0.5 * (s.at(side->a) + s.at(side->b));
    CHECK(s.drag(Ref::entity(lines[2]), mid, mid + glm::dvec2(3, 1)), "drag a side");
    equal = true;
    for (uint32_t l : lines) equal &= near(length(s, l), 12.0, 1e-6);
    CHECK(equal && s.analyze().ok, "the polygon stays regular");
    CHECK(s.add_polygon({0, 0}, {1, 0}, 2).empty() && s.add_polygon({0, 0}, {0, 0}, 5).empty(),
          "degenerate polygons are not made");
}

static void test_splines() {
    Sketch s;
    const std::vector<uint32_t> ids = {s.add_point({0, 0}), s.add_point({10, 8}), s.add_point({25, 6}),
                                       s.add_point({40, 15})};
    const uint32_t n = s.add_spline(ids);
    CHECK(n != kNone && ref_label(s, Ref::entity(n)) == "N" + std::to_string(n), "spline label: N");
    std::vector<glm::dvec2> poles;
    std::vector<double> knots;
    std::vector<int> mults;
    CHECK(s.spline_bspline(*s.entity(n), &poles, &knots, &mults), "a spline is a B-spline");
    CHECK(poles.size() == 6 && knots.size() == 4 && mults == std::vector<int>({4, 1, 1, 4}),
          "open: clamped cubic, n + 2 poles");
    CHECK(near(knots[0], 0.0) && near(knots[1], std::hypot(10.0, 8.0)) &&
              near(knots[2] - knots[1], std::hypot(15.0, 2.0)),
          "chord-length parameters");
    bool through = glm::length(poles.front() - s.at(ids.front())) < 1e-12 &&
                   glm::length(poles.back() - s.at(ids.back())) < 1e-12;
    for (size_t k = 0; k + 1 < ids.size(); ++k)
        through &= glm::length(bspline_at(poles, knots, mults, false, knots[k]) - s.at(ids[k])) < 1e-9;
    CHECK(through, "it passes through every fit point");
    const double hh = 1e-4;
    const glm::dvec2 c0 = bspline_at(poles, knots, mults, false, 0.0),
                     c1 = bspline_at(poles, knots, mults, false, hh),
                     c2 = bspline_at(poles, knots, mults, false, 2 * hh);
    CHECK(glm::length(c0 - 2.0 * c1 + c2) / (hh * hh) < 1e-3, "natural end: no curvature at the start");
    bool on = true;
    for (uint32_t id : ids) on &= s.distance_to(*s.entity(n), s.at(id)) < 1e-9;
    CHECK(on, "distance from every fit point to the curve is zero");
    CHECK(format_entity(s, *s.entity(n)) == "N1 spline P1 P2 P3 P4", "spline row");
    {
        Sketch t;
        const uint32_t sp = t.add_spline({t.add_point({0, 0}), t.add_point({7, 3.5}), t.add_point({20, 10})});
        std::vector<glm::dvec2> pp;
        t.spline_bspline(*t.entity(sp), &pp, nullptr, nullptr);
        bool straight = true;
        for (const glm::dvec2& q : pp) straight &= std::fabs(cross(glm::normalize(glm::dvec2(2, 1)), q)) < 1e-9;
        CHECK(straight, "collinear fit points make a straight spline");
    }
    {
        Sketch t;
        const std::vector<uint32_t> q = {t.add_point({0, 0}), t.add_point({20, -3}), t.add_point({30, 12}),
                                         t.add_point({12, 22}), t.add_point({-4, 10})};
        const uint32_t cs = t.add_spline({q[0], q[1], q[2], q[3], q[4], q[0]});
        CHECK(cs != kNone, "a closed spline");
        std::vector<glm::dvec2> pp;
        std::vector<double> kk;
        std::vector<int> mm;
        CHECK(t.spline_bspline(*t.entity(cs), &pp, &kk, &mm) && pp.size() == 5 && kk.size() == 6 &&
                  mm == std::vector<int>(6, 1),
              "closed: periodic, one pole per fit point, simple knots");
        bool thru = true;
        for (size_t k = 0; k < q.size(); ++k)
            thru &= glm::length(bspline_at(pp, kk, mm, true, kk[k]) - t.at(q[k])) < 1e-9;
        CHECK(thru, "the closed spline passes through every fit point");
        const glm::dvec2 before_seam = bspline_at(pp, kk, mm, true, kk.back() - 1e-7);
        CHECK(glm::length(before_seam - t.at(q[0])) < 1e-5, "it closes smoothly at the seam");
        bool closed = false;
        t.outline(*t.entity(cs), &closed);
        int open = -1;
        const geom::Profile p = t.profile(&open);
        CHECK(closed && p.loops.size() == 1 && open == 0 && std::fabs(p.signed_area()) > 400.0 && geom::is_valid(p),
              "a closed spline loop has a profile");
        const uint32_t cut = t.add_line(t.add_point({-10, 5}), t.add_point({40, 5}));
        const std::vector<glm::dvec2> hits = t.intersections(*t.entity(cut), *t.entity(cs));
        bool exact = hits.size() == 2;
        for (const glm::dvec2& h : hits)
            exact &= std::fabs(h.y - 5.0) < 1e-9 && t.distance_to(*t.entity(cs), h) < 1e-9;
        CHECK(exact, "a line crosses the closed spline at two exact points");
    }
    {
        Sketch t;
        const uint32_t a = t.add_point({0, 0}), b = t.add_point({10, 10}), c = t.add_point({20, 0});
        t.add_spline({a, b, c});
        t.add_line(c, a);
        int open = -1;
        CHECK(t.profile(&open).loops.size() == 1 && open == 0, "an open spline and a line chain into a loop");
    }
    CHECK(s.add_spline({ids[0]}) == kNone && s.add_spline({ids[0], ids[0]}) == kNone &&
              s.add_spline({ids[0], ids[1], ids[0]}) == kNone && s.add_spline({ids[0], 999}) == kNone,
          "degenerate splines are not made");
    CHECK(s.drag(Ref::point(ids[1]), s.at(ids[1]), {12, 20}) &&
              s.distance_to(*s.entity(n), {12, 20}) < 1e-9,
          "the spline follows a dragged fit point");
}

static void test_queries() {
    Sketch s;
    const uint32_t l1 = s.add_line(s.add_point({0, 0}), s.add_point({10, 10}));
    const uint32_t l2 = s.add_line(s.add_point({0, 10}), s.add_point({10, 0}));
    std::vector<glm::dvec2> x = s.intersections(*s.entity(l1), *s.entity(l2));
    CHECK(x.size() == 1 && near(x[0].x, 5.0) && near(x[0].y, 5.0), "two lines cross once");
    const uint32_t c = s.add_circle(s.add_point({5, 5}), 3.0);
    CHECK(s.intersections(*s.entity(l1), *s.entity(c)).size() == 2, "a line through a circle: two points");
    const uint32_t arc = s.add_arc(s.add_point({5, 5}), s.add_point({8, 5}), s.add_point({5, 8}));
    x = s.intersections(*s.entity(l1), *s.entity(arc));
    CHECK(x.size() == 1 && near(x[0].x, 5 + 3 / std::sqrt(2.0)), "a quarter arc crosses the diagonal once");
    CHECK(s.intersections(*s.entity(l2), *s.entity(arc)).empty(), "and misses the other diagonal");
    const uint32_t c2 = s.add_circle(s.add_point({9, 5}), 3.0);
    CHECK(s.intersections(*s.entity(c), *s.entity(c2)).size() == 2, "two circles cross twice");
    const uint32_t c3 = s.add_circle(s.add_point({11, 5}), 3.0);
    CHECK(s.intersections(*s.entity(c), *s.entity(c3)).size() == 1, "touching circles meet once");
    CHECK(s.intersections(*s.entity(l1), *s.entity(l1)).empty(), "nothing with itself");
    CHECK(near(s.distance_to(*s.entity(l1), {10, 0}), 5.0 * std::sqrt(2.0)), "distance to a line");
    CHECK(near(s.distance_to(*s.entity(c), {5, 5}), 3.0), "distance to a circle from its centre");
    CHECK(near(s.distance_to(*s.entity(arc), {5, 0}), std::hypot(3.0, 5.0)),
          "distance to an arc from outside its sweep: to its nearer end");
    const uint32_t sl = s.add_slot(s.add_point({0, 30}), s.add_point({20, 30}), 6.0);
    CHECK(near(s.distance_to(*s.entity(sl), {10, 30}), 3.0) && near(s.distance_to(*s.entity(sl), {-3, 30}), 0.0),
          "distance to a slot's outline");
    CHECK(s.intersections(*s.entity(sl), *s.entity(s.add_line(s.add_point({10, 20}), s.add_point({10, 40})))).size() == 2,
          "a line across a slot meets its outline twice");
}

int main() {
    // --- an empty sketch has an origin and nothing to solve --------------------
    {
        Sketch s;
        CHECK(s.points.size() == 1 && s.points[0].id == kOrigin, "origin is point 0");
        const SolveReport r = s.solve();
        CHECK(r.ok && r.dof == 0 && r.unknowns == 0, "empty sketch solves trivially");
    }

    // --- one free line: four degrees of freedom, each relation takes one -------
    {
        Sketch s;
        const uint32_t a = s.add_point({10, 5}), b = s.add_point({50, 9});
        const uint32_t l = s.add_line(a, b);
        CHECK(s.analyze().dof == 4, "free line has 4 dof");
        SolveReport rep;
        CHECK(s.add_relation(rel(RelationKind::Horizontal, Ref::entity(l)), nullptr, &rep),
              "horizontal applies");
        CHECK(rep.dof == 3, "horizontal removes one dof");
        CHECK(near(s.at(a).y, s.at(b).y), "line is horizontal");
        // Least change: the two ends meet in the middle rather than one jumping.
        CHECK(near(s.at(a).y, 7.0) && near(s.at(a).x, 10.0) && near(s.at(b).x, 50.0),
              "minimum-norm step splits the correction and leaves x alone");
        CHECK(s.add_relation(rel(RelationKind::Distance, Ref::entity(l), Ref::none(), 100.0),
                             nullptr, &rep),
              "length applies");
        CHECK(rep.dof == 2 && near(length(s, l), 100.0), "length is 100 and dof is 2");
        CHECK(s.add_relation(rel(RelationKind::Coincident, Ref::point(a), Ref::point(kOrigin)),
                             nullptr, &rep),
              "coincident with origin applies");
        CHECK(rep.dof == 0, "fully defined");
        CHECK(near(s.at(a).x, 0.0) && near(s.at(a).y, 0.0) && near(s.at(b).x, 100.0) &&
                  near(s.at(b).y, 0.0),
              "line runs from the origin to (100, 0)");

        // A second, different length cannot hold: refused, nothing changes.
        const Sketch before = s;
        std::string why;
        CHECK(!s.add_relation(rel(RelationKind::Vertical, Ref::entity(l)), nullptr, nullptr,
                              &why),
              "vertical on a horizontal line of fixed length is refused");
        CHECK(same(s, before), "refusal restores the sketch bit for bit");
        CHECK(!why.empty(), "refusal says why");
        CHECK(!s.add_relation(rel(RelationKind::Horizontal, Ref::entity(l)), nullptr, nullptr,
                              &why) && why == "ALREADY APPLIED",
              "the same relation twice is refused");
        // A redundant dimension (already implied) is refused too.
        CHECK(!s.add_relation(rel(RelationKind::DistanceX, Ref::point(a), Ref::point(b), 100.0),
                              nullptr, nullptr, &why),
              "redundant dimension is refused");
        CHECK(same(s, before), "redundant refusal restores the sketch");

        // Retyping the dimension moves the geometry; an impossible value does not.
        CHECK(s.set_value(s.relations[1].id, 250.0), "retype length");
        CHECK(near(s.at(b).x, 250.0), "end follows the retyped length");
        const Sketch good = s;
        CHECK(!s.set_value(s.relations[1].id, -5.0), "negative length is refused");
        CHECK(same(s, good), "failed retype restores the sketch");
        CHECK(!s.set_value(s.relations[0].id, 3.0), "a geometric relation has no value");
    }

    // --- rectangle: born horizontal/vertical, two dimensions and an anchor ------
    {
        Sketch s;
        const std::vector<uint32_t> lines = s.add_rectangle({3, 4}, {120, 60});
        CHECK(lines.size() == 4 && s.relations.size() == 4, "rectangle has 4 lines, 4 relations");
        CHECK(s.solve().ok && s.analyze().dof == 4, "rectangle has 4 dof (place, width, height)");
        SolveReport rep;
        CHECK(s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[0]), Ref::none(),
                                 304.8)),
              "width");
        CHECK(s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[1]), Ref::none(),
                                 292.1)),
              "height");
        const uint32_t corner = s.entity(lines[0])->a;
        CHECK(s.add_relation(rel(RelationKind::Coincident, Ref::point(corner),
                                 Ref::point(kOrigin)),
                             nullptr, &rep),
              "corner on origin");
        CHECK(rep.dof == 0, "rectangle fully defined");
        glm::dvec2 lo, hi;
        s.bounds(&lo, &hi);
        CHECK(near(lo.x, 0) && near(lo.y, 0) && near(hi.x, 304.8) && near(hi.y, 292.1),
              "rectangle is 304.8 x 292.1 at the origin");
        int open = -1;
        const geom::Profile p = s.profile(&open);
        CHECK(p.loops.size() == 1 && p.loops[0].size() == 4 && open == 0, "one closed loop");
        CHECK(near(std::fabs(p.signed_area()), 304.8 * 292.1, 1e-3), "profile area");

        // Holes dimensioned from the origin: circle + diameter + dx + dy.
        const uint32_t c1 = s.add_circle(s.add_point({20, 30}), 2.0);
        CHECK(s.add_relation(rel(RelationKind::Diameter, Ref::entity(c1), Ref::none(), 2.5)),
              "diameter");
        CHECK(near(s.entity(c1)->size, 1.25), "radius is half the diameter");
        CHECK(s.add_relation(rel(RelationKind::DistanceX, Ref::point(kOrigin), Ref::entity(c1),
                                 12.35)),
              "dx from origin names the circle");
        CHECK(s.add_relation(rel(RelationKind::DistanceY, Ref::point(kOrigin), Ref::entity(c1),
                                 160.0),
                             nullptr, &rep),
              "dy from origin");
        CHECK(rep.dof == 0, "hole fully defined");
        CHECK(near(s.at(s.entity(c1)->a).x, 12.35) && near(s.at(s.entity(c1)->a).y, 160.0),
              "hole centre at (12.35, 160)");
        {
            // X and Y offsets are signed coordinates: the same row means the
            // same place whichever side the hole was drawn on.
            Sketch t;
            const uint32_t h = t.add_circle(t.add_point({35, 40}), 2.0);
            CHECK(t.add_relation(rel(RelationKind::DistanceX, Ref::point(kOrigin), Ref::entity(h),
                                     -12.35)) &&
                      t.add_relation(rel(RelationKind::DistanceY, Ref::point(kOrigin),
                                         Ref::entity(h), -160.0)),
                  "negative offsets apply");
            CHECK(near(t.at(t.entity(h)->a).x, -12.35) && near(t.at(t.entity(h)->a).y, -160.0),
                  "a hole drawn at (+35, +40) lands at (-12.35, -160)");
            CHECK(near(t.measure(RelationKind::DistanceX, Ref::point(kOrigin), Ref::entity(h)),
                       -12.35) && format_relation(t, t.relations[0]) == "dx O C1 -12.35",
                  "the row reads back with its sign");
        }
        // A second hole equal to the first, 60 further along Y, same X.
        const uint32_t c2 = s.add_circle(s.add_point({15, 225}), 3.0);
        CHECK(s.add_relation(rel(RelationKind::Equal, Ref::entity(c1), Ref::entity(c2))),
              "equal circles");
        CHECK(near(s.entity(c2)->size, 1.25), "equal radius");
        CHECK(s.add_relation(rel(RelationKind::Vertical, Ref::entity(c1), Ref::entity(c2))),
              "two centres vertical");
        CHECK(s.add_relation(rel(RelationKind::Distance, Ref::entity(c1), Ref::entity(c2), 60.0),
                             nullptr, &rep),
              "centre distance");
        CHECK(rep.dof == 0 && near(s.at(s.entity(c2)->a).y, 220.0) &&
                  near(s.at(s.entity(c2)->a).x, 12.35),
              "second hole lands at (12.35, 220)");
        std::string why;
        CHECK(!s.add_relation(rel(RelationKind::Diameter, Ref::entity(c2), Ref::none(), 9.0),
                              nullptr, nullptr, &why),
              "a second driving size on equal circles is refused");
        const geom::Profile with_holes = s.profile(&open);
        CHECK(with_holes.loops.size() == 3 && open == 0, "plate with two holes: three loops");
        CHECK(geom::is_valid(with_holes), "nested profile is valid");
    }

    // --- parallel, perpendicular, equal, angle, point on line --------------------
    {
        Sketch s;
        const uint32_t l1 = s.add_line(s.add_point({0, 0}), s.add_point({40, 3}));
        const uint32_t l2 = s.add_line(s.add_point({5, 20}), s.add_point({30, 31}));
        CHECK(s.add_relation(rel(RelationKind::Parallel, Ref::entity(l1), Ref::entity(l2))),
              "parallel");
        const glm::dvec2 d1 = s.at(s.entity(l1)->b) - s.at(s.entity(l1)->a);
        const glm::dvec2 d2 = s.at(s.entity(l2)->b) - s.at(s.entity(l2)->a);
        CHECK(near(d1.x * d2.y - d1.y * d2.x, 0.0, 1e-6), "lines are parallel");
        CHECK(s.add_relation(rel(RelationKind::Equal, Ref::entity(l1), Ref::entity(l2))),
              "equal length");
        CHECK(near(length(s, l1), length(s, l2)), "lengths match");
        CHECK(s.add_relation(rel(RelationKind::Distance, Ref::entity(l1), Ref::entity(l2), 25.0)),
              "line-line distance");
        CHECK(near(s.measure(RelationKind::Distance, Ref::entity(l1), Ref::entity(l2)), 25.0),
              "lines are 25 apart");
        std::string why;
        CHECK(!s.add_relation(rel(RelationKind::Perpendicular, Ref::entity(l1), Ref::entity(l2)),
                              nullptr, nullptr, &why),
              "perpendicular conflicts with parallel");

        Sketch t;
        const uint32_t a = t.add_line(t.add_point({0, 0}), t.add_point({50, 0}));
        const uint32_t b = t.add_line(t.add_point({0, 0}), t.add_point({40, 30}));
        CHECK(t.add_relation(rel(RelationKind::Angle, Ref::entity(a), Ref::entity(b), 60.0)),
              "angle");
        CHECK(near(t.measure(RelationKind::Angle, Ref::entity(a), Ref::entity(b)), 60.0, 1e-6),
              "angle is 60 degrees");
        CHECK(t.at(t.entity(b)->b).y > 0.0, "the angle keeps its side");
        CHECK(t.add_relation(rel(RelationKind::Perpendicular, Ref::entity(a), Ref::entity(b))) ==
                  false,
              "perpendicular conflicts with a 60 degree angle");
        const uint32_t c = t.add_line(t.add_point({10, 40}), t.add_point({60, 44}));
        CHECK(t.add_relation(rel(RelationKind::Perpendicular, Ref::entity(a), Ref::entity(c))),
              "perpendicular");
        const glm::dvec2 da = t.at(t.entity(a)->b) - t.at(t.entity(a)->a);
        const glm::dvec2 dc = t.at(t.entity(c)->b) - t.at(t.entity(c)->a);
        CHECK(near(glm::dot(da, dc), 0.0, 1e-6), "lines are perpendicular");
        // Point on line (coincident with a line's carrier), then a set distance.
        const uint32_t p = t.add_point({25, 7});
        const uint32_t circle = t.add_circle(p, 4.0);
        CHECK(t.add_relation(rel(RelationKind::Coincident, Ref::entity(circle), Ref::entity(a))),
              "circle centre on a line");
        const glm::dvec2 a0 = t.at(t.entity(a)->a), a1 = t.at(t.entity(a)->b);
        const glm::dvec2 dir = glm::normalize(a1 - a0);
        const glm::dvec2 off = t.at(p) - a0;
        CHECK(near(dir.x * off.y - dir.y * off.x, 0.0, 1e-6), "centre lies on the line");
        const uint32_t q = t.add_point({30, 12});
        CHECK(t.add_relation(rel(RelationKind::Distance, Ref::point(q), Ref::entity(a), 20.0)),
              "point-line distance");
        CHECK(near(t.measure(RelationKind::Distance, Ref::point(q), Ref::entity(a)), 20.0),
              "point is 20 from the line");
        const glm::dvec2 offq = t.at(q) - t.at(t.entity(a)->a);
        const glm::dvec2 dirq = glm::normalize(t.at(t.entity(a)->b) - t.at(t.entity(a)->a));
        CHECK(dirq.x * offq.y - dirq.y * offq.x > 0.0, "the point stays on its side of the line");
    }

    // --- slot: centre distance, width, direction ---------------------------------
    {
        Sketch s;
        const uint32_t sl = s.add_slot(s.add_point({10, 10}), s.add_point({38, 13}), 5.0);
        CHECK(sl != kNone, "slot added");
        CHECK(s.add_relation(rel(RelationKind::Horizontal, Ref::entity(sl))), "slot horizontal");
        CHECK(s.add_relation(rel(RelationKind::Distance, Ref::entity(sl), Ref::none(), 30.0)),
              "slot centre distance");
        SolveReport rep;
        CHECK(s.add_relation(rel(RelationKind::Diameter, Ref::entity(sl), Ref::none(), 6.4),
                             nullptr, &rep),
              "slot width as diameter");
        CHECK(near(s.entity(sl)->size, 6.4) && rep.dof == 2, "slot is 6.4 wide, free to move");
        const geom::Profile p = s.profile();
        CHECK(p.loops.size() == 1 && geom::is_valid(p), "slot profile is one valid loop");
        const double expected = 30.0 * 6.4 + 3.14159265358979 * 3.2 * 3.2;
        CHECK(near(std::fabs(p.signed_area()), expected, 0.2), "slot area within tessellation");
    }

    // --- profiles: open chains are reported, construction is left out ------------
    {
        Sketch s;
        const uint32_t p0 = s.add_point({0, 0}), p1 = s.add_point({10, 0}),
                       p2 = s.add_point({10, 10});
        s.add_line(p0, p1);
        s.add_line(p1, p2);
        int open = 0;
        CHECK(s.profile(&open).empty() && open == 1, "open chain: no profile, one open path");
        s.add_line(p2, p0);
        CHECK(s.profile(&open).loops.size() == 1 && open == 0, "closing the chain makes a loop");
        // A separate triangle drawn with its own points closes by position.
        const uint32_t q0 = s.add_point({20, 0}), q1 = s.add_point({30, 0}),
                       q2 = s.add_point({30, 10}), q3 = s.add_point({20, 0});
        s.add_line(q0, q1);
        s.add_line(q1, q2);
        s.add_line(q2, q3);
        CHECK(s.profile(&open).loops.size() == 2 && open == 0,
              "end points drawn onto each other join");
        const uint32_t ref = s.add_line(s.add_point({-5, -5}), s.add_point({40, 40}), true);
        CHECK(s.profile(&open).loops.size() == 2 && open == 0, "construction line is left out");
        CHECK(s.remove_entity(ref) && s.entity(ref) == nullptr, "entity removed");
        CHECK(s.points.size() == 8, "its unshared points go with it");
    }

    // --- text: one grammar for rows, both directions ------------------------------
    {
        Sketch s;
        const std::vector<uint32_t> lines = s.add_rectangle({0, 0}, {80, 40});
        const uint32_t c = s.add_circle(s.add_point({20, 20}), 3.0);
        Relation r;
        std::string why;
        CHECK(parse_relation(s, "distance L1 305", 1.0, &r, &why) &&
                  r.kind == RelationKind::Distance && r.a == Ref::entity(lines[0]) &&
                  near(r.value, 305.0),
              "parse distance");
        CHECK(s.add_relation(r), "parsed row applies");
        CHECK(format_relation(s, s.relations.back()) == "distance L1 305", "row formats back");
        CHECK(parse_relation(s, "dia C5 = 0.25", 25.4, &r, &why) &&
                  r.kind == RelationKind::Diameter && near(r.value, 6.35),
              "abbreviation, '=' and inch scale");
        CHECK(s.add_relation(r), "diameter row applies");
        CHECK(format_relation(s, s.relations.back(), 25.4) == "diameter C5 0.25",
              "row formats in display units");
        CHECK(parse_relation(s, "dx O C5 12.7", 1.0, &r, &why) && r.a == Ref::point(kOrigin),
              "origin is named O");
        CHECK(parse_relation(s, "eq L1 L3", 1.0, &r, &why) && r.kind == RelationKind::Equal,
              "equal abbreviation");
        CHECK(parse_relation(s, "angle L1 L2", 1.0, &r, &why) && near(r.value, 90.0, 1e-6),
              "a dimension without a value takes the measurement");
        CHECK(!parse_relation(s, "distance L9 3", 1.0, &r, &why), "missing entity is an error");
        CHECK(!parse_relation(s, "horizontal L1 4", 1.0, &r, &why),
              "a value on a geometric relation is an error");
        CHECK(!parse_relation(s, "wobble L1", 1.0, &r, &why), "unknown word is an error");
        CHECK(!parse_relation(s, "diameter L1 4", 1.0, &r, &why), "diameter needs a circle");
        CHECK(ref_label(s, Ref::entity(c)) == "C5" && ref_label(s, Ref::point(kOrigin)) == "O",
              "labels");
        Ref ref;
        CHECK(parse_ref(s, "c5", &ref) && ref == Ref::entity(c), "labels parse case-insensitively");
        CHECK(!parse_ref(s, "L5", &ref), "a label with the wrong letter does not parse");
        CHECK(format_entity(s, *s.entity(c)) == "C5 circle P5 dia 6.35", "entity row");
    }

    // --- candidates: what can be said about one thing, or about two ----------------
    {
        Sketch s;
        const uint32_t l1 = s.add_line(s.add_point({0, 0}), s.add_point({40, 3}));
        const uint32_t l2 = s.add_line(s.add_point({5, 20}), s.add_point({30, 31}));
        const uint32_t c = s.add_circle(s.add_point({20, 10}), 3.0);
        auto has = [](const std::vector<Relation>& v, RelationKind k) {
            for (const Relation& r : v)
                if (r.kind == k) return true;
            return false;
        };
        std::vector<Relation> one = candidates(s, Ref::entity(l1), Ref::none());
        CHECK(has(one, RelationKind::Horizontal) && has(one, RelationKind::Vertical) &&
                  has(one, RelationKind::Distance) && one.size() == 3,
              "a line offers horizontal, vertical, length");
        CHECK(near(one.back().value, std::hypot(40.0, 3.0)), "length candidate is measured");
        std::vector<Relation> two = candidates(s, Ref::entity(l1), Ref::entity(l2));
        CHECK(has(two, RelationKind::Parallel) && has(two, RelationKind::Perpendicular) &&
                  has(two, RelationKind::Equal) && has(two, RelationKind::Angle),
              "two lines offer parallel, perpendicular, equal, angle");
        std::vector<Relation> circ = candidates(s, Ref::entity(c), Ref::none());
        CHECK(has(circ, RelationKind::Diameter) && has(circ, RelationKind::DistanceX) &&
                  has(circ, RelationKind::DistanceY),
              "a circle offers diameter and its offsets from the origin");
        CHECK(s.add_relation(rel(RelationKind::Horizontal, Ref::entity(l1))), "apply one");
        one = candidates(s, Ref::entity(l1), Ref::none());
        CHECK(!has(one, RelationKind::Horizontal) && !has(one, RelationKind::Vertical),
              "an applied direction is no longer offered");
        std::vector<Relation> pl = candidates(s, Ref::entity(c), Ref::entity(l1));
        CHECK(has(pl, RelationKind::Distance) && has(pl, RelationKind::Coincident),
              "circle and line offer distance and coincident");
    }

    // --- determinism and scale -------------------------------------------------------
    {
        auto build = [](double k) {
            Sketch s;
            const std::vector<uint32_t> lines = s.add_rectangle({1 * k, 2 * k}, {7 * k, 5 * k});
            s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[0]), Ref::none(), 30 * k));
            s.add_relation(rel(RelationKind::Distance, Ref::entity(lines[1]), Ref::none(), 20 * k));
            s.add_relation(rel(RelationKind::Coincident, Ref::point(s.entity(lines[0])->a),
                               Ref::point(kOrigin)));
            return s;
        };
        const Sketch a = build(1.0), b = build(1.0);
        CHECK(same(a, b), "same input, bit-identical result");
        for (double k : {1e-3, 1.0, 1e4}) {
            Sketch s = build(k);
            glm::dvec2 lo, hi;
            s.bounds(&lo, &hi);
            CHECK(s.analyze().dof == 0 && near(hi.x, 30 * k, 1e-6 * k) &&
                      near(hi.y, 20 * k, 1e-6 * k),
                  "solves at 1 micron, 1 mm and 10 m scales");
        }
    }

    // --- malformed input never corrupts a sketch -------------------------------------
    {
        Sketch s;
        const uint32_t l = s.add_line(s.add_point({0, 0}), s.add_point({10, 0}));
        const Sketch before = s;
        std::string why;
        CHECK(!s.add_relation(rel(RelationKind::Distance, Ref::entity(99)), nullptr, nullptr, &why),
              "missing entity refused");
        CHECK(!s.add_relation(rel(RelationKind::Distance, Ref::entity(l), Ref::none(),
                                  std::nan("")),
                              nullptr, nullptr, &why),
              "non-finite value refused");
        CHECK(!s.add_relation(rel(RelationKind::Parallel, Ref::entity(l), Ref::entity(l)),
                              nullptr, nullptr, &why),
              "a thing cannot relate to itself");
        CHECK(!s.add_relation(rel(RelationKind::Angle, Ref::entity(l), Ref::point(1), 30.0),
                              nullptr, nullptr, &why),
              "angle needs two lines");
        CHECK(same(s, before), "every refusal left the sketch untouched");
        CHECK(s.add_line(1, 1) == kNone && s.add_circle(1, -2.0) == kNone &&
                  s.add_slot(1, 2, 0.0) == kNone && s.add_line(1, 77) == kNone,
              "degenerate entities are not created");
    }

    test_arcs();
    test_tangent_line_arc();
    test_new_relations();
    test_relation_for();
    test_drag();
    test_trim();
    test_fillet();
    test_polygon();
    test_splines();
    test_queries();

    std::printf("sketch_test: %d checks, %d failed\n", checks, fails);
    return fails == 0 ? 0 : 1;
}
