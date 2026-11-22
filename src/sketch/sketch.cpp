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

double cross2(const glm::dvec2& a, const glm::dvec2& b) { return a.x * b.y - a.y * b.x; }

bool line_like(const Entity* e) {
    return e && (e->kind == EntityKind::Line || e->kind == EntityKind::Slot);
}

// A point reference, or the centre of a circle named in its place.
uint32_t as_point(const Sketch& s, Ref r) {
    if (r.type == Ref::Type::Point) return s.point(r.id) ? r.id : kNone;
    if (r.type == Ref::Type::Entity) {
        const Entity* e = s.entity(r.id);
        if (e && e->kind == EntityKind::Circle) return e->a;
    }
    return kNone;
}

const Entity* as_line(const Sketch& s, Ref r) {
    if (r.type != Ref::Type::Entity) return nullptr;
    const Entity* e = s.entity(r.id);
    return line_like(e) ? e : nullptr;
}

const Entity* as_kind(const Sketch& s, Ref r, EntityKind kind) {
    if (r.type != Ref::Type::Entity) return nullptr;
    const Entity* e = s.entity(r.id);
    return e && e->kind == kind ? e : nullptr;
}

// ---------------------------------------------------------------------------
// Compiled relation: indices resolved once per solve, side signs frozen from
// the geometry the solve starts from so a dimension never jumps to the mirror
// solution on its own.
// ---------------------------------------------------------------------------
enum class Form : uint8_t {
    CoincidentPP, CoincidentPL, Horizontal, Vertical, Parallel, Perpendicular,
    EqualLL, EqualSize, DistancePP, DistancePL, DistanceX, DistanceY, Angle,
    SizeLinear, // scale * size - value (diameter / radius of circles and slots)
};

struct Compiled {
    Form form = Form::CoincidentPP;
    int p[4] = {-1, -1, -1, -1}; // positions in Sketch::points
    int s[2] = {-1, -1};         // positions in the size-unknown block
    double value = 0.0;
    double sign = 1.0;
    double scale = 1.0;
    int rows = 1;
};

struct System {
    const Sketch* sk = nullptr;
    std::vector<int> point_pos;  // id -> position (dense by id), -1 if absent
    std::vector<int> entity_pos; // id -> position
    std::vector<int> size_slot;  // entity position -> size unknown slot, -1
    int n_points = 0;            // including the origin
    int n_sizes = 0;
    std::vector<Compiled> rel;
    int unknowns() const { return 2 * (n_points - 1) + n_sizes; }

    glm::dvec2 pt(const double* x, int pos) const {
        if (pos <= 0) return {0.0, 0.0}; // origin (or unresolved: treated as origin)
        return {x[2 * (pos - 1)], x[2 * (pos - 1) + 1]};
    }
    double size(const double* x, int slot) const {
        return x[2 * (n_points - 1) + slot];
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

// Residuals of one relation, all in millimetre-like units so one tolerance
// governs them (angular terms are scaled by the geometric mean line length).
int residual(const System& sy, const Compiled& c, const double* x, double* out) {
    const glm::dvec2 a = sy.pt(x, c.p[0]), b = sy.pt(x, c.p[1]);
    const glm::dvec2 e = sy.pt(x, c.p[2]), f = sy.pt(x, c.p[3]);
    switch (c.form) {
        case Form::CoincidentPP:
            out[0] = b.x - a.x;
            out[1] = b.y - a.y;
            return 2;
        case Form::CoincidentPL: {
            const glm::dvec2 d = e - b;
            out[0] = cross2(d, a - b) / std::max(glm::length(d), 1e-12);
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
            out[0] = c.sign * cross2(d, a - b) / std::max(glm::length(d), 1e-12) - c.value;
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
    }
    return 0;
}

bool compile_one(const Sketch& s, const System& sy, const Relation& r, Compiled* out) {
    auto pos = [&](uint32_t id) -> int {
        return id < sy.point_pos.size() ? sy.point_pos[id] : -1;
    };
    auto epos = [&](const Entity* e) -> int {
        return e && e->id < sy.entity_pos.size() ? sy.entity_pos[e->id] : -1;
    };
    Compiled c;
    const uint32_t pa = as_point(s, r.a), pb = as_point(s, r.b);
    const Entity* la = as_line(s, r.a);
    const Entity* lb = as_line(s, r.b);
    auto set_line = [&](int at, const Entity* e) {
        c.p[at] = pos(e->a);
        c.p[at + 1] = pos(e->b);
    };
    auto side = [&](double v) { return v < 0.0 ? -1.0 : 1.0; };
    const double flip = r.value < 0.0 ? -1.0 : 1.0; // typed negative: other side

    switch (r.kind) {
        case RelationKind::Coincident:
            if (pa != kNone && pb != kNone) {
                c.form = Form::CoincidentPP; c.rows = 2;
                c.p[0] = pos(pa); c.p[1] = pos(pb);
            } else if (pa != kNone && lb) {
                c.form = Form::CoincidentPL;
                c.p[0] = pos(pa); set_line(1, lb);
            } else if (pb != kNone && la) {
                c.form = Form::CoincidentPL;
                c.p[0] = pos(pb); set_line(1, la);
            } else return false;
            break;
        case RelationKind::Horizontal:
        case RelationKind::Vertical:
            c.form = r.kind == RelationKind::Horizontal ? Form::Horizontal : Form::Vertical;
            if (la && !r.b.valid()) set_line(0, la);
            else if (pa != kNone && pb != kNone) { c.p[0] = pos(pa); c.p[1] = pos(pb); }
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
            const Entity* ea = r.a.type == Ref::Type::Entity ? s.entity(r.a.id) : nullptr;
            const Entity* eb = r.b.type == Ref::Type::Entity ? s.entity(r.b.id) : nullptr;
            if (!ea || !eb || ea->kind != eb->kind || ea->kind == EntityKind::Line) return false;
            c.form = Form::EqualSize;
            c.s[0] = sy.size_slot[epos(ea)];
            c.s[1] = sy.size_slot[epos(eb)];
            break;
        }
        case RelationKind::Distance:
            c.value = std::fabs(r.value);
            if (la && !r.b.valid()) {
                c.form = Form::DistancePP;
                set_line(0, la);
            } else if (pa != kNone && pb != kNone) {
                c.form = Form::DistancePP;
                c.p[0] = pos(pa); c.p[1] = pos(pb);
            } else {
                // point-line, or line-line measured from the first line's start.
                const Entity* line = nullptr;
                uint32_t point = kNone;
                if (pa != kNone && lb) { point = pa; line = lb; }
                else if (pb != kNone && la) { point = pb; line = la; }
                else if (la && lb) { point = la->a; line = lb; }
                else return false;
                c.form = Form::DistancePL;
                c.p[0] = pos(point); set_line(1, line);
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
            c.p[0] = pos(pa); c.p[1] = pos(pb);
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
            const Entity* e = r.a.type == Ref::Type::Entity ? s.entity(r.a.id) : nullptr;
            if (!e || e->kind == EntityKind::Line) return false;
            c.form = Form::SizeLinear;
            c.s[0] = sy.size_slot[epos(e)];
            const bool dia = r.kind == RelationKind::Diameter;
            // Circle size is its radius; slot size is its full width.
            c.scale = e->kind == EntityKind::Circle ? (dia ? 2.0 : 1.0) : (dia ? 1.0 : 0.5);
            c.value = r.value;
            break;
        }
    }
    // Every point a form reads must resolve; an unresolved one would silently
    // read as the origin.
    int need = 0;
    switch (c.form) {
        case Form::CoincidentPP: case Form::Horizontal: case Form::Vertical:
        case Form::DistancePP: case Form::DistanceX: case Form::DistanceY: need = 2; break;
        case Form::CoincidentPL: case Form::DistancePL: need = 3; break;
        case Form::Parallel: case Form::Perpendicular: case Form::EqualLL:
        case Form::Angle: need = 4; break;
        case Form::EqualSize: need = 0; if (c.s[0] < 0 || c.s[1] < 0) return false; break;
        case Form::SizeLinear: need = 0; if (c.s[0] < 0) return false; break;
    }
    for (int k = 0; k < need; ++k)
        if (c.p[k] < 0) return false;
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
        if (s.entities[i].kind != EntityKind::Line) sy.size_slot[i] = sy.n_sizes++;
    }
    sy.rel.reserve(s.relations.size());
    for (const Relation& r : s.relations) {
        Compiled c;
        if (compile_one(s, sy, r, &c)) sy.rel.push_back(c);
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
    for (const Compiled& c : sy.rel) row += residual(sy, c, x.data(), r->data() + row);
}

// Dense Jacobian by central differences, touching only the unknowns each
// relation depends on.
void jacobian(const System& sy, std::vector<double>& x, double h,
              std::vector<double>* J, int m, int n) {
    J->assign((size_t)m * n, 0.0);
    int row = 0;
    double lo[2], hi[2];
    for (const Compiled& c : sy.rel) {
        int deps[10];
        int nd = 0;
        for (int k = 0; k < 4; ++k)
            if (c.p[k] > 0) {
                deps[nd++] = 2 * (c.p[k] - 1);
                deps[nd++] = 2 * (c.p[k] - 1) + 1;
            }
        for (int k = 0; k < 2; ++k)
            if (c.s[k] >= 0) deps[nd++] = 2 * (sy.n_points - 1) + c.s[k];
        for (int d = 0; d < nd; ++d) {
            const int j = deps[d];
            bool seen = false;
            for (int q = 0; q < d; ++q) seen |= deps[q] == j;
            if (seen) continue;
            const double keep = x[j];
            x[j] = keep + h;
            residual(sy, c, x.data(), hi);
            x[j] = keep - h;
            residual(sy, c, x.data(), lo);
            x[j] = keep;
            for (int k = 0; k < c.rows; ++k)
                (*J)[(size_t)(row + k) * n + j] = (hi[k] - lo[k]) / (2.0 * h);
        }
        row += c.rows;
    }
}

// Solve the symmetric positive definite system A y = b in place (Cholesky).
bool cholesky_solve(std::vector<double>& A, std::vector<double>& b, int m) {
    for (int j = 0; j < m; ++j) {
        double d = A[(size_t)j * m + j];
        for (int k = 0; k < j; ++k) d -= A[(size_t)j * m + k] * A[(size_t)j * m + k];
        if (!(d > 0.0) || !std::isfinite(d)) return false;
        d = std::sqrt(d);
        A[(size_t)j * m + j] = d;
        for (int i = j + 1; i < m; ++i) {
            double v = A[(size_t)i * m + j];
            for (int k = 0; k < j; ++k) v -= A[(size_t)i * m + k] * A[(size_t)j * m + k];
            A[(size_t)i * m + j] = v / d;
        }
    }
    for (int i = 0; i < m; ++i) {
        double v = b[i];
        for (int k = 0; k < i; ++k) v -= A[(size_t)i * m + k] * b[k];
        b[i] = v / A[(size_t)i * m + i];
    }
    for (int i = m - 1; i >= 0; --i) {
        double v = b[i];
        for (int k = i + 1; k < m; ++k) v -= A[(size_t)k * m + i] * b[k];
        b[i] = v / A[(size_t)i * m + i];
    }
    return true;
}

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

bool same_refs(const Relation& x, RelationKind kind, Ref a, Ref b) {
    return x.kind == kind && ((x.a == a && x.b == b) || (x.a == b && x.b == a));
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
    auto names = [&](const Relation& r) {
        return (r.a.type == Ref::Type::Entity && r.a.id == id) ||
               (r.b.type == Ref::Type::Entity && r.b.id == id);
    };
    relations.erase(std::remove_if(relations.begin(), relations.end(), names),
                    relations.end());
    // Drop the entity's points when no other entity still uses them.
    for (uint32_t pid : {gone.a, gone.b}) {
        if (pid == kNone || pid == kOrigin) continue;
        bool used = false;
        for (const Entity& e : entities) used |= e.a == pid || e.b == pid;
        if (used) continue;
        relations.erase(std::remove_if(relations.begin(), relations.end(),
                                       [&](const Relation& r) {
                                           return (r.a.type == Ref::Type::Point && r.a.id == pid) ||
                                                  (r.b.type == Ref::Type::Point && r.b.id == pid);
                                       }),
                        relations.end());
        points.erase(std::remove_if(points.begin(), points.end(),
                                    [&](const Point& p) { return p.id == pid; }),
                     points.end());
    }
    return true;
}

bool Sketch::check(const Relation& r, std::string* error) const {
    auto fail = [&](const char* why) {
        if (error) *error = why;
        return false;
    };
    if (!std::isfinite(r.value)) return fail("VALUE MUST BE FINITE");
    const uint32_t pa = as_point(*this, r.a), pb = as_point(*this, r.b);
    const Entity* la = as_line(*this, r.a);
    const Entity* lb = as_line(*this, r.b);
    const Entity* ea = r.a.type == Ref::Type::Entity ? entity(r.a.id) : nullptr;
    const Entity* eb = r.b.type == Ref::Type::Entity ? entity(r.b.id) : nullptr;
    if (r.a.type == Ref::Type::Point && !point(r.a.id)) return fail("NO SUCH POINT");
    if (r.b.type == Ref::Type::Point && !point(r.b.id)) return fail("NO SUCH POINT");
    if (r.a.type == Ref::Type::Entity && !ea) return fail("NO SUCH ENTITY");
    if (r.b.type == Ref::Type::Entity && !eb) return fail("NO SUCH ENTITY");
    if (!r.a.valid()) return fail("NAME WHAT THE RELATION APPLIES TO");
    if (r.a == r.b) return fail("NAME TWO DIFFERENT THINGS");

    switch (r.kind) {
        case RelationKind::Coincident:
            if (pa != kNone && pb != kNone) return pa != pb ? true : fail("SAME POINT");
            if ((pa != kNone && lb) || (pb != kNone && la)) return true;
            return fail("COINCIDENT NEEDS TWO POINTS OR A POINT AND A LINE");
        case RelationKind::Horizontal:
        case RelationKind::Vertical:
            if (la && !r.b.valid()) return true;
            if (pa != kNone && pb != kNone && pa != pb) return true;
            return fail("NEEDS ONE LINE OR TWO POINTS");
        case RelationKind::Parallel:
        case RelationKind::Perpendicular:
            return la && lb ? true : fail("NEEDS TWO LINES");
        case RelationKind::Equal:
            if (ea && eb && ea->kind == eb->kind) return true;
            return fail("EQUAL NEEDS TWO LINES, TWO CIRCLES OR TWO SLOTS");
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
            if (!ea || ea->kind == EntityKind::Line || r.b.valid())
                return fail("NEEDS ONE CIRCLE OR SLOT");
            return r.value > 0.0 ? true : fail("SIZE MUST BE POSITIVE");
    }
    return fail("UNKNOWN RELATION");
}

double Sketch::measure(RelationKind kind, Ref a, Ref b) const {
    const uint32_t pa = as_point(*this, a), pb = as_point(*this, b);
    const Entity* la = as_line(*this, a);
    const Entity* lb = as_line(*this, b);
    const Entity* ea = a.type == Ref::Type::Entity ? entity(a.id) : nullptr;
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
            return ea->kind == EntityKind::Circle ? 2.0 * ea->size
                   : ea->kind == EntityKind::Slot ? ea->size : 0.0;
        case RelationKind::Radius:
            if (!ea) return 0.0;
            return ea->kind == EntityKind::Circle ? ea->size
                   : ea->kind == EntityKind::Slot ? 0.5 * ea->size : 0.0;
        default:
            return 0.0;
    }
}

void Sketch::bounds(glm::dvec2* lo, glm::dvec2* hi) const {
    glm::dvec2 a(0.0), b(0.0);
    for (const Point& p : points) {
        a = glm::min(a, p.p);
        b = glm::max(b, p.p);
    }
    for (const Entity& e : entities) {
        if (e.kind == EntityKind::Line) continue;
        const double r = e.kind == EntityKind::Circle ? e.size : 0.5 * e.size;
        for (uint32_t pid : {e.a, e.kind == EntityKind::Slot ? e.b : e.a}) {
            a = glm::min(a, at(pid) - glm::dvec2(r));
            b = glm::max(b, at(pid) + glm::dvec2(r));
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
    if ((int)sy.rel.size() != (int)relations.size()) {
        rep.detail = "a relation no longer resolves";
        return rep;
    }
    const double scale = std::max(1.0, extent());
    const double tol = 1e-9 * scale;
    const double h = 1e-7 * scale;

    std::vector<double> x = pack(*this, sy), r, rn, xn((size_t)n), J, A, y;
    eval(sy, x, &r);
    double lambda = 1e-12;
    bool converged = max_abs(r) <= tol;
    int it = 0;
    for (; it < 100 && !converged && m > 0 && n > 0; ++it) {
        jacobian(sy, x, h, &J, m, n);
        // A = J J^T (m x m). The minimum-norm step is dx = J^T (A + lambda I)^-1 (-r).
        A.assign((size_t)m * m, 0.0);
        double diag = 0.0;
        for (int i = 0; i < m; ++i)
            for (int k = 0; k <= i; ++k) {
                double v = 0.0;
                for (int j = 0; j < n; ++j) v += J[(size_t)i * n + j] * J[(size_t)k * n + j];
                A[(size_t)i * m + k] = A[(size_t)k * m + i] = v;
                if (i == k) diag = std::max(diag, v);
            }
        diag = std::max(diag, 1e-12);
        bool accepted = false;
        for (int attempt = 0; attempt < 16 && !accepted; ++attempt) {
            std::vector<double> M = A;
            for (int i = 0; i < m; ++i) M[(size_t)i * m + i] += lambda * diag;
            y.assign((size_t)m, 0.0);
            for (int i = 0; i < m; ++i) y[i] = -r[i];
            if (!cholesky_solve(M, y, m)) {
                lambda = std::max(lambda * 100.0, 1e-9);
                continue;
            }
            bool finite = true;
            for (int j = 0; j < n; ++j) {
                double dx = 0.0;
                for (int i = 0; i < m; ++i) dx += J[(size_t)i * n + j] * y[i];
                xn[j] = x[j] + dx;
                finite &= std::isfinite(xn[j]);
            }
            if (!finite) {
                lambda = std::max(lambda * 100.0, 1e-9);
                continue;
            }
            eval(sy, xn, &rn);
            if (max_abs(rn) <= tol || norm2(rn) < norm2(r) * (1.0 - 1e-6)) {
                x = xn;
                r = rn;
                lambda = std::max(lambda * 0.1, 1e-14);
                accepted = true;
            } else {
                lambda = std::max(lambda * 10.0, 1e-9);
            }
        }
        converged = max_abs(r) <= tol;
        if (!accepted) break;
    }
    rep.iterations = it;
    rep.residual = max_abs(r);

    if (!converged) {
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
    // Point first, so point-line relations read one way.
    if (r.a.type == Ref::Type::Entity && r.b.type == Ref::Type::Point &&
        (r.kind == RelationKind::Coincident || r.kind == RelationKind::Distance))
        std::swap(r.a, r.b);
    if (is_dimension(r.kind) && r.value == 0.0 && r.kind != RelationKind::DistanceX &&
        r.kind != RelationKind::DistanceY && r.kind != RelationKind::Angle)
        r.value = measure(r.kind, r.a, r.b);
    std::string why;
    if (!check(r, &why)) return fail(why);
    for (const Relation& x : relations) {
        if (same_refs(x, r.kind, r.a, r.b)) return fail("ALREADY APPLIED");
        // One driving size per circle or slot.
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

std::vector<glm::dvec2> Sketch::outline(const Entity& e, bool* closed) const {
    if (closed) *closed = e.kind != EntityKind::Line;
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
    // "the last loop" means the last thing drawn.
    struct Seg { int a, b; size_t order; bool used = false; };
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
        } else {
            const int a = pos_of(e.a), b = pos_of(e.b);
            if (a >= 0 && b >= 0 && a != b) segs.push_back({a, b, i});
        }
    }
    std::vector<int> degree(points.size(), 0);
    for (const Seg& sg : segs) {
        ++degree[sg.a];
        ++degree[sg.b];
    }
    for (size_t start = 0; start < segs.size(); ++start) {
        if (segs[start].used) continue;
        // Walk the chain; it is a loop only if every joint has exactly two lines.
        std::vector<int> chain = {segs[start].a, segs[start].b};
        segs[start].used = true;
        bool simple = degree[segs[start].a] == 2 && degree[segs[start].b] == 2;
        bool closed = false;
        for (bool grew = true; grew && !closed;) {
            grew = false;
            for (Seg& sg : segs) {
                if (sg.used) continue;
                const int tail = chain.back();
                if (sg.a != tail && sg.b != tail) continue;
                const int next = sg.a == tail ? sg.b : sg.a;
                sg.used = true;
                grew = true;
                simple &= degree[next] == 2;
                if (next == chain.front()) closed = true;
                else chain.push_back(next);
                break;
            }
        }
        if (closed && simple && chain.size() >= 3) {
            std::vector<glm::dvec2> loop;
            loop.reserve(chain.size());
            for (int at_pos : chain) loop.push_back(points[(size_t)at_pos].p);
            found.push_back({segs[start].order, std::move(loop)});
        } else {
            // Consume the rest of a branched or open component so it is
            // counted once.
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
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const auto& x, const auto& y) { return x.first < y.first; });
    for (auto& entry : found) out.loops.push_back(std::move(entry.second));
    return out;
}

// --- text -------------------------------------------------------------------

std::string ref_label(const Sketch& s, Ref r) {
    if (r.type == Ref::Type::Point)
        return r.id == kOrigin ? std::string("O") : "P" + std::to_string(r.id);
    if (r.type == Ref::Type::Entity) {
        const Entity* e = s.entity(r.id);
        const char letter = !e ? '?'
                            : e->kind == EntityKind::Line ? 'L'
                            : e->kind == EntityKind::Circle ? 'C' : 'S';
        return std::string(1, letter) + std::to_string(r.id);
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
    const char want = e->kind == EntityKind::Line ? 'l'
                      : e->kind == EntityKind::Circle ? 'c' : 's';
    if (letter != want) return false;
    *out = Ref::entity((uint32_t)id);
    return true;
}

std::string format_relation(const Sketch& s, const Relation& r, double unit_scale) {
    std::string out = relation_word(r.kind);
    out += " " + ref_label(s, r.a);
    if (r.b.valid()) out += " " + ref_label(s, r.b);
    if (is_dimension(r.kind)) {
        const double shown = r.kind == RelationKind::Angle ? r.value : r.value / unit_scale;
        out += " " + trim_number(shown);
    }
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
    };
    const std::string head = lower(tokens[0]);
    const Word* word = nullptr;
    for (const Word& w : words)
        if (head == w.w) word = &w;
    if (!word) return fail("UNKNOWN RELATION \xE2\x80\x94 TRY DISTANCE, DX, DY, ANGLE, DIAMETER, "
                           "RADIUS, HORIZONTAL, VERTICAL, PARALLEL, PERPENDICULAR, EQUAL, "
                           "COINCIDENT");
    Relation r;
    r.kind = word->k;
    bool have_value = false;
    int refs = 0;
    for (size_t i = 1; i < tokens.size(); ++i) {
        Ref ref;
        if (parse_ref(s, tokens[i], &ref)) {
            if (have_value || refs >= 2) return fail("TOO MANY NAMES");
            (refs == 0 ? r.a : r.b) = ref;
            ++refs;
            continue;
        }
        char* tail = nullptr;
        const double v = std::strtod(tokens[i].c_str(), &tail);
        if (!tail || *tail || tail == tokens[i].c_str() || !std::isfinite(v) || have_value)
            return fail("CANNOT READ \"" + tokens[i] + "\"");
        r.value = r.kind == RelationKind::Angle ? v : v * unit_scale;
        have_value = true;
    }
    if (refs == 0) return fail("NAME AN ENTITY, E.G. L1 OR C2");
    if (have_value && !is_dimension(r.kind)) return fail("THIS RELATION TAKES NO VALUE");
    if (!have_value && is_dimension(r.kind)) r.value = s.measure(r.kind, r.a, r.b);
    std::string why;
    if (!s.check(r, &why)) return fail(why);
    *out = r;
    return true;
}

std::vector<Relation> candidates(const Sketch& s, Ref a, Ref b) {
    std::vector<Relation> out;
    auto has = [&](RelationKind kind, Ref x, Ref y) {
        for (const Relation& r : s.relations)
            if (same_refs(r, kind, x, y)) return true;
        return false;
    };
    auto offer = [&](RelationKind kind, Ref x, Ref y) {
        if (has(kind, x, y)) return;
        Relation r;
        r.kind = kind;
        r.a = x;
        r.b = y;
        if (is_dimension(kind)) r.value = s.measure(kind, x, y);
        // A zero length, size or angle is not a dimension worth offering; a
        // zero X or Y offset (two aligned points) is.
        const bool offset = kind == RelationKind::DistanceX || kind == RelationKind::DistanceY;
        if (is_dimension(kind) && !offset && !(r.value > 0.0)) return;
        if (!s.check(r, nullptr)) return;
        out.push_back(r);
    };
    const Entity* ea = a.type == Ref::Type::Entity ? s.entity(a.id) : nullptr;
    const Entity* eb = b.type == Ref::Type::Entity ? s.entity(b.id) : nullptr;
    const Ref origin = Ref::point(kOrigin);
    const Ref none = Ref::none();

    if (!b.valid()) {
        if (ea && ea->kind != EntityKind::Circle) {
            const bool fixed_dir = has(RelationKind::Horizontal, a, none) ||
                                   has(RelationKind::Vertical, a, none);
            if (!fixed_dir) {
                offer(RelationKind::Horizontal, a, none);
                offer(RelationKind::Vertical, a, none);
            }
            offer(RelationKind::Distance, a, none);
        }
        if (ea && ea->kind != EntityKind::Line) {
            bool sized = false;
            for (const Relation& r : s.relations)
                sized |= (r.kind == RelationKind::Diameter || r.kind == RelationKind::Radius) &&
                         r.a == a;
            if (!sized) offer(RelationKind::Diameter, a, none);
        }
        if ((ea && ea->kind == EntityKind::Circle) ||
            (a.type == Ref::Type::Point && a.id != kOrigin)) {
            offer(RelationKind::DistanceX, origin, a);
            offer(RelationKind::DistanceY, origin, a);
            offer(RelationKind::Coincident, a, origin);
        }
        return out;
    }

    const bool a_line = line_like(ea), b_line = line_like(eb);
    const bool a_point = as_point(s, a) != kNone, b_point = as_point(s, b) != kNone;
    if (a_line && b_line) {
        offer(RelationKind::Parallel, a, b);
        offer(RelationKind::Perpendicular, a, b);
        offer(RelationKind::Equal, a, b);
        offer(RelationKind::Distance, a, b);
        offer(RelationKind::Angle, a, b);
    } else if (a_point && b_point) {
        if (ea && eb) offer(RelationKind::Equal, a, b); // two circles
        offer(RelationKind::Distance, a, b);
        offer(RelationKind::DistanceX, a, b);
        offer(RelationKind::DistanceY, a, b);
        offer(RelationKind::Horizontal, a, b);
        offer(RelationKind::Vertical, a, b);
        offer(RelationKind::Coincident, a, b);
    } else if ((a_point && b_line) || (a_line && b_point)) {
        offer(RelationKind::Distance, a, b);
        offer(RelationKind::Coincident, a, b);
    }
    return out;
}

} // namespace photon::sketch
