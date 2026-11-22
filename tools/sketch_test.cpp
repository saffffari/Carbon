// Headless self-test of the parametric sketch core (src/sketch/sketch.*):
// every relation kind, degrees of freedom, least-change behaviour, refusal of
// conflicting and redundant relations with bit-for-bit restoration, profile
// extraction, the text grammar and determinism. Exits non-zero on any failure.
#include "sketch/sketch.hpp"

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

    std::printf("sketch_test: %d checks, %d failed\n", checks, fails);
    return fails == 0 ? 0 : 1;
}
