#include "sketch.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <utility>

namespace photon::sketch {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;

double cross2(const glm::dvec2& a, const glm::dvec2& b) { return a.x * b.y - a.y * b.x; }
glm::dvec2 perp(const glm::dvec2& v) { return {-v.y, v.x}; }
bool finite2(const glm::dvec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }
glm::dvec2 dir_at(double a) { return {std::cos(a), std::sin(a)}; }

// Counter-clockwise turn from direction u to direction v, in (0, 2pi].
double ccw_sweep(const glm::dvec2& u, const glm::dvec2& v) {
    double a = std::atan2(cross2(u, v), glm::dot(u, v));
    if (a <= 0.0) a += kTwoPi;
    return a;
}

// An angle in [0, 2pi).
double wrap_2pi(double a) {
    a = std::fmod(a, kTwoPi);
    if (a < 0.0) a += kTwoPi;
    if (a >= kTwoPi) a -= kTwoPi;
    return a;
}

bool line_like(const Entity* e) {
    return e && (e->kind == EntityKind::Line || e->kind == EntityKind::Slot);
}
bool is_round(const Entity* e) {
    return e && (e->kind == EntityKind::Circle || e->kind == EntityKind::Arc);
}
// Entities with a size unknown in the solver: circle and arc radius, slot width.
bool sized_kind(EntityKind k) {
    return k == EntityKind::Circle || k == EntityKind::Slot || k == EntityKind::Arc;
}
uint32_t centre_id(const Entity& e) {
    return e.kind == EntityKind::Circle ? e.a : e.kind == EntityKind::Arc ? e.c : kNone;
}
bool closed_spline(const Entity& e) {
    return e.kind == EntityKind::Spline && e.pts.size() > 1 && e.pts.front() == e.pts.back();
}
bool uses_point(const Entity& e, uint32_t pid) {
    if (e.a == pid || e.b == pid || e.c == pid) return true;
    return std::find(e.pts.begin(), e.pts.end(), pid) != e.pts.end();
}

const Entity* as_entity(const Sketch& s, Ref r) {
    return r.type == Ref::Type::Entity ? s.entity(r.id) : nullptr;
}

// A point reference, or the centre of a circle or arc named in its place.
uint32_t as_point(const Sketch& s, Ref r) {
    if (r.type == Ref::Type::Point) return s.point(r.id) ? r.id : kNone;
    const Entity* e = as_entity(s, r);
    return is_round(e) ? centre_id(*e) : kNone;
}

const Entity* as_line(const Sketch& s, Ref r) {
    const Entity* e = as_entity(s, r);
    return line_like(e) ? e : nullptr;
}

const Entity* as_round(const Sketch& s, Ref r) {
    const Entity* e = as_entity(s, r);
    return is_round(e) ? e : nullptr;
}

bool plain_point(const Sketch& s, Ref r) { return r.type == Ref::Type::Point && s.point(r.id); }

// Coincident of a plain point and a circle or arc: the point lies on the curve.
bool point_on_curve(const Sketch& s, Ref a, Ref b, uint32_t* point, const Entity** curve) {
    if (plain_point(s, a) && as_round(s, b)) {
        *point = a.id;
        *curve = as_round(s, b);
        return true;
    }
    if (plain_point(s, b) && as_round(s, a)) {
        *point = b.id;
        *curve = as_round(s, a);
        return true;
    }
    return false;
}

// What Midpoint can measure along: a line (or a slot's centre line) or an arc.
bool has_midpoint(const Entity* e) { return line_like(e) || (e && e->kind == EntityKind::Arc); }

// The radius a circle or arc is drawn with: an arc's through its start point.
double radius_of(const Sketch& s, const Entity& e) {
    if (e.kind == EntityKind::Circle) return e.size;
    if (e.kind == EntityKind::Arc) return glm::length(s.at(e.a) - s.at(e.c));
    return 0.0;
}

// ---------------------------------------------------------------------------
// Compiled relation: indices resolved once per solve, side signs frozen from
// the geometry the solve starts from so a dimension never jumps to the mirror
// solution on its own.
// ---------------------------------------------------------------------------
enum class Form : uint8_t {
    CoincidentPP, CoincidentPL, Horizontal, Vertical, Parallel, Perpendicular,
    EqualLL, EqualSize, DistancePP, DistancePL, DistanceX, DistanceY, Angle,
    SizeLinear,   // scale * size - value (diameter / radius of circles, arcs and slots)
    OnCircle,     // |p0 - p1| - size: p0 on the circle with centre p1
    ArcRim,       // internal: |p1 - p0| - size, an arc end on its own circle
    TangentLC,    // sign * distance(centre p2, carrier p0 p1) - size
    TangentLCAt,  // the arc (centre p2) runs along sign * (p1 - p0) at the shared end p3
    TangentCC,    // |p0 - p1| - (s0 + s1), or |p0 - p1| - value2 (s0 - s1) inside
    TangentCCAt,  // centres p0, p1 and the shared end p2 in line, sides by sign
    MidpointLine, // p0 = (p1 + p2) / 2
    MidpointArc,  // p0 = the middle of the arc centre p1, from p2 to p3, radius s0
    Symmetric,    // p0, p1 mirrored about the carrier p2 p3
    Fix,          // p0 = (value, value2)
    Collinear,    // p2 and p3 on the carrier p0 p1
};

struct Compiled {
    Form form = Form::CoincidentPP;
    int p[4] = {-1, -1, -1, -1}; // positions in Sketch::points
    int s[2] = {-1, -1};         // positions in the size-unknown block
    double value = 0.0;
    double value2 = 0.0;
    double sign = 1.0;
    double scale = 1.0;
    int rows = 1;
};

struct System {
    const Sketch* sk = nullptr;
    std::vector<int> point_pos;  // id -> position (dense by id), -1 if absent
    std::vector<int> entity_pos; // id -> position
    std::vector<int> size_slot;  // entity position -> size unknown slot, -1
    std::vector<int> joint;      // point position -> representative of its coincident group
    int n_points = 0;            // including the origin
    int n_sizes = 0;
    std::vector<Compiled> rel;   // arcs' own rows first, then one entry per relation
    int relations_compiled = 0;
    int unknowns() const { return 2 * (n_points - 1) + n_sizes; }

    glm::dvec2 pt(const double* x, int pos) const {
        if (pos <= 0) return {0.0, 0.0}; // origin (or unresolved: treated as origin)
        return {x[2 * (pos - 1)], x[2 * (pos - 1) + 1]};
    }
    double size(const double* x, int slot) const {
        return x[2 * (n_points - 1) + slot];
    }
    int pos(uint32_t id) const { return id < point_pos.size() ? point_pos[id] : -1; }
    int slot(const Entity* e) const {
        const int i = e && e->id < entity_pos.size() ? entity_pos[e->id] : -1;
        return i >= 0 ? size_slot[(size_t)i] : -1;
    }
    // The same point, or two points held together by coincident relations.
    bool same_joint(uint32_t p, uint32_t q) const {
        if (p == q) return true;
        const int a = pos(p), b = pos(q);
        return a >= 0 && b >= 0 && joint[(size_t)a] == joint[(size_t)b];
    }
};

double angle_between(const glm::dvec2& d1, const glm::dvec2& d2) {
    return std::atan2(cross2(d1, d2), glm::dot(d1, d2));
}

double wrap_pi(double a) {
    while (a > kPi) a -= 2.0 * kPi;
    while (a <= -kPi) a += 2.0 * kPi;
    return a;
}

double mean_len(const glm::dvec2& d1, const glm::dvec2& d2) {
    return std::max(std::sqrt(glm::length(d1) * glm::length(d2)), 1e-12);
}

double safe_len(const glm::dvec2& v) { return std::max(glm::length(v), 1e-12); }

// Residuals of one relation, all in millimetre-like units so one tolerance
// governs them (angular terms are scaled by a length).
int form_residual(const System& sy, const Compiled& c, const double* x, double* out) {
    const glm::dvec2 a = sy.pt(x, c.p[0]), b = sy.pt(x, c.p[1]);
    const glm::dvec2 e = sy.pt(x, c.p[2]), f = sy.pt(x, c.p[3]);
    switch (c.form) {
        case Form::CoincidentPP:
            out[0] = b.x - a.x;
            out[1] = b.y - a.y;
            return 2;
        case Form::CoincidentPL: {
            const glm::dvec2 d = e - b;
            out[0] = cross2(d, a - b) / safe_len(d);
            return 1;
        }
        case Form::Horizontal: out[0] = b.y - a.y; return 1;
        case Form::Vertical: out[0] = b.x - a.x; return 1;
        case Form::Parallel: {
            const glm::dvec2 d1 = b - a, d2 = f - e;
            out[0] = cross2(d1, d2) / mean_len(d1, d2);
            return 1;
        }
        case Form::Perpendicular: {
            const glm::dvec2 d1 = b - a, d2 = f - e;
            out[0] = glm::dot(d1, d2) / mean_len(d1, d2);
            return 1;
        }
        case Form::EqualLL: out[0] = glm::length(b - a) - glm::length(f - e); return 1;
        case Form::EqualSize: out[0] = sy.size(x, c.s[0]) - sy.size(x, c.s[1]); return 1;
        case Form::DistancePP: out[0] = glm::length(b - a) - c.value; return 1;
        case Form::DistancePL: {
            const glm::dvec2 d = e - b;
            out[0] = c.sign * cross2(d, a - b) / safe_len(d) - c.value;
            return 1;
        }
        case Form::DistanceX: out[0] = c.sign * (b.x - a.x) - c.value; return 1;
        case Form::DistanceY: out[0] = c.sign * (b.y - a.y) - c.value; return 1;
        case Form::Angle: {
            const glm::dvec2 d1 = b - a, d2 = f - e;
            out[0] = wrap_pi(c.sign * angle_between(d1, d2) - c.value) * mean_len(d1, d2);
            return 1;
        }
        case Form::SizeLinear: out[0] = c.scale * sy.size(x, c.s[0]) - c.value; return 1;
        case Form::OnCircle: out[0] = glm::length(a - b) - sy.size(x, c.s[0]); return 1;
        case Form::ArcRim: out[0] = glm::length(b - a) - sy.size(x, c.s[0]); return 1;
        case Form::TangentLC: {
            const glm::dvec2 d = b - a;
            out[0] = c.sign * cross2(d, e - a) / safe_len(d) - sy.size(x, c.s[0]);
            return 1;
        }
        case Form::TangentLCAt: {
            // Linear in the angle between the arc's tangent at the shared end
            // and the line, so the end lands exactly on the tangent point.
            const glm::dvec2 t = perp(f - e), u = c.sign * (b - a);
            out[0] = angle_between(t, u) * glm::length(f - e);
            return 1;
        }
        case Form::TangentCC: {
            const double d = glm::length(a - b);
            const double r0 = sy.size(x, c.s[0]), r1 = sy.size(x, c.s[1]);
            out[0] = c.sign > 0.0 ? d - (r0 + r1) : d - c.value2 * (r0 - r1);
            return 1;
        }
        case Form::TangentCCAt: {
            // External: the centres lie on opposite sides of the shared end,
            // so e - a runs on into b - e. Internal: one side, e - a along e - b.
            const glm::dvec2 u0 = e - a, u1 = c.sign > 0.0 ? b - e : e - b;
            out[0] = angle_between(u0, u1) * mean_len(u0, u1);
            return 1;
        }
        case Form::MidpointLine: {
            const glm::dvec2 m = 0.5 * (b + e);
            out[0] = a.x - m.x;
            out[1] = a.y - m.y;
            return 2;
        }
        case Form::MidpointArc: {
            const glm::dvec2 us = e - b, ue = f - b;
            const double mid = std::atan2(us.y, us.x) + 0.5 * ccw_sweep(us, ue);
            const glm::dvec2 m = b + sy.size(x, c.s[0]) * dir_at(mid);
            out[0] = a.x - m.x;
            out[1] = a.y - m.y;
            return 2;
        }
        case Form::Symmetric: {
            const glm::dvec2 d = f - e;
            const double len = safe_len(d);
            out[0] = cross2(d, 0.5 * (a + b) - e) / len; // the midpoint is on the line
            out[1] = glm::dot(b - a, d) / len;           // the pair is square to it
            return 2;
        }
        case Form::Fix:
            out[0] = a.x - c.value;
            out[1] = a.y - c.value2;
            return 2;
        case Form::Collinear: {
            const glm::dvec2 d = b - a;
            const double len = safe_len(d);
            out[0] = cross2(d, e - a) / len;
            out[1] = cross2(d, f - a) / len;
            return 2;
        }
    }
    return 0;
}

// The end of `arc` that `other` (a line or an arc) shares, or kNone.
uint32_t shared_end(const System& sy, const Entity& other, const Entity& arc) {
    for (uint32_t q : {arc.a, arc.b})
        for (uint32_t p : {other.a, other.b})
            if (sy.same_joint(p, q)) return q;
    return kNone;
}

// The configuration a tangent between `a` and `b` would keep if made now.
bool tangent_config(const Sketch& s, Ref ra, Ref rb, double* value, double* value2) {
    const Entity* ea = as_entity(s, ra);
    const Entity* eb = as_entity(s, rb);
    if (!ea || !eb) return false;
    if ((line_like(ea) && is_round(eb)) || (is_round(ea) && line_like(eb))) {
        const Entity* l = line_like(ea) ? ea : eb;
        const Entity* cv = l == ea ? eb : ea;
        const glm::dvec2 d = s.at(l->b) - s.at(l->a);
        *value = cross2(d, s.at(centre_id(*cv)) - s.at(l->a)) < 0.0 ? -1.0 : 1.0;
        *value2 = 0.0;
        return true;
    }
    if (!is_round(ea) || !is_round(eb)) return false;
    const glm::dvec2 ca = s.at(centre_id(*ea)), cb = s.at(centre_id(*eb));
    const double r0 = radius_of(s, *ea), r1 = radius_of(s, *eb);
    bool external = true;
    bool decided = false;
    if (ea->kind == EntityKind::Arc && eb->kind == EntityKind::Arc) {
        // Arcs that share an end: which side of it the centres lie on.
        for (uint32_t p : {ea->a, ea->b})
            for (uint32_t q : {eb->a, eb->b})
                if (!decided && p == q) {
                    const glm::dvec2 P = s.at(p);
                    external = glm::dot(P - ca, P - cb) < 0.0;
                    decided = true;
                }
    }
    if (!decided) {
        const double d = glm::length(ca - cb);
        external = std::fabs(d - (r0 + r1)) <= std::fabs(d - std::fabs(r0 - r1));
    }
    *value = external ? 1.0 : -1.0;
    *value2 = external ? 0.0 : (r0 >= r1 ? 1.0 : -1.0);
    return true;
}

bool compile_one(const Sketch& s, const System& sy, const Relation& r, Compiled* out) {
    Compiled c;
    const uint32_t pa = as_point(s, r.a), pb = as_point(s, r.b);
    const Entity* la = as_line(s, r.a);
    const Entity* lb = as_line(s, r.b);
    const Entity* ea = as_entity(s, r.a);
    const Entity* eb = as_entity(s, r.b);
    auto set_line = [&](int at, const Entity* e) {
        c.p[at] = sy.pos(e->a);
        c.p[at + 1] = sy.pos(e->b);
    };
    auto side = [&](double v) { return v < 0.0 ? -1.0 : 1.0; };
    const double flip = r.value < 0.0 ? -1.0 : 1.0; // typed negative: other side

    switch (r.kind) {
        case RelationKind::Coincident: {
            uint32_t point = kNone;
            const Entity* curve = nullptr;
            if (point_on_curve(s, r.a, r.b, &point, &curve)) {
                c.form = Form::OnCircle;
                c.p[0] = sy.pos(point);
                c.p[1] = sy.pos(centre_id(*curve));
                c.s[0] = sy.slot(curve);
            } else if (pa != kNone && pb != kNone) {
                c.form = Form::CoincidentPP; c.rows = 2;
                c.p[0] = sy.pos(pa); c.p[1] = sy.pos(pb);
            } else if (pa != kNone && lb) {
                c.form = Form::CoincidentPL;
                c.p[0] = sy.pos(pa); set_line(1, lb);
            } else if (pb != kNone && la) {
                c.form = Form::CoincidentPL;
                c.p[0] = sy.pos(pb); set_line(1, la);
            } else return false;
            break;
        }
        case RelationKind::Horizontal:
        case RelationKind::Vertical:
            c.form = r.kind == RelationKind::Horizontal ? Form::Horizontal : Form::Vertical;
            if (la && !r.b.valid()) set_line(0, la);
            else if (pa != kNone && pb != kNone) { c.p[0] = sy.pos(pa); c.p[1] = sy.pos(pb); }
            else return false;
            break;
        case RelationKind::Parallel:
        case RelationKind::Perpendicular:
            if (!la || !lb) return false;
            c.form = r.kind == RelationKind::Parallel ? Form::Parallel : Form::Perpendicular;
            set_line(0, la); set_line(2, lb);
            break;
        case RelationKind::Equal: {
            if (la && lb && la->kind == EntityKind::Line && lb->kind == EntityKind::Line) {
                c.form = Form::EqualLL;
                set_line(0, la); set_line(2, lb);
                break;
            }
            if (!ea || !eb) return false;
            const bool radii = is_round(ea) && is_round(eb);
            const bool widths = ea->kind == EntityKind::Slot && eb->kind == EntityKind::Slot;
            if (!radii && !widths) return false;
            c.form = Form::EqualSize;
            c.s[0] = sy.slot(ea);
            c.s[1] = sy.slot(eb);
            break;
        }
        case RelationKind::Distance:
            c.value = std::fabs(r.value);
            if (la && !r.b.valid()) {
                c.form = Form::DistancePP;
                set_line(0, la);
            } else if (pa != kNone && pb != kNone) {
                c.form = Form::DistancePP;
                c.p[0] = sy.pos(pa); c.p[1] = sy.pos(pb);
            } else {
                // point-line, or line-line measured from the first line's start.
                const Entity* line = nullptr;
                uint32_t point = kNone;
                if (pa != kNone && lb) { point = pa; line = lb; }
                else if (pb != kNone && la) { point = pb; line = la; }
                else if (la && lb) { point = la->a; line = lb; }
                else return false;
                c.form = Form::DistancePL;
                c.p[0] = sy.pos(point); set_line(1, line);
                const glm::dvec2 d = s.at(line->b) - s.at(line->a);
                c.sign = side(cross2(d, s.at(point) - s.at(line->a))) * flip;
            }
            break;
        case RelationKind::DistanceX:
        case RelationKind::DistanceY: {
            if (pa == kNone || pb == kNone) return false;
            // A signed coordinate difference: x(b) - x(a) = value. The same
            // row always means the same place, whatever was drawn first.
            c.form = r.kind == RelationKind::DistanceX ? Form::DistanceX : Form::DistanceY;
            c.p[0] = sy.pos(pa); c.p[1] = sy.pos(pb);
            c.value = r.value;
            c.sign = 1.0;
            break;
        }
        case RelationKind::Angle: {
            if (!la || !lb) return false;
            c.form = Form::Angle;
            set_line(0, la); set_line(2, lb);
            c.value = glm::radians(std::fabs(r.value));
            c.sign = side(angle_between(s.at(la->b) - s.at(la->a), s.at(lb->b) - s.at(lb->a))) *
                     flip;
            break;
        }
        case RelationKind::Diameter:
        case RelationKind::Radius: {
            if (!ea || !sized_kind(ea->kind)) return false;
            c.form = Form::SizeLinear;
            c.s[0] = sy.slot(ea);
            const bool dia = r.kind == RelationKind::Diameter;
            // Circle and arc size is the radius; slot size is its full width.
            c.scale = is_round(ea) ? (dia ? 2.0 : 1.0) : (dia ? 1.0 : 0.5);
            c.value = r.value;
            break;
        }
        case RelationKind::Tangent: {
            if (!ea || !eb) return false;
            double value = r.value, value2 = r.value2;
            if (value == 0.0 && !tangent_config(s, r.a, r.b, &value, &value2)) return false;
            if ((line_like(ea) && is_round(eb)) || (is_round(ea) && line_like(eb))) {
                const Entity* line = line_like(ea) ? ea : eb;
                const Entity* curve = line == ea ? eb : ea;
                c.sign = side(value);
                const uint32_t at = line->kind == EntityKind::Line && curve->kind == EntityKind::Arc
                                        ? shared_end(sy, *line, *curve)
                                        : kNone;
                set_line(0, line);
                c.p[2] = sy.pos(centre_id(*curve));
                if (at != kNone) {
                    c.form = Form::TangentLCAt;
                    c.p[3] = sy.pos(at);
                } else {
                    c.form = Form::TangentLC;
                    c.s[0] = sy.slot(curve);
                }
            } else if (is_round(ea) && is_round(eb)) {
                c.sign = side(value);
                const uint32_t at = ea->kind == EntityKind::Arc && eb->kind == EntityKind::Arc
                                        ? shared_end(sy, *ea, *eb)
                                        : kNone;
                c.p[0] = sy.pos(centre_id(*ea));
                c.p[1] = sy.pos(centre_id(*eb));
                if (at != kNone) {
                    c.form = Form::TangentCCAt;
                    c.p[2] = sy.pos(at);
                } else {
                    c.form = Form::TangentCC;
                    c.s[0] = sy.slot(ea);
                    c.s[1] = sy.slot(eb);
                    c.value2 = value2 < 0.0 ? -1.0 : 1.0;
                    if (value2 == 0.0)
                        c.value2 = radius_of(s, *ea) >= radius_of(s, *eb) ? 1.0 : -1.0;
                }
            } else return false;
            break;
        }
        case RelationKind::Concentric: {
            const Entity* ra = as_round(s, r.a);
            const Entity* rb = as_round(s, r.b);
            if (!ra || !rb) return false;
            c.form = Form::CoincidentPP; c.rows = 2;
            c.p[0] = sy.pos(centre_id(*ra));
            c.p[1] = sy.pos(centre_id(*rb));
            break;
        }
        case RelationKind::Midpoint: {
            if (pa == kNone || !has_midpoint(eb)) return false;
            c.rows = 2;
            c.p[0] = sy.pos(pa);
            if (line_like(eb)) {
                c.form = Form::MidpointLine;
                c.p[1] = sy.pos(eb->a);
                c.p[2] = sy.pos(eb->b);
            } else {
                c.form = Form::MidpointArc;
                c.p[1] = sy.pos(eb->c);
                c.p[2] = sy.pos(eb->a);
                c.p[3] = sy.pos(eb->b);
                c.s[0] = sy.slot(eb);
            }
            break;
        }
        case RelationKind::Symmetric: {
            const Entity* lc = as_line(s, r.c);
            if (pa == kNone || pb == kNone || !lc) return false;
            c.form = Form::Symmetric; c.rows = 2;
            c.p[0] = sy.pos(pa); c.p[1] = sy.pos(pb); set_line(2, lc);
            break;
        }
        case RelationKind::Fix:
            if (!plain_point(s, r.a)) return false;
            c.form = Form::Fix; c.rows = 2;
            c.p[0] = sy.pos(r.a.id);
            c.value = r.value;
            c.value2 = r.value2;
            break;
        case RelationKind::Collinear:
            if (!la || !lb) return false;
            c.form = Form::Collinear; c.rows = 2;
            set_line(0, la); set_line(2, lb);
            break;
    }
    // Every point a form reads must resolve; an unresolved one would silently
    // read as the origin. The same for sizes.
    int need = 0, sizes = 0;
    switch (c.form) {
        case Form::CoincidentPP: case Form::Horizontal: case Form::Vertical:
        case Form::DistancePP: case Form::DistanceX: case Form::DistanceY: need = 2; break;
        case Form::OnCircle: case Form::ArcRim: need = 2; sizes = 1; break;
        case Form::TangentCC: need = 2; sizes = 2; break;
        case Form::CoincidentPL: case Form::DistancePL: case Form::TangentCCAt:
        case Form::MidpointLine: need = 3; break;
        case Form::TangentLC: need = 3; sizes = 1; break;
        case Form::Parallel: case Form::Perpendicular: case Form::EqualLL: case Form::Angle:
        case Form::TangentLCAt: case Form::Symmetric: case Form::Collinear: need = 4; break;
        case Form::MidpointArc: need = 4; sizes = 1; break;
        case Form::Fix: need = 1; break;
        case Form::EqualSize: sizes = 2; break;
        case Form::SizeLinear: sizes = 1; break;
    }
    for (int k = 0; k < need; ++k)
        if (c.p[k] < 0) return false;
    for (int k = 0; k < sizes; ++k)
        if (c.s[k] < 0) return false;
    *out = c;
    return true;
}

System compile(const Sketch& s) {
    System sy;
    sy.sk = &s;
    uint32_t max_point = 0, max_entity = 0;
    for (const Point& p : s.points) max_point = std::max(max_point, p.id);
    for (const Entity& e : s.entities) max_entity = std::max(max_entity, e.id);
    sy.point_pos.assign(max_point + 1, -1);
    sy.entity_pos.assign(max_entity + 1, -1);
    for (size_t i = 0; i < s.points.size(); ++i) sy.point_pos[s.points[i].id] = (int)i;
    sy.n_points = (int)s.points.size();
    sy.size_slot.assign(s.entities.size(), -1);
    for (size_t i = 0; i < s.entities.size(); ++i) {
        sy.entity_pos[s.entities[i].id] = (int)i;
        if (sized_kind(s.entities[i].kind)) sy.size_slot[i] = sy.n_sizes++;
    }
    // Coincident groups of plain points, for "these two share an end".
    sy.joint.resize(s.points.size());
    std::iota(sy.joint.begin(), sy.joint.end(), 0);
    auto find = [&](int i) {
        while (sy.joint[(size_t)i] != i) i = sy.joint[(size_t)i] = sy.joint[(size_t)sy.joint[(size_t)i]];
        return i;
    };
    for (const Relation& r : s.relations) {
        if (r.kind != RelationKind::Coincident || r.a.type != Ref::Type::Point ||
            r.b.type != Ref::Type::Point)
            continue;
        const int a = sy.pos(r.a.id), b = sy.pos(r.b.id);
        if (a >= 0 && b >= 0) sy.joint[(size_t)find(b)] = find(a);
    }
    for (size_t i = 0; i < sy.joint.size(); ++i) sy.joint[i] = find((int)i);

    sy.rel.reserve(s.relations.size() + 2 * s.entities.size());
    // An arc's ends stay on its circle: |a - c| = |b - c| = radius.
    for (size_t i = 0; i < s.entities.size(); ++i) {
        const Entity& e = s.entities[i];
        if (e.kind != EntityKind::Arc) continue;
        for (uint32_t end : {e.a, e.b}) {
            Compiled c;
            c.form = Form::ArcRim;
            c.p[0] = sy.pos(e.c);
            c.p[1] = sy.pos(end);
            c.s[0] = sy.size_slot[i];
            if (c.p[0] >= 0 && c.p[1] >= 0 && c.s[0] >= 0) sy.rel.push_back(c);
        }
    }
    for (const Relation& r : s.relations) {
        Compiled c;
        if (compile_one(s, sy, r, &c)) {
            sy.rel.push_back(c);
            ++sy.relations_compiled;
        }
    }
    return sy;
}

std::vector<double> pack(const Sketch& s, const System& sy) {
    std::vector<double> x((size_t)sy.unknowns(), 0.0);
    for (int i = 1; i < sy.n_points; ++i) {
        x[2 * (i - 1)] = s.points[i].p.x;
        x[2 * (i - 1) + 1] = s.points[i].p.y;
    }
    for (size_t i = 0; i < s.entities.size(); ++i)
        if (sy.size_slot[i] >= 0)
            x[2 * (sy.n_points - 1) + sy.size_slot[i]] = s.entities[i].size;
    return x;
}

void unpack(Sketch* s, const System& sy, const std::vector<double>& x) {
    for (int i = 1; i < sy.n_points; ++i)
        s->points[i].p = {x[2 * (i - 1)], x[2 * (i - 1) + 1]};
    for (size_t i = 0; i < s->entities.size(); ++i)
        if (sy.size_slot[i] >= 0)
            s->entities[i].size = x[2 * (sy.n_points - 1) + sy.size_slot[i]];
}

int equation_count(const System& sy) {
    int m = 0;
    for (const Compiled& c : sy.rel) m += c.rows;
    return m;
}

void eval(const System& sy, const std::vector<double>& x, std::vector<double>* r) {
    r->assign((size_t)equation_count(sy), 0.0);
    int row = 0;
    for (const Compiled& c : sy.rel) row += form_residual(sy, c, x.data(), r->data() + row);
}

// The unknowns one compiled entry reads, each once. Returns the count (<= 10).
int block_deps(const System& sy, const Compiled& c, int* out) {
    int nd = 0;
    auto add = [&](int j) {
        for (int q = 0; q < nd; ++q)
            if (out[q] == j) return;
        out[nd++] = j;
    };
    for (int k = 0; k < 4; ++k)
        if (c.p[k] > 0) {
            add(2 * (c.p[k] - 1));
            add(2 * (c.p[k] - 1) + 1);
        }
    for (int k = 0; k < 2; ++k)
        if (c.s[k] >= 0) add(2 * (sy.n_points - 1) + c.s[k]);
    return nd;
}

// Dense Jacobian by central differences, touching only the unknowns each
// relation depends on (rank analysis).
void jacobian(const System& sy, std::vector<double>& x, double h,
              std::vector<double>* J, int m, int n) {
    J->assign((size_t)m * n, 0.0);
    int row = 0;
    double lo[2], hi[2];
    int deps[10];
    for (const Compiled& c : sy.rel) {
        const int nd = block_deps(sy, c, deps);
        for (int d = 0; d < nd; ++d) {
            const int j = deps[d];
            const double keep = x[j];
            x[j] = keep + h;
            form_residual(sy, c, x.data(), hi);
            x[j] = keep - h;
            form_residual(sy, c, x.data(), lo);
            x[j] = keep;
            for (int k = 0; k < c.rows; ++k)
                (*J)[(size_t)(row + k) * n + j] = (hi[k] - lo[k]) / (2.0 * h);
        }
        row += c.rows;
    }
}

// The lower triangle of a symmetric positive definite matrix stored row by
// row inside its envelope (profile), the rows renumbered by reverse
// Cuthill-McKee so the envelope stays narrow. A sketch's normal matrix
// J W J^T couples only relations that share an unknown, so a chain or a grid
// of relations factors in about rows x bandwidth^2 instead of rows^3. A
// Cholesky factor never fills outside the envelope.
struct Envelope {
    int m = 0;
    std::vector<int> order; // new row -> old row
    std::vector<int> place; // old row -> new row
    std::vector<int> first; // new row -> first stored column (new numbering)
    std::vector<int> start; // new row -> offset of its first stored entry (m + 1)

    size_t size() const { return (size_t)start[(size_t)m]; }
    size_t index(int i, int k) const { return (size_t)(start[(size_t)i] + (k - first[(size_t)i])); }

    // `adj[i]`: the rows that share an unknown with row i (old numbering).
    void build(int rows, const std::vector<std::vector<int>>& adj) {
        m = rows;
        order.clear();
        order.reserve((size_t)m);
        std::vector<char> seen((size_t)m, 0);
        auto by_degree = [&](int a, int b) {
            return adj[(size_t)a].size() != adj[(size_t)b].size() ? adj[(size_t)a].size() < adj[(size_t)b].size()
                                                                   : a < b;
        };
        std::vector<int> seeds((size_t)m);
        std::iota(seeds.begin(), seeds.end(), 0);
        std::sort(seeds.begin(), seeds.end(), by_degree);
        std::vector<int> next;
        for (int s : seeds) {
            if (seen[(size_t)s]) continue;
            size_t head = order.size();
            order.push_back(s);
            seen[(size_t)s] = 1;
            while (head < order.size()) {
                const int v = order[head++];
                next.clear();
                for (int u : adj[(size_t)v])
                    if (!seen[(size_t)u]) {
                        seen[(size_t)u] = 1;
                        next.push_back(u);
                    }
                std::sort(next.begin(), next.end(), by_degree);
                order.insert(order.end(), next.begin(), next.end());
            }
        }
        std::reverse(order.begin(), order.end());
        place.assign((size_t)m, 0);
        for (int i = 0; i < m; ++i) place[(size_t)order[(size_t)i]] = i;
        first.assign((size_t)m, 0);
        start.assign((size_t)m + 1, 0);
        for (int i = 0; i < m; ++i) {
            int f = i;
            for (int u : adj[(size_t)order[(size_t)i]]) f = std::min(f, place[(size_t)u]);
            first[(size_t)i] = f;
            start[(size_t)i + 1] = start[(size_t)i] + (i - f + 1);
        }
    }

    // In place: the lower Cholesky factor of the stored matrix.
    bool factor(std::vector<double>& a) const {
        for (int i = 0; i < m; ++i) {
            const int fi = first[(size_t)i];
            double* Li = a.data() + start[(size_t)i]; // Li[k - fi], k in [fi, i]
            for (int j = fi; j <= i; ++j) {
                const int fj = first[(size_t)j];
                const double* Lj = a.data() + start[(size_t)j];
                double s = Li[j - fi];
                for (int k = std::max(fi, fj); k < j; ++k) s -= Li[k - fi] * Lj[k - fj];
                if (j < i) {
                    Li[j - fi] = s / Lj[j - fj];
                } else {
                    if (!(s > 0.0) || !std::isfinite(s)) return false;
                    Li[i - fi] = std::sqrt(s);
                }
            }
        }
        return true;
    }

    // Solve L L^T x = b with the factor; b (old row numbering) becomes x.
    void solve(const std::vector<double>& L, std::vector<double>& b) const {
        std::vector<double> y((size_t)m);
        for (int i = 0; i < m; ++i) y[(size_t)i] = b[(size_t)order[(size_t)i]];
        for (int i = 0; i < m; ++i) {
            const int fi = first[(size_t)i];
            const double* Li = L.data() + start[(size_t)i];
            double s = y[(size_t)i];
            for (int k = fi; k < i; ++k) s -= Li[k - fi] * y[(size_t)k];
            y[(size_t)i] = s / Li[i - fi];
        }
        for (int i = m - 1; i >= 0; --i) {
            const int fi = first[(size_t)i];
            const double* Li = L.data() + start[(size_t)i];
            const double xi = y[(size_t)i] / Li[i - fi];
            y[(size_t)i] = xi;
            for (int k = fi; k < i; ++k) y[(size_t)k] -= Li[k - fi] * xi;
        }
        for (int i = 0; i < m; ++i) b[(size_t)order[(size_t)i]] = y[(size_t)i];
    }
};

// Numerical rank by Gaussian elimination with complete pivoting.
int matrix_rank(std::vector<double> J, int m, int n) {
    if (m == 0 || n == 0) return 0;
    double biggest = 0.0;
    for (double v : J) biggest = std::max(biggest, std::fabs(v));
    const double tol = std::max(biggest, 1.0) * 1e-7;
    std::vector<int> col(n);
    std::iota(col.begin(), col.end(), 0);
    int rank = 0;
    for (int k = 0; k < std::min(m, n); ++k) {
        int pr = -1, pc = -1;
        double best = tol;
        for (int i = k; i < m; ++i)
            for (int j = k; j < n; ++j) {
                const double v = std::fabs(J[(size_t)i * n + j]);
                if (v > best) { best = v; pr = i; pc = j; }
            }
        if (pr < 0) break;
        if (pr != k)
            for (int j = 0; j < n; ++j) std::swap(J[(size_t)pr * n + j], J[(size_t)k * n + j]);
        if (pc != k)
            for (int i = 0; i < m; ++i) std::swap(J[(size_t)i * n + pc], J[(size_t)i * n + k]);
        const double piv = J[(size_t)k * n + k];
        for (int i = k + 1; i < m; ++i) {
            const double f = J[(size_t)i * n + k] / piv;
            if (f == 0.0) continue;
            for (int j = k; j < n; ++j) J[(size_t)i * n + j] -= f * J[(size_t)k * n + j];
        }
        ++rank;
    }
    return rank;
}

double max_abs(const std::vector<double>& v) {
    double m = 0.0;
    for (double x : v) m = std::max(m, std::fabs(x));
    return m;
}

double norm2(const std::vector<double>& v) {
    double s = 0.0;
    for (double x : v) s += x * x;
    return s;
}

struct Step {
    bool converged = false;
    int iterations = 0;
    double residual = 0.0;
};

// Damped Gauss-Newton on the compiled entries `blocks`, starting from x.
// Each step is the smallest change of the unknowns in the metric
// sum(dx_j^2 / w_j) that zeroes the linearised residuals,
// dx = W J^T (J W J^T + lambda I)^-1 (-r), damped Levenberg-Marquardt style
// until it reduces them. w == nullptr weighs every unknown 1 (a plain
// solve); a drag gives the grabbed unknowns a tiny weight so they keep their
// targets whenever the relations allow. The Jacobian is sparse (each row
// reads at most ten unknowns), so J W J^T is assembled column by column into
// an envelope and factored there.
Step newton(const System& sy, const std::vector<int>& blocks, std::vector<double>& x,
            const std::vector<double>* w, double tol, double h, int max_it) {
    Step out;
    const int n = sy.unknowns();
    const size_t nb = blocks.size();
    std::vector<int> first(nb), dep_ptr(nb + 1, 0), deps, ent_base(nb + 1, 0);
    deps.reserve(nb * 6);
    int m = 0;
    int local[10];
    for (size_t b = 0; b < nb; ++b) {
        const Compiled& c = sy.rel[(size_t)blocks[b]];
        first[b] = m;
        m += c.rows;
        const int nd = block_deps(sy, c, local);
        deps.insert(deps.end(), local, local + nd);
        dep_ptr[b + 1] = (int)deps.size();
        ent_base[b + 1] = ent_base[b] + c.rows * nd;
    }
    const int ne = ent_base[nb];
    std::vector<int> ent_row((size_t)ne), ent_col((size_t)ne);
    std::vector<double> val((size_t)ne, 0.0);
    std::vector<int> col_ptr((size_t)n + 1, 0), col_ent((size_t)ne);
    for (size_t b = 0; b < nb; ++b) {
        const int nd = dep_ptr[b + 1] - dep_ptr[b];
        const int rows = sy.rel[(size_t)blocks[b]].rows;
        for (int k = 0; k < rows; ++k)
            for (int d = 0; d < nd; ++d) {
                const int e = ent_base[b] + k * nd + d;
                ent_row[(size_t)e] = first[b] + k;
                ent_col[(size_t)e] = deps[(size_t)(dep_ptr[b] + d)];
                ++col_ptr[(size_t)ent_col[(size_t)e] + 1];
            }
    }
    for (int j = 0; j < n; ++j) col_ptr[(size_t)j + 1] += col_ptr[(size_t)j];
    {
        std::vector<int> fill(col_ptr.begin(), col_ptr.end() - 1);
        for (int e = 0; e < ne; ++e) col_ent[(size_t)fill[(size_t)ent_col[(size_t)e]]++] = e;
    }
    std::vector<int> cols; // columns any active row reads
    for (int j = 0; j < n; ++j)
        if (col_ptr[(size_t)j + 1] > col_ptr[(size_t)j]) cols.push_back(j);
    // Rows that share an unknown are coupled in J W J^T.
    Envelope env;
    {
        std::vector<std::vector<int>> adj((size_t)m);
        std::vector<int> mark((size_t)m, -1);
        for (size_t b = 0; b < nb; ++b) {
            const int nd = dep_ptr[b + 1] - dep_ptr[b];
            for (int k = 0; k < sy.rel[(size_t)blocks[b]].rows; ++k) {
                const int row = first[b] + k;
                mark[(size_t)row] = row;
                for (int d = 0; d < nd; ++d) {
                    const int j = deps[(size_t)(dep_ptr[b] + d)];
                    for (int p = col_ptr[(size_t)j]; p < col_ptr[(size_t)j + 1]; ++p) {
                        const int other = ent_row[(size_t)col_ent[(size_t)p]];
                        if (mark[(size_t)other] == row) continue;
                        mark[(size_t)other] = row;
                        adj[(size_t)row].push_back(other);
                    }
                }
            }
        }
        env.build(m, adj);
    }

    auto evaluate = [&](const std::vector<double>& xx, std::vector<double>* r) {
        r->assign((size_t)m, 0.0);
        for (size_t b = 0; b < nb; ++b)
            form_residual(sy, sy.rel[(size_t)blocks[b]], xx.data(), r->data() + first[b]);
    };
    auto weight = [&](int j) { return w ? (*w)[(size_t)j] : 1.0; };

    std::vector<double> r, rn, xn, A, M, y;
    evaluate(x, &r);
    double lambda = 1e-12;
    bool converged = max_abs(r) <= tol;
    int it = 0;
    for (; it < max_it && !converged && m > 0; ++it) {
        // Jacobian values by central differences.
        double lo[2], hi[2];
        for (size_t b = 0; b < nb; ++b) {
            const Compiled& c = sy.rel[(size_t)blocks[b]];
            const int nd = dep_ptr[b + 1] - dep_ptr[b];
            for (int d = 0; d < nd; ++d) {
                const int j = deps[(size_t)(dep_ptr[b] + d)];
                const double keep = x[(size_t)j];
                x[(size_t)j] = keep + h;
                form_residual(sy, c, x.data(), hi);
                x[(size_t)j] = keep - h;
                form_residual(sy, c, x.data(), lo);
                x[(size_t)j] = keep;
                for (int k = 0; k < c.rows; ++k)
                    val[(size_t)(ent_base[b] + k * nd + d)] = (hi[k] - lo[k]) / (2.0 * h);
            }
        }
        // A = J W J^T, lower triangle, in the envelope.
        A.assign(env.size(), 0.0);
        for (int j : cols) {
            const double wj = weight(j);
            for (int p = col_ptr[(size_t)j]; p < col_ptr[(size_t)j + 1]; ++p) {
                const int e1 = col_ent[(size_t)p];
                const int r1 = env.place[(size_t)ent_row[(size_t)e1]];
                const double v1 = val[(size_t)e1] * wj;
                for (int q = col_ptr[(size_t)j]; q <= p; ++q) {
                    const int e2 = col_ent[(size_t)q];
                    const int r2 = env.place[(size_t)ent_row[(size_t)e2]];
                    A[env.index(std::max(r1, r2), std::min(r1, r2))] += v1 * val[(size_t)e2];
                }
            }
        }
        double diag = 0.0;
        for (int i = 0; i < m; ++i) diag = std::max(diag, A[env.index(i, i)]);
        diag = std::max(diag, 1e-12);
        bool accepted = false;
        for (int attempt = 0; attempt < 16 && !accepted; ++attempt) {
            M = A;
            for (int i = 0; i < m; ++i) M[env.index(i, i)] += lambda * diag;
            if (!env.factor(M)) {
                lambda = std::max(lambda * 100.0, 1e-9);
                continue;
            }
            y.assign((size_t)m, 0.0);
            for (int i = 0; i < m; ++i) y[(size_t)i] = -r[(size_t)i];
            env.solve(M, y);
            xn = x;
            bool finite = true;
            for (int j : cols) {
                double dx = 0.0;
                for (int p = col_ptr[(size_t)j]; p < col_ptr[(size_t)j + 1]; ++p) {
                    const int e = col_ent[(size_t)p];
                    dx += val[(size_t)e] * y[(size_t)ent_row[(size_t)e]];
                }
                xn[(size_t)j] = x[(size_t)j] + weight(j) * dx;
                finite &= std::isfinite(xn[(size_t)j]);
            }
            if (!finite) {
                lambda = std::max(lambda * 100.0, 1e-9);
                continue;
            }
            evaluate(xn, &rn);
            if (max_abs(rn) <= tol || norm2(rn) < norm2(r) * (1.0 - 1e-6)) {
                x.swap(xn);
                r.swap(rn);
                lambda = std::max(lambda * 0.1, 1e-14);
                accepted = true;
            } else {
                lambda = std::max(lambda * 10.0, 1e-9);
            }
        }
        converged = max_abs(r) <= tol;
        if (!accepted) break;
    }
    out.converged = converged;
    out.iterations = it;
    out.residual = max_abs(r);
    return out;
}

std::string trim_number(double v) {
    if (std::fabs(v) < 5e-5) v = 0.0;
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.4f", v);
    std::string s = buf;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool same_refs(const Relation& x, RelationKind kind, Ref a, Ref b, Ref c = Ref::none()) {
    return x.kind == kind && x.c == c && ((x.a == a && x.b == b) || (x.a == b && x.b == a));
}

bool has_relation(const Sketch& s, const Relation& r) {
    for (const Relation& x : s.relations)
        if (same_refs(x, r.kind, r.a, r.b, r.c)) return true;
    return false;
}

bool sized_already(const Sketch& s, Ref a) {
    for (const Relation& x : s.relations)
        if ((x.kind == RelationKind::Diameter || x.kind == RelationKind::Radius) && x.a == a)
            return true;
    return false;
}

// Dimensions measured, a tangent's configuration and a fix's position taken
// from the current geometry.
void fill_values(const Sketch& s, Relation* r) {
    if (is_dimension(r->kind)) {
        r->value = s.measure(r->kind, r->a, r->b);
    } else if (r->kind == RelationKind::Tangent) {
        tangent_config(s, r->a, r->b, &r->value, &r->value2);
    } else if (r->kind == RelationKind::Fix && r->a.type == Ref::Type::Point) {
        const glm::dvec2 p = s.at(r->a.id);
        r->value = p.x;
        r->value2 = p.y;
    }
}

// The order the kinds expect: a point before a line for coincident and
// distance, the point before the curve for a midpoint, the line before the
// curve for a tangent.
void normalize_order(const Sketch& s, Relation* r, bool point_first) {
    const Entity* ea = as_entity(s, r->a);
    const Entity* eb = as_entity(s, r->b);
    switch (r->kind) {
        case RelationKind::Coincident:
        case RelationKind::Distance:
            if (point_first && r->a.type == Ref::Type::Entity && r->b.type == Ref::Type::Point)
                std::swap(r->a, r->b);
            break;
        case RelationKind::Midpoint:
            if (has_midpoint(ea) && !has_midpoint(eb) && as_point(s, r->b) != kNone)
                std::swap(r->a, r->b);
            break;
        case RelationKind::Tangent:
            if (is_round(ea) && line_like(eb)) std::swap(r->a, r->b);
            break;
        default:
            break;
    }
}

// After entity `id` became a shorter piece of the same carrier (a line) or
// circle (an arc or circle), does relation r still say the same thing?
// `start_moved`: its start point is a different point now.
bool holds_after_cut(const Sketch& s, const Relation& r, uint32_t id, bool start_moved) {
    const Ref me = Ref::entity(id);
    if (!(r.a == me || r.b == me || r.c == me)) return true;
    const Entity* e = s.entity(id);
    switch (r.kind) {
        case RelationKind::Distance:
            if (r.a == me && !r.b.valid()) return false;                    // its length
            if (r.a == me && as_line(s, r.b) && start_moved) return false;  // from its start
            return true;
        case RelationKind::Equal:
            return !(e && e->kind == EntityKind::Line); // a length; radii still hold
        case RelationKind::Midpoint:
            return !(r.b == me); // its middle moved (as a centre, `a`, it holds)
        default:
            return true;
    }
}

bool point_used(const Sketch& s, uint32_t pid) {
    for (const Entity& e : s.entities)
        if (uses_point(e, pid)) return true;
    return false;
}

// Remove a point and every relation that names it.
void drop_point(Sketch* s, uint32_t pid) {
    if (pid == kOrigin || pid == kNone) return;
    const Ref me = Ref::point(pid);
    s->relations.erase(std::remove_if(s->relations.begin(), s->relations.end(),
                                      [&](const Relation& r) {
                                          return r.a == me || r.b == me || r.c == me;
                                      }),
                       s->relations.end());
    s->points.erase(std::remove_if(s->points.begin(), s->points.end(),
                                   [&](const Point& p) { return p.id == pid; }),
                    s->points.end());
}

// ---------------------------------------------------------------------------
// Cubic B-splines (Sketch::spline_bspline documents the definition).
// ---------------------------------------------------------------------------
struct Curve3 {
    std::vector<double> U;        // flat knots, P.size() + 4 of them
    std::vector<glm::dvec2> P;    // poles; a closed curve repeats its first three at the end
    std::vector<double> breaks;   // the fit parameters (closed: t0..tm)
    bool closed = false;
    double t0() const { return breaks.front(); }
    double t1() const { return breaks.back(); }
};

int find_span(const Curve3& c, double t) {
    const int np = (int)c.P.size();
    if (t >= c.U[(size_t)np]) return np - 1;
    if (t <= c.U[3]) return 3;
    int lo = 3, hi = np; // U[lo] <= t < U[hi]
    while (hi - lo > 1) {
        const int mid = (lo + hi) / 2;
        if (t < c.U[(size_t)mid]) hi = mid;
        else lo = mid;
    }
    return lo;
}

// Values and derivatives (up to nd <= 2) of the four cubic basis functions
// that are non-zero on span s (The NURBS Book, A2.3). N[k][j] multiplies
// pole s - 3 + j.
void basis_ders(const std::vector<double>& U, int s, double t, int nd, double N[3][4]) {
    constexpr int p = 3;
    double ndu[p + 1][p + 1], left[p + 1], right[p + 1];
    ndu[0][0] = 1.0;
    for (int j = 1; j <= p; ++j) {
        left[j] = t - U[(size_t)(s + 1 - j)];
        right[j] = U[(size_t)(s + j)] - t;
        double saved = 0.0;
        for (int r = 0; r < j; ++r) {
            ndu[j][r] = right[r + 1] + left[j - r];
            const double temp = ndu[r][j - 1] / ndu[j][r];
            ndu[r][j] = saved + right[r + 1] * temp;
            saved = left[j - r] * temp;
        }
        ndu[j][j] = saved;
    }
    for (int j = 0; j <= p; ++j) N[0][j] = ndu[j][p];
    for (int k = 1; k <= 2; ++k)
        for (int j = 0; j <= p; ++j) N[k][j] = 0.0;
    if (nd <= 0) return;
    double a[2][p + 1];
    for (int r = 0; r <= p; ++r) {
        int s1 = 0, s2 = 1;
        a[0][0] = 1.0;
        for (int k = 1; k <= nd; ++k) {
            double d = 0.0;
            const int rk = r - k, pk = p - k;
            if (r >= k) {
                a[s2][0] = a[s1][0] / ndu[pk + 1][rk];
                d = a[s2][0] * ndu[rk][pk];
            }
            const int j1 = rk >= -1 ? 1 : -rk;
            const int j2 = r - 1 <= pk ? k - 1 : p - r;
            for (int j = j1; j <= j2; ++j) {
                a[s2][j] = (a[s1][j] - a[s1][j - 1]) / ndu[pk + 1][rk + j];
                d += a[s2][j] * ndu[rk + j][pk];
            }
            if (r <= pk) {
                a[s2][k] = -a[s1][k - 1] / ndu[pk + 1][r];
                d += a[s2][k] * ndu[r][pk];
            }
            N[k][r] = d;
            std::swap(s1, s2);
        }
    }
    double fac = p;
    for (int k = 1; k <= nd; ++k) {
        for (int j = 0; j <= p; ++j) N[k][j] *= fac;
        fac *= (double)(p - k);
    }
}

glm::dvec2 curve_at(const Curve3& c, double t, glm::dvec2* d1 = nullptr,
                    glm::dvec2* d2 = nullptr) {
    const int s = find_span(c, t);
    double N[3][4];
    const int nd = d2 ? 2 : d1 ? 1 : 0;
    basis_ders(c.U, s, t, nd, N);
    glm::dvec2 p(0.0), q(0.0), w(0.0);
    for (int j = 0; j <= 3; ++j) {
        const glm::dvec2& P = c.P[(size_t)(s - 3 + j)];
        p += N[0][j] * P;
        q += N[1][j] * P;
        w += N[2][j] * P;
    }
    if (d1) *d1 = q;
    if (d2) *d2 = w;
    return p;
}

// Dense Gaussian elimination with partial pivoting, two right-hand sides.
bool solve_dense(std::vector<double>& M, std::vector<glm::dvec2>& rhs, int k) {
    for (int col = 0; col < k; ++col) {
        int piv = col;
        double best = std::fabs(M[(size_t)col * k + col]);
        for (int r = col + 1; r < k; ++r)
            if (std::fabs(M[(size_t)r * k + col]) > best) {
                best = std::fabs(M[(size_t)r * k + col]);
                piv = r;
            }
        if (!(best > 1e-300)) return false;
        if (piv != col) {
            for (int q = 0; q < k; ++q) std::swap(M[(size_t)piv * k + q], M[(size_t)col * k + q]);
            std::swap(rhs[(size_t)piv], rhs[(size_t)col]);
        }
        for (int r = col + 1; r < k; ++r) {
            const double f = M[(size_t)r * k + col] / M[(size_t)col * k + col];
            if (f == 0.0) continue;
            for (int q = col; q < k; ++q) M[(size_t)r * k + q] -= f * M[(size_t)col * k + q];
            rhs[(size_t)r] -= f * rhs[(size_t)col];
        }
    }
    for (int r = k - 1; r >= 0; --r) {
        glm::dvec2 v = rhs[(size_t)r];
        for (int q = r + 1; q < k; ++q) v -= M[(size_t)r * k + q] * rhs[(size_t)q];
        rhs[(size_t)r] = v / M[(size_t)r * k + r];
    }
    for (const glm::dvec2& v : rhs)
        if (!finite2(v)) return false;
    return true;
}

// The interpolating cubic of a spline entity. Optionally its OpenCASCADE
// form (poles, distinct knots, multiplicities).
bool build_spline(const Sketch& s, const Entity& e, Curve3* out,
                  std::vector<glm::dvec2>* poles = nullptr, std::vector<double>* knots = nullptr,
                  std::vector<int>* mults = nullptr) {
    if (e.kind != EntityKind::Spline || e.pts.size() < 2) return false;
    const bool closed = closed_spline(e);
    std::vector<glm::dvec2> Q;
    for (size_t i = 0; i + (closed ? 1 : 0) < e.pts.size(); ++i) {
        if (!s.point(e.pts[i])) return false;
        Q.push_back(s.at(e.pts[i]));
    }
    const int n = (int)Q.size();
    if (closed ? n < 3 : n < 2) return false;
    double big = 1.0;
    for (const glm::dvec2& q : Q) big = std::max({big, std::fabs(q.x), std::fabs(q.y)});
    const double eps = 1e-12 * big;
    std::vector<double> t((size_t)n + (closed ? 1 : 0), 0.0);
    for (int i = 1; i < n; ++i) {
        const double chord = glm::length(Q[(size_t)i] - Q[(size_t)i - 1]);
        if (!(chord > eps)) return false;
        t[(size_t)i] = t[(size_t)i - 1] + chord;
    }
    Curve3 c;
    c.closed = closed;
    if (!closed) {
        const int np = n + 2;
        c.U.assign(4, t.front());
        for (int i = 1; i + 1 < n; ++i) c.U.push_back(t[(size_t)i]);
        for (int k = 0; k < 4; ++k) c.U.push_back(t.back());
        c.P.assign((size_t)np, glm::dvec2(0.0));
        c.breaks = t;
        std::vector<double> M((size_t)np * np, 0.0);
        std::vector<glm::dvec2> rhs((size_t)np, glm::dvec2(0.0));
        double N[3][4];
        for (int k = 0; k < n; ++k) {
            const int sp = find_span(c, t[(size_t)k]);
            basis_ders(c.U, sp, t[(size_t)k], 0, N);
            for (int j = 0; j <= 3; ++j) M[(size_t)k * np + (size_t)(sp - 3 + j)] = N[0][j];
            rhs[(size_t)k] = Q[(size_t)k];
        }
        // Natural ends: no curvature at either end.
        for (int end = 0; end < 2; ++end) {
            const double tk = end ? t.back() : t.front();
            const int sp = find_span(c, tk);
            basis_ders(c.U, sp, tk, 2, N);
            for (int j = 0; j <= 3; ++j) M[(size_t)(n + end) * np + (size_t)(sp - 3 + j)] = N[2][j];
        }
        if (!solve_dense(M, rhs, np)) return false;
        c.P = rhs;
        c.P.front() = Q.front(); // exactly, so the curve ends on its end points
        c.P.back() = Q.back();
        if (poles) *poles = c.P;
        if (knots) *knots = t;
        if (mults) {
            mults->assign((size_t)n, 1);
            mults->front() = 4;
            mults->back() = 4;
        }
    } else {
        const int m = n;
        const double closing = glm::length(Q.front() - Q.back());
        if (!(closing > eps)) return false;
        t[(size_t)m] = t[(size_t)m - 1] + closing;
        const double T = t[(size_t)m];
        // OpenCASCADE's flat knots of a periodic cubic (BSplCLib::KnotSequence):
        // three knots before t0 and three after tm, continued by the period.
        c.U.resize((size_t)m + 7);
        c.U[0] = t[(size_t)m - 3] - T;
        c.U[1] = t[(size_t)m - 2] - T;
        c.U[2] = t[(size_t)m - 1] - T;
        for (int i = 0; i <= m; ++i) c.U[(size_t)(3 + i)] = t[(size_t)i];
        c.U[(size_t)m + 4] = t[1] + T;
        c.U[(size_t)m + 5] = t[2] + T;
        c.U[(size_t)m + 6] = t[3] + T;
        c.P.assign((size_t)m + 3, glm::dvec2(0.0));
        c.breaks = t;
        std::vector<double> M((size_t)m * m, 0.0);
        std::vector<glm::dvec2> rhs((size_t)m, glm::dvec2(0.0));
        double N[3][4];
        for (int k = 0; k < m; ++k) {
            const int sp = find_span(c, t[(size_t)k]);
            basis_ders(c.U, sp, t[(size_t)k], 0, N);
            for (int j = 0; j <= 3; ++j) M[(size_t)k * m + (size_t)((sp - 3 + j) % m)] += N[0][j];
            rhs[(size_t)k] = Q[(size_t)k];
        }
        if (!solve_dense(M, rhs, m)) return false;
        // Span [t_i, t_i+1) reads poles i..i+3 (cyclically), as OpenCASCADE does.
        for (int i = 0; i < m + 3; ++i) c.P[(size_t)i] = rhs[(size_t)(i % m)];
        if (poles) *poles = rhs;
        if (knots) *knots = t;
        if (mults) mults->assign((size_t)m + 1, 1);
    }
    if (out) *out = std::move(c);
    return true;
}

// Points along a curve, `per_span` segments between fit parameters, with
// their parameters. A closed curve ends where it started (the last point
// repeats the first).
void sample_curve(const Curve3& c, int per_span, std::vector<glm::dvec2>* pts,
                  std::vector<double>* params = nullptr) {
    pts->clear();
    if (params) params->clear();
    for (size_t i = 0; i + 1 < c.breaks.size(); ++i)
        for (int k = 0; k < per_span; ++k) {
            const double t = c.breaks[i] + (c.breaks[i + 1] - c.breaks[i]) * (double)k / per_span;
            pts->push_back(curve_at(c, t));
            if (params) params->push_back(t);
        }
    pts->push_back(curve_at(c, c.t1()));
    if (params) params->push_back(c.t1());
    if (c.closed && !pts->empty()) pts->back() = pts->front();
}

// ---------------------------------------------------------------------------
// Entity curves as pieces (segments, circular arcs, splines) for crossings
// and distances.
// ---------------------------------------------------------------------------
struct Piece {
    enum class Kind : uint8_t { Segment, Arc, Spline };
    Kind kind = Kind::Segment;
    glm::dvec2 p0{0.0}, p1{0.0};          // segment
    glm::dvec2 c{0.0};                    // arc centre
    double r = 0.0, a0 = 0.0, sweep = 0.0; // arc: start angle, counter-clockwise sweep
    int curve = -1;                       // spline: index into Pieces::curves
};

struct Pieces {
    std::vector<Piece> list;
    std::vector<Curve3> curves;
};

Pieces pieces_of(const Sketch& s, const Entity& e) {
    Pieces out;
    auto seg = [&](const glm::dvec2& a, const glm::dvec2& b) {
        Piece p;
        p.kind = Piece::Kind::Segment;
        p.p0 = a;
        p.p1 = b;
        out.list.push_back(p);
    };
    auto arc = [&](const glm::dvec2& c, double r, double a0, double sweep) {
        Piece p;
        p.kind = Piece::Kind::Arc;
        p.c = c;
        p.r = r;
        p.a0 = a0;
        p.sweep = sweep;
        out.list.push_back(p);
    };
    switch (e.kind) {
        case EntityKind::Line:
            seg(s.at(e.a), s.at(e.b));
            break;
        case EntityKind::Circle:
            if (e.size > 0.0) arc(s.at(e.a), e.size, 0.0, kTwoPi);
            break;
        case EntityKind::Arc: {
            const glm::dvec2 c = s.at(e.c), va = s.at(e.a) - c, vb = s.at(e.b) - c;
            const double r = glm::length(va);
            if (r > 0.0) arc(c, r, std::atan2(va.y, va.x), ccw_sweep(va, vb));
            break;
        }
        case EntityKind::Slot: {
            const glm::dvec2 a = s.at(e.a), b = s.at(e.b);
            const double r = 0.5 * e.size;
            if (!(r > 0.0)) break;
            const glm::dvec2 d = b - a;
            const double len = glm::length(d);
            if (len <= 1e-12) {
                arc(a, r, 0.0, kTwoPi);
                break;
            }
            const glm::dvec2 u = d / len, n = perp(u);
            const double base = std::atan2(u.y, u.x);
            seg(a - n * r, b - n * r);
            arc(b, r, base - 0.5 * kPi, kPi);
            seg(b + n * r, a + n * r);
            arc(a, r, base + 0.5 * kPi, kPi);
            break;
        }
        case EntityKind::Spline: {
            Curve3 cv;
            if (build_spline(s, e, &cv)) {
                out.curves.push_back(std::move(cv));
                Piece p;
                p.kind = Piece::Kind::Spline;
                p.curve = 0;
                out.list.push_back(p);
            } else {
                for (size_t i = 0; i + 1 < e.pts.size(); ++i) seg(s.at(e.pts[i]), s.at(e.pts[i + 1]));
            }
            break;
        }
    }
    return out;
}

bool in_sweep(const Piece& p, const glm::dvec2& q, double eps) {
    if (p.sweep >= kTwoPi) return true;
    const double d = wrap_2pi(std::atan2(q.y - p.c.y, q.x - p.c.x) - p.a0);
    const double ae = eps / std::max(p.r, 1e-300);
    return d <= p.sweep + ae || d >= kTwoPi - ae;
}

void push_unique(std::vector<glm::dvec2>* out, const glm::dvec2& p, double eps) {
    for (const glm::dvec2& q : *out)
        if (glm::length(q - p) <= eps) return;
    out->push_back(p);
}

void hit_seg_seg(const Piece& a, const Piece& b, double eps, std::vector<glm::dvec2>* out) {
    const glm::dvec2 d1 = a.p1 - a.p0, d2 = b.p1 - b.p0;
    const double l1 = glm::length(d1), l2 = glm::length(d2);
    if (!(l1 > 0.0) || !(l2 > 0.0)) return;
    const double den = cross2(d1, d2);
    if (std::fabs(den) <= 1e-12 * l1 * l2) {
        // Parallel: only touching ends count.
        auto on = [&](const glm::dvec2& p, const Piece& s, double L) {
            const glm::dvec2 d = s.p1 - s.p0;
            const double t = glm::dot(p - s.p0, d) / (L * L);
            return t >= -eps / L && t <= 1.0 + eps / L && glm::length(p - (s.p0 + t * d)) <= eps;
        };
        for (const glm::dvec2& p : {b.p0, b.p1})
            if (on(p, a, l1)) push_unique(out, p, eps);
        for (const glm::dvec2& p : {a.p0, a.p1})
            if (on(p, b, l2)) push_unique(out, p, eps);
        return;
    }
    const glm::dvec2 w = b.p0 - a.p0;
    const double t = cross2(w, d2) / den, u = cross2(w, d1) / den;
    if (t < -eps / l1 || t > 1.0 + eps / l1 || u < -eps / l2 || u > 1.0 + eps / l2) return;
    push_unique(out, a.p0 + t * d1, eps);
}

void hit_seg_arc(const Piece& s, const Piece& c, double eps, std::vector<glm::dvec2>* out) {
    const glm::dvec2 d = s.p1 - s.p0, f = s.p0 - c.c;
    const double A = glm::dot(d, d);
    if (!(A > 0.0)) return;
    const double L = std::sqrt(A);
    const double B = glm::dot(f, d), C = glm::dot(f, f) - c.r * c.r; // A t^2 + 2 B t + C
    const double disc = B * B - A * C;
    const double tm = -B / A;
    std::vector<double> ts;
    if (disc < 0.0) {
        if (std::fabs(glm::length(f + tm * d) - c.r) <= eps) ts.push_back(tm); // grazing
    } else {
        const double sq = std::sqrt(disc);
        if (sq / L <= eps) ts.push_back(tm); // touching: one point
        else {
            ts.push_back((-B - sq) / A);
            ts.push_back((-B + sq) / A);
        }
    }
    for (double t : ts) {
        if (t < -eps / L || t > 1.0 + eps / L) continue;
        const glm::dvec2 p = s.p0 + t * d;
        if (in_sweep(c, p, eps)) push_unique(out, p, eps);
    }
}

void hit_arc_arc(const Piece& a, const Piece& b, double eps, std::vector<glm::dvec2>* out) {
    const glm::dvec2 dc = b.c - a.c;
    const double d = glm::length(dc);
    if (d <= eps) return; // concentric: no isolated crossing
    if (d > a.r + b.r + eps || d < std::fabs(a.r - b.r) - eps) return;
    const double x = (d * d + a.r * a.r - b.r * b.r) / (2.0 * d);
    const double h2 = a.r * a.r - x * x;
    const glm::dvec2 u = dc / d, n = perp(u), base = a.c + x * u;
    const double h = h2 > 0.0 ? std::sqrt(h2) : 0.0;
    std::vector<glm::dvec2> cand;
    if (h <= eps) cand.push_back(base);
    else {
        cand.push_back(base + h * n);
        cand.push_back(base - h * n);
    }
    for (const glm::dvec2& p : cand)
        if (in_sweep(a, p, eps) && in_sweep(b, p, eps)) push_unique(out, p, eps);
}

constexpr int kSplineSamples = 32; // per span, for crossings and distances

// Crossings of a spline with a segment, an arc or another spline: found on
// a fine polyline, then polished by Newton steps on the exact curve(s).
void hit_spline(const Curve3& cv, const Piece& other, const Curve3* other_cv, double eps,
                std::vector<glm::dvec2>* out) {
    std::vector<glm::dvec2> ps, qs;
    std::vector<double> ts, us;
    sample_curve(cv, kSplineSamples, &ps, &ts);
    if (other_cv) sample_curve(*other_cv, kSplineSamples, &qs, &us);
    const double loose = std::max(eps, 1e-7);
    auto clamp_t = [](const Curve3& c, double t) { return std::clamp(t, c.t0(), c.t1()); };
    for (size_t i = 0; i + 1 < ps.size(); ++i) {
        Piece seg;
        seg.p0 = ps[i];
        seg.p1 = ps[i + 1];
        const double sl = glm::length(seg.p1 - seg.p0);
        if (!(sl > 0.0)) continue;
        auto t_of = [&](const glm::dvec2& q) {
            return ts[i] + (ts[i + 1] - ts[i]) * std::clamp(glm::length(q - seg.p0) / sl, 0.0, 1.0);
        };
        std::vector<glm::dvec2> rough;
        if (!other_cv) {
            if (other.kind == Piece::Kind::Segment) hit_seg_seg(seg, other, loose, &rough);
            else hit_seg_arc(seg, other, loose, &rough);
            for (const glm::dvec2& q : rough) {
                double t = t_of(q);
                // Signed distance of the curve point from the other curve, and
                // its derivative along t.
                auto gap = [&](double tt, double* dg) {
                    glm::dvec2 d1;
                    const glm::dvec2 S = curve_at(cv, tt, &d1);
                    if (other.kind == Piece::Kind::Segment) {
                        const glm::dvec2 d = other.p1 - other.p0;
                        const double len = safe_len(d);
                        *dg = cross2(d, d1) / len;
                        return cross2(d, S - other.p0) / len;
                    }
                    const double rr = safe_len(S - other.c);
                    *dg = glm::dot(S - other.c, d1) / rr;
                    return rr - other.r;
                };
                for (int k = 0; k < 16; ++k) { // to convergence, not just to tolerance
                    double dg = 0.0;
                    const double g = gap(t, &dg);
                    if (g == 0.0 || std::fabs(dg) < 1e-300) break;
                    const double next = clamp_t(cv, t - g / dg);
                    const bool still = std::fabs(next - t) <= 1e-15 * std::max(1.0, std::fabs(t));
                    t = next;
                    if (still) break;
                }
                double dg = 0.0;
                const bool ok = std::fabs(gap(t, &dg)) <= eps;
                const glm::dvec2 p = ok ? curve_at(cv, t) : q;
                if (other.kind == Piece::Kind::Arc && !in_sweep(other, p, loose)) continue;
                push_unique(out, p, loose);
            }
        } else {
            for (size_t j = 0; j + 1 < qs.size(); ++j) {
                Piece o;
                o.p0 = qs[j];
                o.p1 = qs[j + 1];
                rough.clear();
                hit_seg_seg(seg, o, loose, &rough);
                const double ol = glm::length(o.p1 - o.p0);
                for (const glm::dvec2& q : rough) {
                    double t = t_of(q);
                    double u = us[j] + (us[j + 1] - us[j]) *
                                           (ol > 0.0 ? std::clamp(glm::length(q - o.p0) / ol, 0.0, 1.0) : 0.0);
                    for (int k = 0; k < 16; ++k) {
                        glm::dvec2 da, db;
                        const glm::dvec2 F = curve_at(cv, t, &da) - curve_at(*other_cv, u, &db);
                        if (F == glm::dvec2(0.0)) break;
                        // [da, -db] (dt, du) = -F
                        const double det = cross2(da, -db);
                        if (std::fabs(det) < 1e-300) break;
                        const double dt = cross2(-F, -db) / det, du = cross2(da, -F) / det;
                        t = clamp_t(cv, t + dt);
                        u = clamp_t(*other_cv, u + du);
                        if (std::fabs(dt) + std::fabs(du) <= 1e-15 * std::max(1.0, std::fabs(t) + std::fabs(u)))
                            break;
                    }
                    const bool ok = glm::length(curve_at(cv, t) - curve_at(*other_cv, u)) <= eps;
                    push_unique(out, ok ? curve_at(cv, t) : q, loose);
                }
            }
        }
    }
}

void hit_pieces(const Pieces& A, const Piece& a, const Pieces& B, const Piece& b, double eps,
                std::vector<glm::dvec2>* out) {
    using K = Piece::Kind;
    if (a.kind == K::Spline) {
        hit_spline(A.curves[(size_t)a.curve], b, b.kind == K::Spline ? &B.curves[(size_t)b.curve] : nullptr,
                   eps, out);
        return;
    }
    if (b.kind == K::Spline) {
        hit_spline(B.curves[(size_t)b.curve], a, nullptr, eps, out);
        return;
    }
    if (a.kind == K::Segment && b.kind == K::Segment) hit_seg_seg(a, b, eps, out);
    else if (a.kind == K::Segment) hit_seg_arc(a, b, eps, out);
    else if (b.kind == K::Segment) hit_seg_arc(b, a, eps, out);
    else hit_arc_arc(a, b, eps, out);
}

// Nearest point of a spline to q: on a fine polyline, polished by Newton.
double spline_distance(const Curve3& cv, const glm::dvec2& q) {
    std::vector<glm::dvec2> ps;
    std::vector<double> ts;
    sample_curve(cv, kSplineSamples, &ps, &ts);
    size_t best = 0;
    for (size_t i = 1; i < ps.size(); ++i)
        if (glm::length(ps[i] - q) < glm::length(ps[best] - q)) best = i;
    double t = ts[best];
    for (int k = 0; k < 12; ++k) {
        glm::dvec2 d1, d2;
        const glm::dvec2 S = curve_at(cv, t, &d1, &d2);
        const double f = glm::dot(S - q, d1), df = glm::dot(d1, d1) + glm::dot(S - q, d2);
        if (!(std::fabs(df) > 1e-300)) break;
        const double next = std::clamp(t - f / df, cv.t0(), cv.t1());
        if (std::fabs(next - t) <= 1e-15 * std::max(1.0, cv.t1())) {
            t = next;
            break;
        }
        t = next;
    }
    return std::min(glm::length(curve_at(cv, t) - q), glm::length(ps[best] - q));
}

double piece_distance(const Pieces& P, const Piece& p, const glm::dvec2& q) {
    switch (p.kind) {
        case Piece::Kind::Segment: {
            const glm::dvec2 d = p.p1 - p.p0;
            const double L2 = glm::dot(d, d);
            const double t = L2 > 0.0 ? std::clamp(glm::dot(q - p.p0, d) / L2, 0.0, 1.0) : 0.0;
            return glm::length(q - (p.p0 + t * d));
        }
        case Piece::Kind::Arc: {
            if (in_sweep(p, q, 0.0)) return std::fabs(glm::length(q - p.c) - p.r);
            const glm::dvec2 s = p.c + p.r * dir_at(p.a0), e = p.c + p.r * dir_at(p.a0 + p.sweep);
            return std::min(glm::length(q - s), glm::length(q - e));
        }
        case Piece::Kind::Spline:
            return spline_distance(P.curves[(size_t)p.curve], q);
    }
    return 0.0;
}

} // namespace

// ---------------------------------------------------------------------------

bool is_dimension(RelationKind kind) {
    switch (kind) {
        case RelationKind::Distance:
        case RelationKind::DistanceX:
        case RelationKind::DistanceY:
        case RelationKind::Angle:
        case RelationKind::Diameter:
        case RelationKind::Radius:
            return true;
        default:
            return false;
    }
}

const char* relation_word(RelationKind kind) {
    switch (kind) {
        case RelationKind::Coincident: return "coincident";
        case RelationKind::Horizontal: return "horizontal";
        case RelationKind::Vertical: return "vertical";
        case RelationKind::Parallel: return "parallel";
        case RelationKind::Perpendicular: return "perpendicular";
        case RelationKind::Equal: return "equal";
        case RelationKind::Distance: return "distance";
        case RelationKind::DistanceX: return "dx";
        case RelationKind::DistanceY: return "dy";
        case RelationKind::Angle: return "angle";
        case RelationKind::Diameter: return "diameter";
        case RelationKind::Radius: return "radius";
        case RelationKind::Tangent: return "tangent";
        case RelationKind::Concentric: return "concentric";
        case RelationKind::Midpoint: return "midpoint";
        case RelationKind::Symmetric: return "symmetric";
        case RelationKind::Fix: return "fix";
        case RelationKind::Collinear: return "collinear";
    }
    return "?";
}

const char* relation_glyph(RelationKind kind) {
    switch (kind) {
        case RelationKind::Coincident: return "o";
        case RelationKind::Horizontal: return "H";
        case RelationKind::Vertical: return "V";
        case RelationKind::Parallel: return "//";
        case RelationKind::Perpendicular: return "_|_";
        case RelationKind::Equal: return "=";
        case RelationKind::Distance: return "";
        case RelationKind::DistanceX: return "X";
        case RelationKind::DistanceY: return "Y";
        case RelationKind::Angle: return "<";
        case RelationKind::Diameter: return "D";
        case RelationKind::Radius: return "R";
        case RelationKind::Tangent: return "T";
        case RelationKind::Concentric: return "@";
        case RelationKind::Midpoint: return "M";
        case RelationKind::Symmetric: return "<>";
        case RelationKind::Fix: return "#";
        case RelationKind::Collinear: return "--";
    }
    return "";
}

Sketch::Sketch() { points.push_back({kOrigin, {0.0, 0.0}}); }

const Point* Sketch::point(uint32_t id) const {
    for (const Point& p : points)
        if (p.id == id) return &p;
    return nullptr;
}
Point* Sketch::point(uint32_t id) {
    return const_cast<Point*>(std::as_const(*this).point(id));
}
const Entity* Sketch::entity(uint32_t id) const {
    for (const Entity& e : entities)
        if (e.id == id) return &e;
    return nullptr;
}
Entity* Sketch::entity(uint32_t id) {
    return const_cast<Entity*>(std::as_const(*this).entity(id));
}
const Relation* Sketch::relation(uint32_t id) const {
    for (const Relation& r : relations)
        if (r.id == id) return &r;
    return nullptr;
}
glm::dvec2 Sketch::at(uint32_t point_id) const {
    const Point* p = point(point_id);
    return p ? p->p : glm::dvec2(0.0);
}

uint32_t Sketch::add_point(const glm::dvec2& p) {
    points.push_back({next_point, p});
    return next_point++;
}

uint32_t Sketch::add_line(uint32_t a, uint32_t b, bool construction) {
    if (!point(a) || !point(b) || a == b) return kNone;
    Entity e;
    e.id = next_entity++;
    e.kind = EntityKind::Line;
    e.a = a;
    e.b = b;
    e.construction = construction;
    entities.push_back(e);
    return e.id;
}

uint32_t Sketch::add_circle(uint32_t center, double radius, bool construction) {
    if (!point(center) || !(radius > 0.0) || !std::isfinite(radius)) return kNone;
    Entity e;
    e.id = next_entity++;
    e.kind = EntityKind::Circle;
    e.a = center;
    e.size = radius;
    e.construction = construction;
    entities.push_back(e);
    return e.id;
}

uint32_t Sketch::add_slot(uint32_t a, uint32_t b, double width, bool construction) {
    if (!point(a) || !point(b) || a == b || !(width > 0.0) || !std::isfinite(width))
        return kNone;
    Entity e;
    e.id = next_entity++;
    e.kind = EntityKind::Slot;
    e.a = a;
    e.b = b;
    e.size = width;
    e.construction = construction;
    entities.push_back(e);
    return e.id;
}

uint32_t Sketch::add_arc(uint32_t centre, uint32_t start, uint32_t end, bool construction) {
    if (!point(centre) || !point(start) || !point(end) || centre == start || centre == end ||
        start == end)
        return kNone;
    const glm::dvec2 c = at(centre), s0 = at(start);
    const double r = glm::length(s0 - c);
    if (!(r > 0.0) || !std::isfinite(r)) return kNone;
    const glm::dvec2 d = at(end) - c;
    const double dl = glm::length(d);
    if (!(dl > 0.0)) return kNone;
    const glm::dvec2 e1 = c + d * (r / dl);
    if (glm::length(e1 - s0) <= 1e-9 * r) return kNone; // start and end meet: no arc
    if (end == kOrigin) {
        if (glm::length(e1 - at(end)) > 1e-9 * std::max(1.0, r)) return kNone; // cannot move O
    } else {
        point(end)->p = e1;
    }
    Entity e;
    e.id = next_entity++;
    e.kind = EntityKind::Arc;
    e.a = start;
    e.b = end;
    e.c = centre;
    e.size = r;
    e.construction = construction;
    entities.push_back(e);
    return e.id;
}

uint32_t Sketch::add_spline(const std::vector<uint32_t>& ids, bool construction) {
    if (ids.size() < 2) return kNone;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (!point(ids[i])) return kNone;
        if (i > 0 && ids[i] == ids[i - 1]) return kNone;
    }
    Entity e;
    e.kind = EntityKind::Spline;
    e.pts = ids;
    e.a = ids.front();
    e.b = ids.back();
    e.construction = construction;
    if (closed_spline(e) && ids.size() < 4) return kNone;
    if (!build_spline(*this, e, nullptr)) return kNone;
    e.id = next_entity++;
    entities.push_back(e);
    return e.id;
}

std::vector<uint32_t> Sketch::add_rectangle(const glm::dvec2& a, const glm::dvec2& b) {
    const glm::dvec2 lo = glm::min(a, b), hi = glm::max(a, b);
    if (!(hi.x > lo.x) || !(hi.y > lo.y)) return {};
    const uint32_t p0 = add_point({lo.x, lo.y}), p1 = add_point({hi.x, lo.y});
    const uint32_t p2 = add_point({hi.x, hi.y}), p3 = add_point({lo.x, hi.y});
    std::vector<uint32_t> lines = {add_line(p0, p1), add_line(p1, p2), add_line(p2, p3),
                                   add_line(p3, p0)};
    const RelationKind kinds[4] = {RelationKind::Horizontal, RelationKind::Vertical,
                                   RelationKind::Horizontal, RelationKind::Vertical};
    for (int i = 0; i < 4; ++i) {
        Relation r;
        r.id = next_relation++;
        r.kind = kinds[i];
        r.a = Ref::entity(lines[i]);
        relations.push_back(r);
    }
    return lines;
}

std::vector<uint32_t> Sketch::add_polygon(const glm::dvec2& centre, const glm::dvec2& corner,
                                          int sides, bool construction) {
    if (sides < 3 || sides > 1000 || !finite2(centre) || !finite2(corner)) return {};
    const double r = glm::length(corner - centre);
    if (!(r > 0.0) || !std::isfinite(r)) return {};
    const uint32_t cp = add_point(centre);
    const uint32_t circle = add_circle(cp, r, true);
    const double a0 = std::atan2(corner.y - centre.y, corner.x - centre.x);
    std::vector<uint32_t> corners;
    for (int k = 0; k < sides; ++k)
        corners.push_back(k == 0 ? add_point(corner)
                                 : add_point(centre + r * dir_at(a0 + kTwoPi * k / sides)));
    std::vector<uint32_t> lines;
    for (int k = 0; k < sides; ++k)
        lines.push_back(add_line(corners[(size_t)k], corners[(size_t)((k + 1) % sides)], construction));
    auto relate = [&](RelationKind kind, Ref a, Ref b) {
        Relation rel;
        rel.id = next_relation++;
        rel.kind = kind;
        rel.a = a;
        rel.b = b;
        relations.push_back(rel);
    };
    for (int k = 0; k < sides; ++k)
        relate(RelationKind::Coincident, Ref::point(corners[(size_t)k]), Ref::entity(circle));
    for (int k = 0; k + 1 < sides; ++k)
        relate(RelationKind::Equal, Ref::entity(lines[(size_t)k]), Ref::entity(lines[(size_t)k + 1]));
    return lines;
}

bool Sketch::remove_relation(uint32_t id) {
    const auto it = std::find_if(relations.begin(), relations.end(),
                                 [&](const Relation& r) { return r.id == id; });
    if (it == relations.end()) return false;
    relations.erase(it);
    return true;
}

bool Sketch::remove_entity(uint32_t id) {
    const auto it = std::find_if(entities.begin(), entities.end(),
                                 [&](const Entity& e) { return e.id == id; });
    if (it == entities.end()) return false;
    const Entity gone = *it;
    entities.erase(it);
    const Ref me = Ref::entity(id);
    relations.erase(std::remove_if(relations.begin(), relations.end(),
                                   [&](const Relation& r) {
                                       return r.a == me || r.b == me || r.c == me;
                                   }),
                    relations.end());
    // Drop the entity's points when no other entity still uses them.
    std::vector<uint32_t> mine = {gone.a, gone.b, gone.c};
    mine.insert(mine.end(), gone.pts.begin(), gone.pts.end());
    std::sort(mine.begin(), mine.end());
    mine.erase(std::unique(mine.begin(), mine.end()), mine.end());
    for (uint32_t pid : mine) {
        if (pid == kNone || pid == kOrigin || point_used(*this, pid)) continue;
        drop_point(this, pid);
    }
    return true;
}

bool Sketch::check(const Relation& r, std::string* error) const {
    auto fail = [&](const char* why) {
        if (error) *error = why;
        return false;
    };
    if (!std::isfinite(r.value) || !std::isfinite(r.value2)) return fail("VALUE MUST BE FINITE");
    const uint32_t pa = as_point(*this, r.a), pb = as_point(*this, r.b);
    const Entity* la = as_line(*this, r.a);
    const Entity* lb = as_line(*this, r.b);
    const Entity* ea = as_entity(*this, r.a);
    const Entity* eb = as_entity(*this, r.b);
    for (const Ref& x : {r.a, r.b, r.c}) {
        if (x.type == Ref::Type::Point && !point(x.id)) return fail("NO SUCH POINT");
        if (x.type == Ref::Type::Entity && !entity(x.id)) return fail("NO SUCH ENTITY");
    }
    if (!r.a.valid()) return fail("NAME WHAT THE RELATION APPLIES TO");
    if (r.a == r.b) return fail("NAME TWO DIFFERENT THINGS");
    if (r.c.valid() && r.kind != RelationKind::Symmetric) return fail("ONLY SYMMETRIC NAMES A THIRD");

    switch (r.kind) {
        case RelationKind::Coincident: {
            uint32_t point_id = kNone;
            const Entity* curve = nullptr;
            if (point_on_curve(*this, r.a, r.b, &point_id, &curve)) return true;
            if (pa != kNone && pb != kNone) return pa != pb ? true : fail("SAME POINT");
            if ((pa != kNone && lb) || (pb != kNone && la)) return true;
            return fail("COINCIDENT NEEDS TWO POINTS, OR A POINT AND A LINE, CIRCLE OR ARC");
        }
        case RelationKind::Horizontal:
        case RelationKind::Vertical:
            if (la && !r.b.valid()) return true;
            if (pa != kNone && pb != kNone && pa != pb) return true;
            return fail("NEEDS ONE LINE OR TWO POINTS");
        case RelationKind::Parallel:
        case RelationKind::Perpendicular:
        case RelationKind::Collinear:
            return la && lb ? true : fail("NEEDS TWO LINES");
        case RelationKind::Equal:
            if (ea && eb &&
                ((ea->kind == EntityKind::Line && eb->kind == EntityKind::Line) ||
                 (is_round(ea) && is_round(eb)) ||
                 (ea->kind == EntityKind::Slot && eb->kind == EntityKind::Slot)))
                return true;
            return fail("EQUAL NEEDS TWO LINES, TWO CIRCLES OR ARCS, OR TWO SLOTS");
        case RelationKind::Distance:
            if (la && !r.b.valid())
                return r.value > 0.0 ? true : fail("LENGTH MUST BE POSITIVE");
            if (pa != kNone && pb != kNone)
                return pa != pb && r.value > 0.0 ? true
                                                 : fail("DISTANCE MUST BE POSITIVE");
            if ((pa != kNone && lb) || (pb != kNone && la) || (la && lb)) return true;
            return fail("DISTANCE NEEDS A LINE, TWO POINTS, OR A POINT AND A LINE");
        case RelationKind::DistanceX:
        case RelationKind::DistanceY:
            return pa != kNone && pb != kNone && pa != pb ? true : fail("NEEDS TWO POINTS");
        case RelationKind::Angle:
            if (!la || !lb) return fail("ANGLE NEEDS TWO LINES");
            return std::fabs(r.value) <= 180.0 ? true : fail("ANGLE IS 0 TO 180 DEGREES");
        case RelationKind::Diameter:
        case RelationKind::Radius:
            if (!ea || !sized_kind(ea->kind) || r.b.valid())
                return fail("NEEDS ONE CIRCLE, ARC OR SLOT");
            return r.value > 0.0 ? true : fail("SIZE MUST BE POSITIVE");
        case RelationKind::Tangent:
            if (r.value != 0.0 && r.value != 1.0 && r.value != -1.0)
                return fail("TANGENT SIDE IS 1 OR -1");
            if ((la && is_round(eb)) || (is_round(ea) && lb) || (is_round(ea) && is_round(eb)))
                return true;
            return fail("TANGENT NEEDS A LINE AND A CIRCLE OR ARC, OR TWO CIRCLES OR ARCS");
        case RelationKind::Concentric:
            return is_round(ea) && is_round(eb) ? true : fail("NEEDS TWO CIRCLES OR ARCS");
        case RelationKind::Midpoint:
            if (pa != kNone && has_midpoint(eb)) return true;
            return fail("MIDPOINT NEEDS A POINT AND A LINE OR ARC");
        case RelationKind::Symmetric:
            if (pa != kNone && pb != kNone && pa != pb && as_line(*this, r.c) && r.c != r.a &&
                r.c != r.b)
                return true;
            return fail("SYMMETRIC NEEDS TWO POINTS AND A LINE");
        case RelationKind::Fix:
            if (r.a.type != Ref::Type::Point || r.b.valid()) return fail("FIX NEEDS ONE POINT");
            return r.a.id != kOrigin ? true : fail("THE ORIGIN IS ALREADY FIXED");
    }
    return fail("UNKNOWN RELATION");
}

double Sketch::measure(RelationKind kind, Ref a, Ref b) const {
    const uint32_t pa = as_point(*this, a), pb = as_point(*this, b);
    const Entity* la = as_line(*this, a);
    const Entity* lb = as_line(*this, b);
    const Entity* ea = as_entity(*this, a);
    switch (kind) {
        case RelationKind::Distance:
            if (la && !b.valid()) return glm::length(at(la->b) - at(la->a));
            if (pa != kNone && pb != kNone) return glm::length(at(pb) - at(pa));
            {
                const Entity* line = nullptr;
                uint32_t point_id = kNone;
                if (pa != kNone && lb) { point_id = pa; line = lb; }
                else if (pb != kNone && la) { point_id = pb; line = la; }
                else if (la && lb) { point_id = la->a; line = lb; }
                if (!line) return 0.0;
                const glm::dvec2 d = at(line->b) - at(line->a);
                return std::fabs(cross2(d, at(point_id) - at(line->a))) /
                       std::max(glm::length(d), 1e-12);
            }
        case RelationKind::DistanceX:
            return pa != kNone && pb != kNone ? at(pb).x - at(pa).x : 0.0;
        case RelationKind::DistanceY:
            return pa != kNone && pb != kNone ? at(pb).y - at(pa).y : 0.0;
        case RelationKind::Angle:
            if (!la || !lb) return 0.0;
            return std::fabs(glm::degrees(
                angle_between(at(la->b) - at(la->a), at(lb->b) - at(lb->a))));
        case RelationKind::Diameter:
            if (!ea) return 0.0;
            return is_round(ea) ? 2.0 * ea->size : ea->kind == EntityKind::Slot ? ea->size : 0.0;
        case RelationKind::Radius:
            if (!ea) return 0.0;
            return is_round(ea) ? ea->size : ea->kind == EntityKind::Slot ? 0.5 * ea->size : 0.0;
        default:
            return 0.0;
    }
}

double Sketch::residual(const Relation& r) const {
    const System sy = compile(*this);
    Compiled c;
    if (!compile_one(*this, sy, r, &c)) return -1.0;
    const std::vector<double> x = pack(*this, sy);
    double out[2] = {0.0, 0.0};
    const int rows = form_residual(sy, c, x.data(), out);
    double worst = 0.0;
    for (int k = 0; k < rows; ++k) worst = std::max(worst, std::fabs(out[k]));
    return worst;
}

void Sketch::bounds(glm::dvec2* lo, glm::dvec2* hi) const {
    glm::dvec2 a(0.0), b(0.0);
    for (const Point& p : points) {
        a = glm::min(a, p.p);
        b = glm::max(b, p.p);
    }
    for (const Entity& e : entities) {
        if (e.kind == EntityKind::Circle || e.kind == EntityKind::Slot) {
            const double r = e.kind == EntityKind::Circle ? e.size : 0.5 * e.size;
            for (uint32_t pid : {e.a, e.kind == EntityKind::Slot ? e.b : e.a}) {
                a = glm::min(a, at(pid) - glm::dvec2(r));
                b = glm::max(b, at(pid) + glm::dvec2(r));
            }
        } else if (e.kind == EntityKind::Arc) {
            // The quadrant points the arc passes (its ends are points already).
            const glm::dvec2 c = at(e.c), va = at(e.a) - c;
            const double r = glm::length(va), a0 = std::atan2(va.y, va.x);
            const double sweep = arc_sweep(e);
            for (int q = 0; q < 4; ++q) {
                const double ang = 0.5 * kPi * q;
                if (wrap_2pi(ang - a0) <= sweep) {
                    a = glm::min(a, c + r * dir_at(ang));
                    b = glm::max(b, c + r * dir_at(ang));
                }
            }
        }
    }
    if (lo) *lo = a;
    if (hi) *hi = b;
}

double Sketch::extent() const {
    glm::dvec2 lo, hi;
    bounds(&lo, &hi);
    return glm::length(hi - lo);
}

SolveReport Sketch::analyze() const {
    SolveReport rep;
    const System sy = compile(*this);
    const int n = sy.unknowns(), m = equation_count(sy);
    rep.unknowns = n;
    rep.equations = m;
    std::vector<double> x = pack(*this, sy), r;
    eval(sy, x, &r);
    rep.residual = max_abs(r);
    std::vector<double> J;
    const double scale = std::max(1.0, extent());
    if (m > 0 && n > 0) {
        jacobian(sy, x, 1e-7 * scale, &J, m, n);
        rep.rank = matrix_rank(J, m, n);
    }
    rep.dof = n - rep.rank;
    rep.redundant = m - rep.rank;
    rep.ok = rep.residual <= 1e-9 * scale * 10.0;
    return rep;
}

SolveReport Sketch::solve() {
    SolveReport rep;
    const System sy = compile(*this);
    const int n = sy.unknowns(), m = equation_count(sy);
    rep.unknowns = n;
    rep.equations = m;
    if (sy.relations_compiled != (int)relations.size()) {
        rep.detail = "a relation no longer resolves";
        return rep;
    }
    const double scale = std::max(1.0, extent());
    const double tol = 1e-9 * scale;
    const double h = 1e-7 * scale;

    std::vector<double> x = pack(*this, sy);
    std::vector<int> all(sy.rel.size());
    std::iota(all.begin(), all.end(), 0);
    const Step st = newton(sy, all, x, nullptr, tol, h, 100);
    rep.iterations = st.iterations;
    rep.residual = st.residual;
    if (!st.converged) {
        rep.detail = "did not converge";
        return rep; // geometry untouched
    }
    // Sizes must stay physical.
    for (size_t i = 0; i < entities.size(); ++i)
        if (sy.size_slot[i] >= 0 && !(sy.size(x.data(), sy.size_slot[i]) > 0.0)) {
            rep.detail = "a radius or width would not be positive";
            return rep;
        }
    unpack(this, sy, x);
    // For a point-line distance or an angle a typed negative value means "the
    // other side"; once solved it is stored as a plain positive dimension. X
    // and Y offsets are signed coordinates and keep their sign.
    for (Relation& rel : relations)
        if ((rel.kind == RelationKind::Distance || rel.kind == RelationKind::Angle) &&
            rel.value < 0.0)
            rel.value = -rel.value;

    if (m > 0 && n > 0) {
        std::vector<double> J;
        jacobian(sy, x, h, &J, m, n);
        rep.rank = matrix_rank(J, m, n);
    }
    rep.dof = n - rep.rank;
    rep.redundant = m - rep.rank;
    rep.ok = true;
    return rep;
}

bool Sketch::add_relation(Relation r, uint32_t* id, SolveReport* report, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    normalize_order(*this, &r, true);
    if (is_dimension(r.kind) && r.value == 0.0 && r.kind != RelationKind::DistanceX &&
        r.kind != RelationKind::DistanceY && r.kind != RelationKind::Angle)
        r.value = measure(r.kind, r.a, r.b);
    if (r.kind == RelationKind::Tangent && r.value == 0.0)
        tangent_config(*this, r.a, r.b, &r.value, &r.value2);
    std::string why;
    if (!check(r, &why)) return fail(why);
    for (const Relation& x : relations) {
        if (same_refs(x, r.kind, r.a, r.b, r.c)) return fail("ALREADY APPLIED");
        // One driving size per circle, arc or slot.
        if ((r.kind == RelationKind::Diameter || r.kind == RelationKind::Radius) &&
            (x.kind == RelationKind::Diameter || x.kind == RelationKind::Radius) && x.a == r.a)
            return fail("ALREADY DIMENSIONED");
    }

    const Sketch before = *this;
    const int rank_before = analyze().rank;
    r.id = next_relation++;
    relations.push_back(r);
    const SolveReport rep = solve();
    if (report) *report = rep;
    if (!rep.ok) {
        *this = before;
        return fail("CONFLICTS WITH THE OTHER RELATIONS \xE2\x80\x94 NOT APPLIED");
    }
    if (is_dimension(r.kind) && rep.rank <= rank_before) {
        *this = before;
        return fail("ALREADY DEFINED BY THE OTHER RELATIONS \xE2\x80\x94 NOT APPLIED");
    }
    if (id) *id = r.id;
    return true;
}

bool Sketch::set_value(uint32_t relation_id, double value, SolveReport* report,
                       std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    const auto it = std::find_if(relations.begin(), relations.end(),
                                 [&](const Relation& r) { return r.id == relation_id; });
    if (it == relations.end()) return fail("NO SUCH RELATION");
    if (!is_dimension(it->kind)) return fail("THIS RELATION HAS NO VALUE");
    Relation trial = *it;
    trial.value = value;
    std::string why;
    if (!check(trial, &why)) return fail(why);
    const Sketch before = *this;
    it->value = value;
    const SolveReport rep = solve();
    if (report) *report = rep;
    if (!rep.ok) {
        *this = before;
        return fail("CANNOT REACH THAT VALUE WITH THE OTHER RELATIONS \xE2\x80\x94 NOT APPLIED");
    }
    return true;
}

// --- direct manipulation -----------------------------------------------------

bool Sketch::drag(Ref grabbed, const glm::dvec2& from, const glm::dvec2& to, SolveReport* report) {
    SolveReport rep;
    rep.rank = rep.dof = rep.redundant = -1;
    auto finish = [&](bool ok, const char* why) {
        rep.ok = ok;
        if (why) rep.detail = why;
        if (report) *report = rep;
        return ok;
    };
    if (!finite2(from) || !finite2(to)) return finish(false, "pointer must be finite");
    const System sy = compile(*this);
    const int n = sy.unknowns();
    rep.unknowns = n;
    rep.equations = equation_count(sy);
    if (sy.relations_compiled != (int)relations.size())
        return finish(false, "a relation no longer resolves");

    const std::vector<double> x0 = pack(*this, sy);
    std::vector<std::pair<int, double>> goal; // unknown -> where the pointer wants it
    auto aim = [&](int j, double v) {
        for (const auto& g : goal)
            if (g.first == j) return;
        goal.push_back({j, v});
    };
    auto pin = [&](uint32_t pid, const glm::dvec2& p) {
        const int pos = sy.pos(pid);
        if (pos <= 0) return; // the origin never moves
        aim(2 * (pos - 1), p.x);
        aim(2 * (pos - 1) + 1, p.y);
    };
    const glm::dvec2 delta = to - from;
    if (grabbed.type == Ref::Type::Point) {
        if (!point(grabbed.id)) return finish(false, "no such point");
        pin(grabbed.id, to);
    } else if (grabbed.type == Ref::Type::Entity) {
        const Entity* e = entity(grabbed.id);
        if (!e) return finish(false, "no such entity");
        const int slot = sy.slot(e);
        switch (e->kind) {
            case EntityKind::Line:
            case EntityKind::Slot:
                pin(e->a, at(e->a) + delta);
                pin(e->b, at(e->b) + delta);
                break;
            case EntityKind::Spline:
                for (uint32_t p : e->pts) pin(p, at(p) + delta);
                break;
            case EntityKind::Circle: {
                const double r = glm::length(to - at(e->a));
                if (!(r > 0.0) || slot < 0) return finish(false, "no radius there");
                aim(2 * (sy.n_points - 1) + slot, r);
                break;
            }
            case EntityKind::Arc: {
                const glm::dvec2 c = at(e->c);
                const double r = glm::length(to - c);
                const double ra = glm::length(at(e->a) - c), rb = glm::length(at(e->b) - c);
                if (!(r > 0.0) || !(ra > 0.0) || !(rb > 0.0) || slot < 0)
                    return finish(false, "no radius there");
                aim(2 * (sy.n_points - 1) + slot, r);
                pin(e->a, c + (at(e->a) - c) * (r / ra));
                pin(e->b, c + (at(e->b) - c) * (r / rb));
                break;
            }
        }
    }
    if (goal.empty()) return finish(false, "nothing to drag");

    // Grabbed unknowns are heavy: they move only where the relations insist.
    std::vector<double> w((size_t)n, 1.0);
    for (const auto& g : goal) w[(size_t)g.first] = 1e-6;
    // Solve only the part of the sketch connected to the grab.
    std::vector<int> root((size_t)n);
    std::iota(root.begin(), root.end(), 0);
    auto find = [&](int i) {
        while (root[(size_t)i] != i) i = root[(size_t)i] = root[(size_t)root[(size_t)i]];
        return i;
    };
    int deps[10];
    for (const Compiled& c : sy.rel) {
        const int nd = block_deps(sy, c, deps);
        for (int d = 1; d < nd; ++d) root[(size_t)find(deps[d])] = find(deps[0]);
    }
    std::vector<char> hot((size_t)n, 0);
    for (const auto& g : goal) hot[(size_t)find(g.first)] = 1;
    std::vector<int> active;
    for (size_t b = 0; b < sy.rel.size(); ++b) {
        const int nd = block_deps(sy, sy.rel[b], deps);
        if (nd > 0 && hot[(size_t)find(deps[0])]) active.push_back((int)b);
    }

    const double scale = std::max(1.0, extent());
    const double tol = 1e-9 * scale, h = 1e-7 * scale;
    auto physical = [&](const std::vector<double>& x) {
        for (size_t i = 0; i < entities.size(); ++i)
            if (sy.size_slot[i] >= 0 && !(sy.size(x.data(), sy.size_slot[i]) > 0.0)) return false;
        return true;
    };
    double frac = 1.0;
    for (int attempt = 0; attempt < 4; ++attempt, frac *= 0.5) {
        std::vector<double> target = x0;
        for (const auto& g : goal)
            target[(size_t)g.first] = x0[(size_t)g.first] + frac * (g.second - x0[(size_t)g.first]);
        std::vector<double> x = target;
        const Step st = newton(sy, active, x, &w, tol, h, 50);
        rep.iterations += st.iterations;
        rep.residual = st.residual;
        if (!st.converged || !physical(x)) continue;
        // The heavy weights leave the grab a hair (~1e-6 of the correction)
        // short. When it essentially arrived, the relations allow it there:
        // pin it exactly and let only the rest settle.
        bool arrived = true;
        for (const auto& g : goal)
            arrived &= std::fabs(x[(size_t)g.first] - target[(size_t)g.first]) <= 1e-4 * scale;
        if (arrived) {
            std::vector<double> xp = x, pinned = w;
            for (const auto& g : goal) {
                xp[(size_t)g.first] = target[(size_t)g.first];
                pinned[(size_t)g.first] = 0.0;
            }
            const Step polish = newton(sy, active, xp, &pinned, tol, h, 10);
            rep.iterations += polish.iterations;
            if (polish.converged && physical(xp)) {
                x.swap(xp);
                rep.residual = polish.residual;
            }
        }
        unpack(this, sy, x);
        return finish(true, nullptr);
    }
    return finish(false, "did not converge");
}

bool Sketch::trim(uint32_t id, const glm::dvec2& pick, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    const Entity* found = entity(id);
    if (!found) return fail("NO SUCH ENTITY");
    if (!finite2(pick)) return fail("PICK MUST BE FINITE");
    const Entity e = *found;
    const double eps = 1e-9 * std::max(1.0, extent());

    // Where e is crossed, as a parameter along it: a line from a (0) to b (1),
    // an arc by the angle turned from its start, a circle by its angle.
    const bool line = e.kind == EntityKind::Line;
    const glm::dvec2 A = at(e.a), B = line ? at(e.b) : glm::dvec2(0.0);
    const glm::dvec2 C = e.kind == EntityKind::Circle ? at(e.a)
                         : e.kind == EntityKind::Arc  ? at(e.c)
                                                      : glm::dvec2(0.0);
    const double R = e.kind == EntityKind::Circle ? e.size
                     : e.kind == EntityKind::Arc  ? glm::length(A - C)
                                                  : 0.0;
    const double a0 = e.kind == EntityKind::Arc ? std::atan2(A.y - C.y, A.x - C.x) : 0.0;
    const double end = line ? 1.0 : e.kind == EntityKind::Arc ? arc_sweep(e) : kTwoPi;
    const double teps = line ? eps / std::max(glm::length(B - A), 1e-300) : eps / std::max(R, 1e-300);
    auto param = [&](const glm::dvec2& p) {
        if (line) {
            const glm::dvec2 d = B - A;
            return glm::dot(p - A, d) / std::max(glm::dot(d, d), 1e-300);
        }
        return wrap_2pi(std::atan2(p.y - C.y, p.x - C.x) - a0);
    };
    auto point_on = [&](double t) { return line ? A + t * (B - A) : C + R * dir_at(a0 + t); };

    if (e.kind == EntityKind::Slot || e.kind == EntityKind::Spline) {
        // These are not cut into pieces: removed whole when nothing crosses
        // them (an open spline's own ends do not count), refused otherwise.
        for (const Entity& o : entities) {
            if (o.id == id || o.construction) continue;
            for (const glm::dvec2& p : intersections(e, o)) {
                const bool own_end = e.kind == EntityKind::Spline && !closed_spline(e) &&
                                     (glm::length(p - at(e.a)) <= eps || glm::length(p - at(e.b)) <= eps);
                if (!own_end) return fail("TRIM CUTS LINES, ARCS AND CIRCLES");
            }
        }
        remove_entity(id);
        return true;
    }
    struct Cut {
        double t;
        uint32_t by;
    };
    std::vector<Cut> cuts;
    for (const Entity& o : entities) {
        if (o.id == id || o.construction) continue;
        for (const glm::dvec2& p : intersections(e, o)) {
            const double t = param(p);
            // A crossing at its own end cuts nothing off.
            if (e.kind != EntityKind::Circle && (t <= teps || t >= end - teps)) continue;
            cuts.push_back({t, o.id});
        }
    }
    std::stable_sort(cuts.begin(), cuts.end(), [](const Cut& x, const Cut& y) { return x.t < y.t; });
    {
        std::vector<Cut> unique;
        for (const Cut& c : cuts)
            if (unique.empty() || c.t - unique.back().t > teps) unique.push_back(c);
        if (e.kind == EntityKind::Circle && unique.size() > 1 &&
            unique.front().t + kTwoPi - unique.back().t <= teps)
            unique.pop_back();
        cuts.swap(unique);
    }
    const bool whole = cuts.empty() || (e.kind == EntityKind::Circle && cuts.size() < 2);
    if (whole) {
        remove_entity(id);
        return true;
    }
    double tp = param(pick);
    if (line) tp = std::clamp(tp, 0.0, 1.0);
    else if (e.kind == EntityKind::Arc && tp > end) tp = (tp - end) < (kTwoPi - tp) ? end : 0.0;

    const Sketch before = *this;
    auto relate = [&](RelationKind kind, Ref a, Ref b) {
        Relation r;
        r.id = next_relation++;
        r.kind = kind;
        r.a = a;
        r.b = b;
        relations.push_back(r);
    };
    // The cut end follows the curve that cut it (a slot or a spline cannot
    // carry a point).
    auto pin_to = [&](uint32_t pid, uint32_t cutter) {
        const Entity* o = entity(cutter);
        if (o && (o->kind == EntityKind::Line || is_round(o)))
            relate(RelationKind::Coincident, Ref::point(pid), Ref::entity(cutter));
    };

    if (e.kind == EntityKind::Circle) {
        // The piece between the cuts either side of the pick goes; what is
        // left runs counter-clockwise from the cut after the pick to the one
        // before it.
        size_t lo = cuts.size() - 1, hi = 0;
        for (size_t i = 0; i < cuts.size(); ++i)
            if (cuts[i].t < tp) lo = i;
        hi = (lo + 1) % cuts.size();
        if (tp < cuts.front().t) {
            lo = cuts.size() - 1;
            hi = 0;
        }
        const uint32_t start = add_point(point_on(cuts[hi].t));
        const uint32_t stop = add_point(point_on(cuts[lo].t));
        Entity* me = entity(id);
        me->kind = EntityKind::Arc;
        me->c = me->a;
        me->a = start;
        me->b = stop;
        pin_to(start, cuts[hi].by);
        pin_to(stop, cuts[lo].by);
    } else {
        int lo = -1, hi = -1;
        for (int i = 0; i < (int)cuts.size(); ++i) {
            if (cuts[(size_t)i].t < tp) lo = i;
            else if (hi < 0 && cuts[(size_t)i].t > tp) hi = i;
        }
        if (lo < 0 && hi < 0) {
            remove_entity(id);
            return true;
        }
        const uint32_t old_a = e.a, old_b = e.b;
        const uint32_t cut_lo = lo >= 0 ? add_point(point_on(cuts[(size_t)lo].t)) : kNone;
        const uint32_t cut_hi = hi >= 0 ? add_point(point_on(cuts[(size_t)hi].t)) : kNone;
        bool start_moved = false;
        uint32_t piece = kNone;
        if (lo >= 0 && hi >= 0) {
            // Keep [start, lo] as the entity and [hi, end] as a new one.
            entity(id)->b = cut_lo;
            Entity ne;
            ne.id = next_entity++;
            ne.kind = e.kind;
            ne.a = cut_hi;
            ne.b = old_b;
            ne.c = e.c;
            ne.size = e.size;
            ne.construction = e.construction;
            entities.push_back(ne);
            piece = ne.id;
        } else if (lo >= 0) {
            entity(id)->b = cut_lo;
        } else {
            entity(id)->a = cut_hi;
            start_moved = true;
        }
        relations.erase(std::remove_if(relations.begin(), relations.end(),
                                       [&](const Relation& r) {
                                           return !holds_after_cut(*this, r, id, start_moved);
                                       }),
                        relations.end());
        if (piece != kNone)
            relate(line ? RelationKind::Collinear : RelationKind::Equal, Ref::entity(id),
                   Ref::entity(piece));
        if (cut_lo != kNone) pin_to(cut_lo, cuts[(size_t)lo].by);
        if (cut_hi != kNone) pin_to(cut_hi, cuts[(size_t)hi].by);
        for (uint32_t pid : {old_a, old_b})
            if (pid != kOrigin && !point_used(*this, pid)) drop_point(this, pid);
    }
    const SolveReport rep = solve();
    if (!rep.ok) {
        *this = before;
        return fail("TRIM WOULD BREAK THE OTHER RELATIONS \xE2\x80\x94 NOT APPLIED");
    }
    return true;
}

bool Sketch::fillet(uint32_t pid, double radius, uint32_t* arc_out, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (!(radius > 0.0) || !std::isfinite(radius)) return fail("RADIUS MUST BE POSITIVE");
    if (pid == kOrigin || !point(pid)) return fail("NO SUCH POINT");
    std::vector<uint32_t> users;
    for (const Entity& e : entities) {
        if (!uses_point(e, pid)) continue;
        const bool end = (e.kind == EntityKind::Line || e.kind == EntityKind::Arc) &&
                         (e.a == pid || e.b == pid) && e.c != pid;
        if (!end) return fail("FILLET ROUNDS A CORNER OF LINES AND ARCS");
        users.push_back(e.id);
    }
    if (users.size() != 2) return fail("FILLET NEEDS TWO LINES (OR A LINE AND AN ARC) MEETING THERE");
    const Entity* e1p = entity(users[0]);
    const Entity* e2p = entity(users[1]);
    if (e1p->kind == EntityKind::Arc) std::swap(e1p, e2p); // the line first
    if (e1p->kind != EntityKind::Line) return fail("FILLET ROUNDS A LINE AND A LINE OR AN ARC");
    const Entity e1 = *e1p, e2 = *e2p;
    const double eps = 1e-9 * std::max(1.0, extent());
    const glm::dvec2 P = at(pid);
    const uint32_t q1 = e1.a == pid ? e1.b : e1.a;
    const glm::dvec2 Q1 = at(q1);
    const double len1 = glm::length(Q1 - P);
    if (!(len1 > eps)) return fail("THE LINE HAS NO LENGTH");
    const glm::dvec2 u1 = (Q1 - P) / len1;
    glm::dvec2 T1, T2, F;

    if (e2.kind == EntityKind::Line) {
        const uint32_t q2 = e2.a == pid ? e2.b : e2.a;
        const glm::dvec2 Q2 = at(q2);
        const double len2 = glm::length(Q2 - P);
        if (!(len2 > eps)) return fail("THE LINE HAS NO LENGTH");
        const glm::dvec2 u2 = (Q2 - P) / len2;
        const double phi = std::acos(std::clamp(glm::dot(u1, u2), -1.0, 1.0));
        if (phi < 1e-6 || phi > kPi - 1e-6) return fail("THE LINES ARE IN LINE");
        const double d = radius / std::tan(0.5 * phi);
        if (!(d < len1 - eps) || !(d < len2 - eps)) return fail("RADIUS DOES NOT FIT");
        T1 = P + u1 * d;
        T2 = P + u2 * d;
        F = P + glm::normalize(u1 + u2) * (radius / std::sin(0.5 * phi));
    } else {
        // A line and an arc: the fillet centre is `radius` off the line on
        // the side the arc leaves to, and on the arc's circle grown (the line
        // heads outside it) or shrunk (inside) by `radius`.
        const glm::dvec2 c = at(e2.c);
        const double R = glm::length(at(e2.a) - c);
        const double sweep = arc_sweep(e2);
        const bool at_start = e2.a == pid;
        const glm::dvec2 w = glm::normalize(perp(P - c)) * (at_start ? 1.0 : -1.0);
        const double turn = cross2(u1, w);
        if (std::fabs(turn) < 1e-9) return fail("THE LINE AND THE ARC ARE ALREADY SMOOTH");
        const double side = turn > 0.0 ? 1.0 : -1.0;
        const bool inside = glm::dot(u1, c - P) > 0.0;
        const double rho = inside ? R - radius : R + radius;
        if (!(rho > eps)) return fail("RADIUS DOES NOT FIT");
        const glm::dvec2 X0 = P + side * radius * perp(u1);
        const glm::dvec2 f = X0 - c;
        const double bq = glm::dot(u1, f), cq = glm::dot(f, f) - rho * rho;
        const double disc = bq * bq - cq;
        if (disc < 0.0) return fail("RADIUS DOES NOT FIT");
        bool found = false;
        for (double t : {-bq - std::sqrt(disc), -bq + std::sqrt(disc)}) {
            if (found || !(t > eps) || !(t < len1 - eps)) continue;
            const glm::dvec2 Fc = X0 + t * u1;
            const glm::dvec2 T = c + R * glm::normalize(Fc - c);
            // The touch point must lie on the arc, between the corner and its far end.
            const double along = at_start ? wrap_2pi(std::atan2(T.y - c.y, T.x - c.x) -
                                                     std::atan2(P.y - c.y, P.x - c.x))
                                          : wrap_2pi(std::atan2(P.y - c.y, P.x - c.x) -
                                                     std::atan2(T.y - c.y, T.x - c.x));
            if (!(along * R > eps) || !(along < sweep - eps / R)) continue;
            T1 = P + t * u1;
            T2 = T;
            F = Fc;
            found = true;
        }
        if (!found) return fail("RADIUS DOES NOT FIT");
    }

    const Sketch before = *this;
    auto relate = [&](RelationKind kind, Ref a, Ref b, double value = 0.0) {
        Relation r;
        r.id = next_relation++;
        r.kind = kind;
        r.a = a;
        r.b = b;
        r.value = value;
        relations.push_back(r);
        return r.id;
    };
    const uint32_t t1 = add_point(T1), t2 = add_point(T2), fc = add_point(F);
    const bool moved1 = e1.a == pid, moved2 = e2.a == pid;
    (moved1 ? entity(e1.id)->a : entity(e1.id)->b) = t1;
    (moved2 ? entity(e2.id)->a : entity(e2.id)->b) = t2;
    const bool ccw = cross2(T1 - F, T2 - F) > 0.0;
    const uint32_t arc = add_arc(fc, ccw ? t1 : t2, ccw ? t2 : t1);
    if (arc == kNone) {
        *this = before;
        return fail("RADIUS DOES NOT FIT");
    }
    // What the two trimmed entities said: lengths become distances to the
    // corner, which stays as a point on both carriers when anything names it.
    bool keep_corner = false;
    for (const Relation& r : relations)
        if (r.a == Ref::point(pid) || r.b == Ref::point(pid) || r.c == Ref::point(pid))
            keep_corner = true;
    for (Relation& r : relations)
        for (const Entity* x : {&e1, &e2})
            if (x->kind == EntityKind::Line && r.kind == RelationKind::Distance &&
                r.a == Ref::entity(x->id) && !r.b.valid()) {
                r.a = Ref::point(x->a == pid ? x->b : x->a);
                r.b = Ref::point(pid);
                keep_corner = true;
            }
    relations.erase(std::remove_if(relations.begin(), relations.end(),
                                   [&](const Relation& r) {
                                       return !holds_after_cut(*this, r, e1.id, moved1) ||
                                              !holds_after_cut(*this, r, e2.id, moved2);
                                   }),
                    relations.end());
    if (keep_corner) {
        relate(RelationKind::Coincident, Ref::point(pid), Ref::entity(e1.id));
        relate(RelationKind::Coincident, Ref::point(pid), Ref::entity(e2.id));
    } else {
        drop_point(this, pid);
    }
    for (uint32_t other : {e1.id, e2.id}) {
        Relation t;
        t.kind = RelationKind::Tangent;
        t.a = Ref::entity(other);
        t.b = Ref::entity(arc);
        tangent_config(*this, t.a, t.b, &t.value, &t.value2);
        t.id = next_relation++;
        relations.push_back(t);
    }
    relate(RelationKind::Radius, Ref::entity(arc), Ref::none(), radius);
    const SolveReport rep = solve();
    if (!rep.ok) {
        *this = before;
        return fail("FILLET WOULD BREAK THE OTHER RELATIONS \xE2\x80\x94 NOT APPLIED");
    }
    if (arc_out) *arc_out = arc;
    return true;
}

// --- geometry queries -----------------------------------------------------------

std::vector<glm::dvec2> Sketch::intersections(const Entity& a, const Entity& b) const {
    std::vector<glm::dvec2> out;
    if (a.id == b.id) return out;
    const double eps = 1e-9 * std::max(1.0, extent());
    const Pieces pa = pieces_of(*this, a), pb = pieces_of(*this, b);
    for (const Piece& x : pa.list)
        for (const Piece& y : pb.list) hit_pieces(pa, x, pb, y, eps, &out);
    return out;
}

double Sketch::distance_to(const Entity& e, const glm::dvec2& p) const {
    const Pieces ps = pieces_of(*this, e);
    double best = 1e300;
    for (const Piece& x : ps.list) best = std::min(best, piece_distance(ps, x, p));
    if (ps.list.empty()) best = glm::length(p - at(e.a));
    return best;
}

double Sketch::arc_sweep(const Entity& e) const {
    if (e.kind != EntityKind::Arc) return 0.0;
    const glm::dvec2 c = at(e.c);
    return ccw_sweep(at(e.a) - c, at(e.b) - c);
}

bool Sketch::spline_bspline(const Entity& e, std::vector<glm::dvec2>* poles,
                            std::vector<double>* knots, std::vector<int>* mults) const {
    return build_spline(*this, e, nullptr, poles, knots, mults);
}

// --- geometry out ------------------------------------------------------------

std::vector<glm::dvec2> Sketch::outline(const Entity& e, bool* closed) const {
    if (closed)
        *closed = e.kind == EntityKind::Circle || e.kind == EntityKind::Slot || closed_spline(e);
    switch (e.kind) {
        case EntityKind::Line:
            return {at(e.a), at(e.b)};
        case EntityKind::Circle: {
            geom::Profile p = geom::make_circle(at(e.a), 2.0 * e.size);
            return p.loops.empty() ? std::vector<glm::dvec2>{} : p.loops[0];
        }
        case EntityKind::Slot: {
            geom::Profile p = geom::make_slot(at(e.a), at(e.b), e.size);
            return p.loops.empty() ? std::vector<glm::dvec2>{} : p.loops[0];
        }
        case EntityKind::Arc: {
            const glm::dvec2 c = at(e.c), va = at(e.a) - c;
            const double r = glm::length(va);
            if (!(r > 0.0)) return {at(e.a), at(e.b)};
            const double a0 = std::atan2(va.y, va.x);
            std::vector<glm::dvec2> pts = geom::arc_points(c, r, a0, a0 + arc_sweep(e));
            pts.front() = at(e.a); // exactly, so chains close
            pts.back() = at(e.b);
            return pts;
        }
        case EntityKind::Spline: {
            Curve3 cv;
            if (!build_spline(*this, e, &cv)) {
                std::vector<glm::dvec2> pts;
                for (uint32_t p : e.pts) pts.push_back(at(p));
                if (closed_spline(e) && !pts.empty()) pts.pop_back();
                return pts;
            }
            std::vector<glm::dvec2> pts;
            sample_curve(cv, 24, &pts);
            if (cv.closed) pts.pop_back();
            else {
                pts.front() = at(e.a);
                pts.back() = at(e.b);
            }
            return pts;
        }
    }
    return {};
}

geom::Profile Sketch::profile(int* open_paths) const {
    geom::Profile out;
    if (open_paths) *open_paths = 0;
    const double tol = 1e-7 * std::max(1.0, extent());

    // Points that are the same place (shared, constrained coincident, or
    // simply drawn onto each other) are one joint.
    std::vector<int> root(points.size());
    std::iota(root.begin(), root.end(), 0);
    auto find = [&](int i) {
        while (root[i] != i) i = root[i] = root[root[i]];
        return i;
    };
    for (size_t i = 0; i < points.size(); ++i)
        for (size_t j = i + 1; j < points.size(); ++j)
            if (glm::length(points[i].p - points[j].p) <= tol) root[find((int)j)] = find((int)i);
    auto pos_of = [&](uint32_t id) -> int {
        for (size_t i = 0; i < points.size(); ++i)
            if (points[i].id == id) return find((int)i);
        return -1;
    };

    // Loops come out in drawing order (the entity that started each one), so
    // "the last loop" means the last thing drawn. Lines, arcs and open
    // splines are segments between joints, each with its polyline from a to b.
    struct Seg {
        int a, b;
        size_t order;
        std::vector<glm::dvec2> path;
        bool used = false;
    };
    std::vector<Seg> segs;
    std::vector<std::pair<size_t, std::vector<glm::dvec2>>> found;
    for (size_t i = 0; i < entities.size(); ++i) {
        const Entity& e = entities[i];
        if (e.construction) continue;
        if (e.kind == EntityKind::Circle) {
            geom::Profile c = geom::make_circle(at(e.a), 2.0 * e.size);
            if (!c.loops.empty()) found.push_back({i, std::move(c.loops[0])});
        } else if (e.kind == EntityKind::Slot) {
            geom::Profile sl = geom::make_slot(at(e.a), at(e.b), e.size);
            if (!sl.loops.empty()) found.push_back({i, std::move(sl.loops[0])});
        } else if (closed_spline(e)) {
            std::vector<glm::dvec2> loop = outline(e);
            if (loop.size() >= 3) found.push_back({i, std::move(loop)});
        } else {
            const int a = pos_of(e.a), b = pos_of(e.b);
            if (a < 0 || b < 0) continue;
            if (a == b) {
                // An arc or spline whose ends meet closes on its own.
                if (e.kind == EntityKind::Line) continue;
                std::vector<glm::dvec2> loop = outline(e);
                if (!loop.empty()) loop.pop_back();
                if (loop.size() >= 3) found.push_back({i, std::move(loop)});
                continue;
            }
            segs.push_back({a, b, i, outline(e)});
        }
    }
    std::vector<int> degree(points.size(), 0);
    for (const Seg& sg : segs) {
        ++degree[sg.a];
        ++degree[sg.b];
    }
    for (size_t start = 0; start < segs.size(); ++start) {
        if (segs[start].used) continue;
        // Walk the chain; it is a loop only if every joint has exactly two segments.
        std::vector<std::pair<size_t, bool>> walk = {{start, true}}; // segment, a->b
        std::vector<int> chain = {segs[start].a, segs[start].b};
        segs[start].used = true;
        const int head = segs[start].a;
        int tail = segs[start].b;
        bool simple = degree[head] == 2 && degree[tail] == 2;
        bool closed = false;
        for (bool grew = true; grew && !closed;) {
            grew = false;
            for (size_t k = 0; k < segs.size(); ++k) {
                Seg& sg = segs[k];
                if (sg.used || (sg.a != tail && sg.b != tail)) continue;
                const bool forward = sg.a == tail;
                const int next = forward ? sg.b : sg.a;
                sg.used = true;
                grew = true;
                simple &= degree[next] == 2;
                walk.push_back({k, forward});
                if (next == head) closed = true;
                else {
                    chain.push_back(next);
                    tail = next;
                }
                break;
            }
        }
        if (closed && simple) {
            std::vector<glm::dvec2> loop;
            for (const auto& [k, forward] : walk) {
                const std::vector<glm::dvec2>& path = segs[k].path;
                if (path.size() < 2) continue;
                if (forward) loop.insert(loop.end(), path.begin(), path.end() - 1);
                else loop.insert(loop.end(), path.rbegin(), path.rend() - 1);
            }
            if (loop.size() >= 3) {
                found.push_back({segs[start].order, std::move(loop)});
                continue;
            }
        }
        // Consume the rest of a branched or open component so it is counted once.
        for (bool grew = true; grew;) {
            grew = false;
            for (Seg& sg : segs) {
                if (sg.used) continue;
                if (std::find(chain.begin(), chain.end(), sg.a) != chain.end() ||
                    std::find(chain.begin(), chain.end(), sg.b) != chain.end()) {
                    sg.used = true;
                    chain.push_back(sg.a);
                    chain.push_back(sg.b);
                    grew = true;
                }
            }
        }
        if (open_paths) ++*open_paths;
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const auto& x, const auto& y) { return x.first < y.first; });
    for (auto& entry : found) out.loops.push_back(std::move(entry.second));
    return out;
}

// --- text -------------------------------------------------------------------

namespace {
char kind_letter(EntityKind k) {
    switch (k) {
        case EntityKind::Line: return 'L';
        case EntityKind::Circle: return 'C';
        case EntityKind::Slot: return 'S';
        case EntityKind::Arc: return 'A';
        case EntityKind::Spline: return 'N';
    }
    return '?';
}
} // namespace

std::string ref_label(const Sketch& s, Ref r) {
    if (r.type == Ref::Type::Point)
        return r.id == kOrigin ? std::string("O") : "P" + std::to_string(r.id);
    if (r.type == Ref::Type::Entity) {
        const Entity* e = s.entity(r.id);
        return std::string(1, e ? kind_letter(e->kind) : '?') + std::to_string(r.id);
    }
    return "";
}

bool parse_ref(const Sketch& s, const std::string& token, Ref* out) {
    if (token.empty()) return false;
    const std::string t = lower(token);
    if (t == "o" || t == "origin") {
        *out = Ref::point(kOrigin);
        return true;
    }
    const char letter = t[0];
    if (t.size() < 2) return false;
    char* tail = nullptr;
    const unsigned long id = std::strtoul(t.c_str() + 1, &tail, 10);
    if (!tail || *tail || id == 0 || id > 0xfffffffeul) return false;
    if (letter == 'p') {
        if (!s.point((uint32_t)id)) return false;
        *out = Ref::point((uint32_t)id);
        return true;
    }
    const Entity* e = s.entity((uint32_t)id);
    if (!e) return false;
    if (letter != (char)std::tolower((unsigned char)kind_letter(e->kind))) return false;
    *out = Ref::entity((uint32_t)id);
    return true;
}

std::string format_relation(const Sketch& s, const Relation& r, double unit_scale) {
    std::string out = relation_word(r.kind);
    out += " " + ref_label(s, r.a);
    if (r.b.valid()) out += " " + ref_label(s, r.b);
    if (r.c.valid()) out += " " + ref_label(s, r.c);
    if (is_dimension(r.kind)) {
        const double shown = r.kind == RelationKind::Angle ? r.value : r.value / unit_scale;
        out += " " + trim_number(shown);
    }
    if (r.kind == RelationKind::Fix)
        out += " " + trim_number(r.value / unit_scale) + " " + trim_number(r.value2 / unit_scale);
    return out;
}

std::string format_entity(const Sketch& s, const Entity& e, double unit_scale) {
    std::string out = ref_label(s, Ref::entity(e.id));
    auto pt = [&](uint32_t id) { return ref_label(s, Ref::point(id)); };
    switch (e.kind) {
        case EntityKind::Line:
            out += " line " + pt(e.a) + " " + pt(e.b) + " " +
                   trim_number(glm::length(s.at(e.b) - s.at(e.a)) / unit_scale);
            break;
        case EntityKind::Circle:
            out += " circle " + pt(e.a) + " dia " + trim_number(2.0 * e.size / unit_scale);
            break;
        case EntityKind::Slot:
            out += " slot " + pt(e.a) + " " + pt(e.b) + " width " +
                   trim_number(e.size / unit_scale);
            break;
        case EntityKind::Arc:
            out += " arc " + pt(e.a) + " " + pt(e.b) + " centre " + pt(e.c) + " radius " +
                   trim_number(glm::length(s.at(e.a) - s.at(e.c)) / unit_scale);
            break;
        case EntityKind::Spline:
            out += " spline";
            for (uint32_t p : e.pts) out += " " + pt(p);
            break;
    }
    if (e.construction) out += " ref";
    return out;
}

bool parse_relation(const Sketch& s, const std::string& text, double unit_scale,
                    Relation* out, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    std::vector<std::string> tokens;
    std::string cur;
    for (char ch : text) {
        if (std::isspace((unsigned char)ch) || ch == ',' || ch == '=') {
            if (!cur.empty()) tokens.push_back(cur);
            cur.clear();
        } else cur.push_back(ch);
    }
    if (!cur.empty()) tokens.push_back(cur);
    if (tokens.empty()) return fail("TYPE A RELATION, E.G. DISTANCE L1 40");

    struct Word { const char* w; RelationKind k; };
    static const Word words[] = {
        {"coincident", RelationKind::Coincident}, {"co", RelationKind::Coincident},
        {"horizontal", RelationKind::Horizontal}, {"h", RelationKind::Horizontal},
        {"vertical", RelationKind::Vertical},     {"v", RelationKind::Vertical},
        {"parallel", RelationKind::Parallel},     {"par", RelationKind::Parallel},
        {"perpendicular", RelationKind::Perpendicular}, {"perp", RelationKind::Perpendicular},
        {"equal", RelationKind::Equal},           {"eq", RelationKind::Equal},
        {"distance", RelationKind::Distance},     {"dist", RelationKind::Distance},
        {"d", RelationKind::Distance},            {"length", RelationKind::Distance},
        {"dx", RelationKind::DistanceX},          {"dy", RelationKind::DistanceY},
        {"angle", RelationKind::Angle},           {"ang", RelationKind::Angle},
        {"diameter", RelationKind::Diameter},     {"dia", RelationKind::Diameter},
        {"radius", RelationKind::Radius},         {"rad", RelationKind::Radius},
        {"r", RelationKind::Radius},
        {"tangent", RelationKind::Tangent},       {"tan", RelationKind::Tangent},
        {"concentric", RelationKind::Concentric}, {"conc", RelationKind::Concentric},
        {"midpoint", RelationKind::Midpoint},     {"mid", RelationKind::Midpoint},
        {"symmetric", RelationKind::Symmetric},   {"sym", RelationKind::Symmetric},
        {"fix", RelationKind::Fix},
        {"collinear", RelationKind::Collinear},   {"col", RelationKind::Collinear},
    };
    const std::string head = lower(tokens[0]);
    const Word* word = nullptr;
    for (const Word& w : words)
        if (head == w.w) word = &w;
    if (!word) return fail("UNKNOWN RELATION \xE2\x80\x94 TRY DISTANCE, DX, DY, ANGLE, DIAMETER, "
                           "RADIUS, HORIZONTAL, VERTICAL, PARALLEL, PERPENDICULAR, EQUAL, "
                           "COINCIDENT, TANGENT, CONCENTRIC, MIDPOINT, SYMMETRIC, FIX, COLLINEAR");
    Relation r;
    r.kind = word->k;
    const int max_refs = r.kind == RelationKind::Symmetric ? 3 : 2;
    const int max_values = r.kind == RelationKind::Fix ? 2 : is_dimension(r.kind) ? 1 : 0;
    std::vector<double> values;
    int refs = 0;
    for (size_t i = 1; i < tokens.size(); ++i) {
        Ref ref;
        if (parse_ref(s, tokens[i], &ref)) {
            if (!values.empty() || refs >= max_refs) return fail("TOO MANY NAMES");
            (refs == 0 ? r.a : refs == 1 ? r.b : r.c) = ref;
            ++refs;
            continue;
        }
        char* tail = nullptr;
        const double v = std::strtod(tokens[i].c_str(), &tail);
        if (!tail || *tail || tail == tokens[i].c_str() || !std::isfinite(v))
            return fail("CANNOT READ \"" + tokens[i] + "\"");
        if (max_values == 0) return fail("THIS RELATION TAKES NO VALUE");
        if ((int)values.size() >= max_values) return fail("CANNOT READ \"" + tokens[i] + "\"");
        values.push_back(v);
    }
    if (refs == 0) return fail("NAME AN ENTITY, E.G. L1 OR C2");
    normalize_order(s, &r, false);
    if (r.kind == RelationKind::Fix) {
        if (values.size() == 1) return fail("FIX TAKES X AND Y");
        if (values.empty()) fill_values(s, &r);
        else {
            r.value = values[0] * unit_scale;
            r.value2 = values[1] * unit_scale;
        }
    } else if (r.kind == RelationKind::Tangent) {
        fill_values(s, &r);
    } else if (is_dimension(r.kind)) {
        if (values.empty()) r.value = s.measure(r.kind, r.a, r.b);
        else r.value = r.kind == RelationKind::Angle ? values[0] : values[0] * unit_scale;
    }
    std::string why;
    if (!s.check(r, &why)) return fail(why);
    *out = r;
    return true;
}

std::vector<Relation> candidates(const Sketch& s, Ref a, Ref b) {
    std::vector<Relation> out;
    auto offer = [&](RelationKind kind, Ref x, Ref y) {
        Relation r;
        r.kind = kind;
        r.a = x;
        r.b = y;
        if (has_relation(s, r)) return;
        fill_values(s, &r);
        // A zero length, size or angle is not a dimension worth offering; a
        // zero X or Y offset (two aligned points) is.
        const bool offset = kind == RelationKind::DistanceX || kind == RelationKind::DistanceY;
        if (is_dimension(kind) && !offset && !(r.value > 0.0)) return;
        if (!s.check(r, nullptr)) return;
        out.push_back(r);
    };
    const Entity* ea = as_entity(s, a);
    const Entity* eb = as_entity(s, b);
    const Ref origin = Ref::point(kOrigin);
    const Ref none = Ref::none();

    if (!b.valid()) {
        if (line_like(ea)) {
            Relation h, v;
            h.kind = RelationKind::Horizontal;
            v.kind = RelationKind::Vertical;
            h.a = v.a = a;
            const bool fixed_dir = has_relation(s, h) || has_relation(s, v);
            if (!fixed_dir) {
                offer(RelationKind::Horizontal, a, none);
                offer(RelationKind::Vertical, a, none);
            }
            offer(RelationKind::Distance, a, none);
        }
        if (ea && sized_kind(ea->kind) && !sized_already(s, a))
            offer(ea->kind == EntityKind::Arc ? RelationKind::Radius : RelationKind::Diameter, a,
                  none);
        if (is_round(ea)) {
            offer(RelationKind::DistanceX, origin, a);
            offer(RelationKind::DistanceY, origin, a);
            if (centre_id(*ea) != kOrigin)
                offer(RelationKind::Coincident, Ref::point(centre_id(*ea)), origin);
        }
        if (a.type == Ref::Type::Point && a.id != kOrigin && s.point(a.id)) {
            offer(RelationKind::DistanceX, origin, a);
            offer(RelationKind::DistanceY, origin, a);
            offer(RelationKind::Coincident, a, origin);
            offer(RelationKind::Fix, a, none);
        }
        return out;
    }

    const bool a_line = line_like(ea), b_line = line_like(eb);
    const bool a_round = is_round(ea), b_round = is_round(eb);
    const bool a_point = as_point(s, a) != kNone, b_point = as_point(s, b) != kNone;
    if (a_line && b_line) {
        offer(RelationKind::Parallel, a, b);
        offer(RelationKind::Perpendicular, a, b);
        offer(RelationKind::Collinear, a, b);
        offer(RelationKind::Equal, a, b);
        offer(RelationKind::Distance, a, b);
        offer(RelationKind::Angle, a, b);
    } else if ((a_line && b_round) || (a_round && b_line)) {
        const Ref l = a_line ? a : b, c = a_line ? b : a;
        offer(RelationKind::Tangent, l, c);
        offer(RelationKind::Distance, c, l);
        offer(RelationKind::Coincident, c, l);
    } else if (a_round && b_round) {
        offer(RelationKind::Tangent, a, b);
        offer(RelationKind::Concentric, a, b);
        offer(RelationKind::Equal, a, b);
        offer(RelationKind::Distance, a, b);
        offer(RelationKind::DistanceX, a, b);
        offer(RelationKind::DistanceY, a, b);
        offer(RelationKind::Horizontal, a, b);
        offer(RelationKind::Vertical, a, b);
    } else if (a_point && b_point) {
        offer(RelationKind::Coincident, a, b);
        if (ea && ea->kind == EntityKind::Arc) offer(RelationKind::Midpoint, b, a);
        if (eb && eb->kind == EntityKind::Arc) offer(RelationKind::Midpoint, a, b);
        offer(RelationKind::Distance, a, b);
        offer(RelationKind::DistanceX, a, b);
        offer(RelationKind::DistanceY, a, b);
        offer(RelationKind::Horizontal, a, b);
        offer(RelationKind::Vertical, a, b);
    } else if ((a_point && b_line) || (a_line && b_point)) {
        const Ref p = a_point ? a : b, l = a_point ? b : a;
        offer(RelationKind::Distance, p, l);
        offer(RelationKind::Coincident, p, l);
        offer(RelationKind::Midpoint, p, l);
    }
    return out;
}

bool relation_for(const Sketch& s, RelationKind kind, const std::vector<Ref>& sel, Relation* out) {
    if (!out || sel.empty() || sel.size() > 3) return false;
    for (size_t i = 0; i < sel.size(); ++i) {
        const Ref x = sel[i];
        if (x.type == Ref::Type::Point ? !s.point(x.id)
            : x.type == Ref::Type::Entity ? !s.entity(x.id)
                                          : true)
            return false;
        for (size_t j = 0; j < i; ++j)
            if (sel[j] == x) return false;
    }
    auto ent = [&](Ref x) { return as_entity(s, x); };
    auto is_line = [&](Ref x) { return as_line(s, x) != nullptr; };
    auto is_ring = [&](Ref x) { return as_round(s, x) != nullptr; };
    auto is_pt = [&](Ref x) { return plain_point(s, x); };
    auto is_ptlike = [&](Ref x) { return as_point(s, x) != kNone; };
    auto is = [&](Ref x, EntityKind k) { return ent(x) && ent(x)->kind == k; };
    const size_t n = sel.size();
    Relation r;
    r.kind = kind;
    bool ok = false;
    auto pick2 = [&](auto&& first_ok, auto&& second_ok) {
        for (int k = 0; k < 2 && !ok; ++k)
            if (first_ok(sel[(size_t)k]) && second_ok(sel[(size_t)(1 - k)])) {
                r.a = sel[(size_t)k];
                r.b = sel[(size_t)(1 - k)];
                ok = true;
            }
    };
    switch (kind) {
        case RelationKind::Coincident:
            if (n != 2) break;
            pick2(is_pt, [&](Ref y) { return is_pt(y) || is_line(y) || is_ring(y); });
            if (!ok) pick2(is_ring, is_line); // a centre on a line
            break;
        case RelationKind::Horizontal:
        case RelationKind::Vertical:
            if (n == 1 && is_line(sel[0])) {
                r.a = sel[0];
                ok = true;
            } else if (n == 2 && is_ptlike(sel[0]) && is_ptlike(sel[1])) {
                r.a = sel[0];
                r.b = sel[1];
                ok = true;
            }
            break;
        case RelationKind::Parallel:
        case RelationKind::Perpendicular:
        case RelationKind::Collinear:
        case RelationKind::Angle:
            if (n == 2 && is_line(sel[0]) && is_line(sel[1])) {
                r.a = sel[0];
                r.b = sel[1];
                ok = true;
            }
            break;
        case RelationKind::Equal:
            if (n == 2 && ((is(sel[0], EntityKind::Line) && is(sel[1], EntityKind::Line)) ||
                           (is_ring(sel[0]) && is_ring(sel[1])) ||
                           (is(sel[0], EntityKind::Slot) && is(sel[1], EntityKind::Slot)))) {
                r.a = sel[0];
                r.b = sel[1];
                ok = true;
            }
            break;
        case RelationKind::Distance:
            if (n == 1 && is_line(sel[0])) {
                r.a = sel[0];
                ok = true;
            } else if (n == 2) {
                if (is_ptlike(sel[0]) && is_ptlike(sel[1])) {
                    r.a = sel[0];
                    r.b = sel[1];
                    ok = true;
                } else if (is_line(sel[0]) && is_line(sel[1])) {
                    r.a = sel[0];
                    r.b = sel[1];
                    ok = true;
                } else {
                    pick2(is_ptlike, is_line);
                }
            }
            break;
        case RelationKind::DistanceX:
        case RelationKind::DistanceY:
            if (n == 1 && is_ptlike(sel[0]) && !(sel[0] == Ref::point(kOrigin))) {
                r.a = Ref::point(kOrigin);
                r.b = sel[0];
                ok = true;
            } else if (n == 2 && is_ptlike(sel[0]) && is_ptlike(sel[1])) {
                r.a = sel[0];
                r.b = sel[1];
                ok = true;
            }
            break;
        case RelationKind::Diameter:
        case RelationKind::Radius:
            if (n == 1 && ent(sel[0]) && sized_kind(ent(sel[0])->kind) && !sized_already(s, sel[0])) {
                r.a = sel[0];
                ok = true;
            }
            break;
        case RelationKind::Tangent:
            if (n != 2) break;
            pick2(is_line, is_ring);
            if (!ok && is_ring(sel[0]) && is_ring(sel[1])) {
                r.a = sel[0];
                r.b = sel[1];
                ok = true;
            }
            break;
        case RelationKind::Concentric:
            if (n == 2 && is_ring(sel[0]) && is_ring(sel[1])) {
                r.a = sel[0];
                r.b = sel[1];
                ok = true;
            }
            break;
        case RelationKind::Midpoint:
            if (n != 2) break;
            pick2([&](Ref x) { return is_pt(x) || is(x, EntityKind::Circle); },
                  [&](Ref y) { return is_line(y) || is(y, EntityKind::Arc); });
            break;
        case RelationKind::Symmetric: {
            if (n != 3) break;
            int line_at = -1, lines = 0;
            for (size_t i = 0; i < 3; ++i)
                if (is_line(sel[i])) {
                    line_at = (int)i;
                    ++lines;
                }
            if (lines != 1) break;
            std::vector<Ref> pts;
            for (size_t i = 0; i < 3; ++i)
                if ((int)i != line_at) pts.push_back(sel[i]);
            if (!is_ptlike(pts[0]) || !is_ptlike(pts[1])) break;
            r.a = pts[0];
            r.b = pts[1];
            r.c = sel[(size_t)line_at];
            ok = true;
            break;
        }
        case RelationKind::Fix:
            if (n == 1 && is_pt(sel[0]) && sel[0].id != kOrigin) {
                r.a = sel[0];
                ok = true;
            }
            break;
    }
    if (!ok) return false;
    fill_values(s, &r);
    const bool offset = kind == RelationKind::DistanceX || kind == RelationKind::DistanceY;
    if (is_dimension(kind) && !offset && !(r.value > 0.0)) return false;
    if (!s.check(r, nullptr) || has_relation(s, r)) return false;
    *out = r;
    return true;
}

} // namespace photon::sketch
