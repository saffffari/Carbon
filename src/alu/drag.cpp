#include "drag.hpp"

#include "rail.hpp"
#include "section.hpp"

#include <algorithm>
#include <cmath>

namespace photon::alu {

namespace {

constexpr double kPar = 0.999;      // |cos| above which two directions are parallel
constexpr double kPerp = 1e-3;      // |cos| below which they are perpendicular
constexpr double kTouch = 0.5;      // mm: boxes this close touch (the joint tolerance)
constexpr double kMinLength = 10.0; // the shortest rail, as everywhere else

double sgn(double v) { return v < 0.0 ? -1.0 : 1.0; }

bool contains(const std::vector<uint32_t>& ids, uint32_t id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

// A plane perpendicular to the drag direction that a rail contributes.
enum Feature { kEnd, kMid, kCentre, kFace, kSlot };
struct Feat {
    double at = 0.0;        // world coordinate along the direction
    Feature what = kEnd;
    int end = -1;           // kEnd: which end
    double out = 0.0;       // kEnd / kFace: outward orientation along the direction
    glm::dvec3 p{0.0};      // a world point on the feature
    glm::dvec3 face_n{0.0}; // kSlot: outward normal of the face the slot is on
};

// The planes of `r` perpendicular to unit `d`: its end faces and middle when
// it runs along d; its centre plane, two side faces and the slot centre lines
// that run across d when it lies across d. A rail skew to d has none.
void features(const AluRail& r, const AluProfileSpec& s, const glm::dvec3& d,
              std::vector<Feat>* out) {
    out->clear();
    const geom::PlaneFrame f = r.place.plane();
    const glm::dvec3 u = f.z;
    const double ud = glm::dot(u, d);
    const glm::dvec3 c0 = r.place.origin, c1 = r.place.origin + u * r.length_mm;
    const glm::dvec3 mid = 0.5 * (c0 + c1);
    if (std::abs(ud) > kPar) {
        out->push_back({glm::dot(c0, d), kEnd, 0, -sgn(ud), c0, {}});
        out->push_back({glm::dot(c1, d), kEnd, 1, sgn(ud), c1, {}});
        out->push_back({glm::dot(mid, d), kMid, -1, 0.0, mid, {}});
        return;
    }
    if (std::abs(ud) > kPerp) return;
    double he = 0.0;
    if (std::abs(glm::dot(f.x, d)) > kPar) he = s.w_mm * 0.5;
    else if (std::abs(glm::dot(f.y, d)) > kPar) he = s.h_mm * 0.5;
    else return; // section rolled off the direction
    const double cd = glm::dot(mid, d);
    out->push_back({cd, kCentre, -1, 0.0, mid, {}});
    out->push_back({cd + he, kFace, -1, 1.0, mid + d * he, {}});
    out->push_back({cd - he, kFace, -1, -1.0, mid - d * he, {}});
    for (const SlotLine& sl : slot_lines(s)) {
        const glm::dvec3 n = f.x * sl.outward.x + f.y * sl.outward.y;
        if (std::abs(glm::dot(n, d)) > kPerp) continue; // the slot line must run across d
        const glm::dvec3 p =
            f.origin + f.x * sl.surface.x + f.y * sl.surface.y + u * (r.length_mm * 0.5);
        out->push_back({glm::dot(p, d), kSlot, -1, 0.0, p, n});
    }
}

// How `other` sits relative to the column the moving rail sweeps along d:
// overlap depth in the two directions across d (negative: a gap).
struct Column {
    double a = -1e300, b = -1e300;
    bool inside() const { return a > kTouch && b > kTouch; } // in the way
    bool touching() const { return a >= -kTouch && b >= -kTouch && !inside(); } // beside, in contact
};
Column column(const RailBox& m, const RailBox& o, const glm::dvec3& d) {
    const glm::dvec3 axes[3] = {m.u, m.x, m.y};
    int along = -1;
    for (int i = 0; i < 3; ++i)
        if (std::abs(glm::dot(axes[i], d)) > kPar) along = i;
    if (along < 0) return {};
    double ov[2];
    int k = 0;
    for (int i = 0; i < 3; ++i) {
        if (i == along) continue;
        double mlo, mhi, olo, ohi;
        box_extent(m, axes[i], &mlo, &mhi);
        box_extent(o, axes[i], &olo, &ohi);
        ov[k++] = std::min(mhi, ohi) - std::max(mlo, olo);
    }
    return {ov[0], ov[1]};
}

struct Ctx {
    const AluDoc& doc;
    const AluCatalog& cat;
    const AluRail& moving;
    const AluProfileSpec& spec;
    glm::dvec3 d;      // unit drag direction (an end drag: the moving end's outward axis)
    bool end_drag = false;
    int end = -1;
};

// The moving rail displaced by v along the drag: longer for an end drag,
// moved for a slide.
AluRail displaced(const Ctx& c, double v) {
    return c.end_drag ? rail_with_length(c.moving, c.end, c.moving.length_mm + v)
                      : rail_moved(c.moving, c.d * v);
}

// Pair every moving feature with every plane of every other rail and keep
// the pairs that mean something (see rail_end_targets / rail_slide_targets).
// value = displacement along d.
void collect(const Ctx& c, const std::vector<Feat>& mine, std::vector<RailSnap>* out) {
    const RailBox mb = rail_box(c.moving, c.spec);
    std::vector<Feat> theirs;
    for (const AluRail& r : c.doc.rails) {
        if (r.id == c.moving.id) continue;
        const AluProfileSpec* rs = c.cat.profile(r.profile);
        if (!rs || r.length_mm <= 0.0) continue;
        const RailBox rb = rail_box(r, *rs);
        const Column col = column(mb, rb, c.d);
        const bool parallel = std::abs(glm::dot(rb.u, mb.u)) > kPar;
        // A parallel rail beside the moving one: its length closes a rectangle.
        if (c.end_drag && parallel && !col.inside() &&
            std::abs(r.length_mm - c.moving.length_mm) > 1e-9) {
            const double v = r.length_mm - c.moving.length_mm;
            out->push_back({RailSnapKind::Rect, v, r.id, rail_mid_point(r),
                            rail_end_point(c.moving, c.end) + c.d * v});
        }
        features(r, *rs, c.d, &theirs);
        for (const Feat& m : mine)
            for (const Feat& t : theirs) {
                const double v = t.at - m.at;
                RailSnapKind k = RailSnapKind::None;
                switch (m.what) {
                    case kEnd: // an end of the moving rail
                        if (t.what == kEnd) {
                            // flush ends, or end to end on one line (facing)
                            if (!(col.inside() && t.out == m.out)) k = RailSnapKind::End;
                        } else if (t.what == kMid) {
                            if (!col.inside()) k = RailSnapKind::Mid;
                        } else if (t.what == kFace) {
                            if (col.inside()) {
                                if (t.out == -m.out) // the face it runs into
                                    k = joint_holds(displaced(c, v), m.end, r, *rs)
                                            ? RailSnapKind::Joint
                                            : RailSnapKind::Face;
                            } else if (col.touching()) {
                                k = RailSnapKind::Track; // flush with a rail it rests on
                            }
                        } else if (t.what == kSlot) {
                            if (col.touching() && glm::dot(mb.c - rb.c, t.face_n) > 0.0)
                                k = RailSnapKind::Slot; // over a slot of the face it rests on
                        }
                        break;
                    case kMid:
                        if (t.what == kMid) k = RailSnapKind::Mid;
                        else if (t.what == kCentre && col.touching()) k = RailSnapKind::Mid;
                        break;
                    case kFace: // a side face of the moving rail (slides across)
                        if (t.what == kFace) {
                            if (col.inside()) {
                                if (t.out == -m.out) k = RailSnapKind::Face; // side against side
                            } else if (t.out == m.out) {
                                k = RailSnapKind::Track; // faces in one plane
                            }
                        } else if (t.what == kEnd) {
                            if (t.out == -m.out) { // the other rail's end points at this face
                                if (joint_holds(r, t.end, displaced(c, v), c.spec))
                                    k = RailSnapKind::Joint;
                                else if (col.inside())
                                    k = RailSnapKind::Face;
                            } else if (!col.inside()) {
                                k = RailSnapKind::Track;
                            }
                        }
                        break;
                    case kCentre:
                        if (t.what == kCentre) {
                            k = RailSnapKind::Track;
                        } else if (t.what == kMid) {
                            // halfway along a rail it touches: a crossbar
                            // centred between its posts' ends
                            if (col.touching()) k = RailSnapKind::Mid;
                        } else if (t.what == kSlot) {
                            if (parallel) {
                                if (col.touching() && glm::dot(mb.c - rb.c, t.face_n) > 0.0)
                                    k = RailSnapKind::Slot; // lying on that slot's face
                            } else if (std::abs(glm::dot(t.face_n, mb.u)) > kPar) {
                                k = RailSnapKind::Slot; // in line with a slot its ends can meet
                            }
                        }
                        break;
                    default:
                        break;
                }
                if (k != RailSnapKind::None) out->push_back({k, v, r.id, t.p, m.p + c.d * v});
            }
    }
}

int priority(RailSnapKind k) {
    switch (k) {
        case RailSnapKind::Joint: return 0;
        case RailSnapKind::End: return 1;
        case RailSnapKind::Face: return 2;
        case RailSnapKind::Slot: return 3;
        case RailSnapKind::Mid: return 4;
        case RailSnapKind::Rect: return 5;
        case RailSnapKind::Track: return 6;
        default: return 7;
    }
}

// The moved rail sits clear of every other rail (touching is fine).
bool clear_of_others(const AluDoc& doc, const AluCatalog& cat, const AluRail& moved) {
    const AluProfileSpec* s = cat.profile(moved.profile);
    if (!s) return true;
    const RailBox b = rail_box(moved, *s);
    for (const AluRail& r : doc.rails) {
        if (r.id == moved.id) continue;
        const AluProfileSpec* rs = cat.profile(r.profile);
        if (rs && boxes_overlap(b, rail_box(r, *rs))) return false;
    }
    return true;
}

template <class MovedFor>
const RailSnap* nearest(const AluDoc& doc, const AluCatalog& cat,
                        const std::vector<RailSnap>& targets, double raw, double tol,
                        MovedFor moved_for) {
    std::vector<const RailSnap*> near;
    for (const RailSnap& t : targets)
        if (std::abs(t.value - raw) <= tol) near.push_back(&t);
    std::sort(near.begin(), near.end(), [&](const RailSnap* a, const RailSnap* b) {
        const double da = std::abs(a->value - raw), db = std::abs(b->value - raw);
        if (std::abs(da - db) > 1e-6) return da < db;
        return priority(a->kind) < priority(b->kind);
    });
    for (const RailSnap* t : near)
        if (clear_of_others(doc, cat, moved_for(t->value))) return t;
    return nullptr;
}

bool same_rail_geometry(const AluRail& a, const AluRail& b) {
    return a.place.origin == b.place.origin && a.place.axis == b.place.axis &&
           a.place.roll_deg == b.place.roll_deg && a.length_mm == b.length_mm &&
           a.profile == b.profile;
}

bool same_placement(const AluPlacement& a, const AluPlacement& b) {
    const geom::PlaneFrame fa = a.plane(), fb = b.plane();
    return glm::length(fa.origin - fb.origin) < 1e-7 && glm::length(fa.x - fb.x) < 1e-9 &&
           glm::length(fa.y - fb.y) < 1e-9 && glm::length(fa.z - fb.z) < 1e-9;
}

bool finite(const glm::dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// The stretch of rail b an angle-set leg needs on side `side` of a's end.
bool leg_has_room(const AluRail& a, int end_a, const AluRail& b, const AluProfileSpec& pa,
                  const AluPartSpec& part, int side) {
    const glm::dvec3 ub = glm::normalize(b.place.axis) * (side < 0 ? -1.0 : 1.0);
    const double t = glm::dot(rail_end_point(a, end_a) - b.place.origin, glm::normalize(b.place.axis));
    const double reach = section_half_extent(a, pa, ub) + part.a_mm;
    const double tip = t + (side < 0 ? -reach : reach);
    return tip >= -kTouch && tip <= b.length_mm + kTouch;
}

} // namespace

// --- the rail grid --------------------------------------------------------------

double line_module_mm(const AluProfileSpec& s) {
    switch (s.line) {
        case 5: return 20.0;
        case 6: return 30.0;
        case 8: return 40.0;
        case 10: return 50.0;
        case 12: return 60.0;
        default: break;
    }
    const double side = std::min(s.w_mm, s.h_mm);
    return side > 0.0 ? side : 40.0;
}

double rail_pitch_mm(const AluProfileSpec& s) { return 0.5 * line_module_mm(s); }

// --- geometry of a record -----------------------------------------------------------

glm::dvec3 rail_end_point(const AluRail& r, int end) {
    return r.place.origin + glm::normalize(r.place.axis) * (end ? r.length_mm : 0.0);
}

glm::dvec3 rail_mid_point(const AluRail& r) {
    return r.place.origin + glm::normalize(r.place.axis) * (0.5 * r.length_mm);
}

RailBox rail_box(const AluRail& r, const AluProfileSpec& spec) {
    const geom::PlaneFrame f = r.place.plane();
    RailBox b;
    b.u = f.z;
    b.x = f.x;
    b.y = f.y;
    b.hl = 0.5 * r.length_mm;
    b.hw = 0.5 * spec.w_mm;
    b.hh = 0.5 * spec.h_mm;
    b.c = r.place.origin + b.u * b.hl;
    return b;
}

void box_extent(const RailBox& b, const glm::dvec3& d, double* lo, double* hi) {
    const double c = glm::dot(b.c, d);
    const double e = std::abs(glm::dot(b.u, d)) * b.hl + std::abs(glm::dot(b.x, d)) * b.hw +
                     std::abs(glm::dot(b.y, d)) * b.hh;
    *lo = c - e;
    *hi = c + e;
}

bool boxes_overlap(const RailBox& a, const RailBox& b, double slack) {
    // Separating axes: the three of each box and the nine cross products.
    auto separated = [&](glm::dvec3 d) {
        const double len = glm::length(d);
        if (len < 1e-9) return false; // parallel edges: no new axis
        d /= len;
        double alo, ahi, blo, bhi;
        box_extent(a, d, &alo, &ahi);
        box_extent(b, d, &blo, &bhi);
        return std::min(ahi, bhi) - std::max(alo, blo) <= slack;
    };
    const glm::dvec3 A[3] = {a.u, a.x, a.y}, B[3] = {b.u, b.x, b.y};
    for (int i = 0; i < 3; ++i)
        if (separated(A[i]) || separated(B[i])) return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (separated(glm::cross(A[i], B[j]))) return false;
    return true;
}

void rail_slide_plane(const AluRail& r, const glm::dvec3& view_dir, glm::dvec3* d1,
                      glm::dvec3* d2, glm::dvec3* n) {
    const geom::PlaneFrame f = r.place.plane();
    const glm::dvec3 v = glm::length(view_dir) > 1e-12 ? glm::normalize(view_dir)
                                                       : glm::dvec3(0.0, 0.0, -1.0);
    constexpr double kEdgeOn = 0.2; // |cos| between the ray and a plane's normal below which it is edge-on
    // The two planes through the axis have the section directions as normals.
    const glm::dvec3 cand[2] = {f.x, f.y};
    const double face[2] = {std::abs(glm::dot(cand[0], v)), std::abs(glm::dot(cand[1], v))};
    int pick = face[1] > face[0] ? 1 : 0;
    if (std::abs(f.z.z) < 0.1) { // a horizontal rail: laid on a horizontal plane
        const int up = std::abs(cand[1].z) > std::abs(cand[0].z) ? 1 : 0;
        if (std::abs(cand[up].z) > 0.9 && face[up] >= kEdgeOn) pick = up;
    }
    glm::dvec3 a = f.z, b;
    glm::dvec3 normal = cand[pick];
    if (face[pick] < kEdgeOn) { // looking down the rail: slide across, both ways
        a = f.x;
        b = f.y;
        normal = f.z;
    } else {
        b = glm::normalize(glm::cross(normal, a));
    }
    auto positive = [](glm::dvec3 d) {
        int k = 0;
        for (int i = 1; i < 3; ++i)
            if (std::abs(d[i]) > std::abs(d[k])) k = i;
        return d[k] < 0.0 ? -d : d;
    };
    if (d1) *d1 = positive(a);
    if (d2) *d2 = positive(b);
    if (n) *n = normal;
}

AluRail rail_with_length(const AluRail& r, int end, double length) {
    AluRail out = r;
    if (end == 0) out.place.origin = rail_end_point(r, 1) - glm::normalize(r.place.axis) * length;
    out.length_mm = length;
    return out;
}

AluRail rail_moved(const AluRail& r, const glm::dvec3& delta) {
    AluRail out = r;
    out.place.origin += delta;
    return out;
}

// --- magnetic targets ---------------------------------------------------------------

const char* rail_snap_name(RailSnapKind k) {
    switch (k) {
        case RailSnapKind::Grid: return "GRID";
        case RailSnapKind::End: return "END";
        case RailSnapKind::Mid: return "MID";
        case RailSnapKind::Joint: return "JOINT";
        case RailSnapKind::Face: return "FACE";
        case RailSnapKind::Slot: return "SLOT";
        case RailSnapKind::Rect: return "RECT";
        case RailSnapKind::Track: return "TRACK";
        default: return "";
    }
}

std::vector<RailSnap> rail_end_targets(const AluDoc& doc, const AluCatalog& cat,
                                       const AluRail& moving, int end) {
    std::vector<RailSnap> out;
    const AluProfileSpec* spec = cat.profile(moving.profile);
    if (!spec || moving.length_mm <= 0.0 || (end != 0 && end != 1) ||
        glm::length(moving.place.axis) < 1e-9)
        return out;
    const glm::dvec3 u = glm::normalize(moving.place.axis);
    const Ctx c{doc, cat, moving, *spec, end ? u : -u, true, end};
    std::vector<Feat> mine;
    features(moving, *spec, c.d, &mine);
    std::erase_if(mine, [&](const Feat& f) { return f.what != kEnd || f.end != end; });
    collect(c, mine, &out);
    for (RailSnap& s : out) s.value += moving.length_mm; // displacement -> length
    std::erase_if(out, [](const RailSnap& s) { return !(s.value >= kMinLength); });
    return out;
}

std::vector<RailSnap> rail_slide_targets(const AluDoc& doc, const AluCatalog& cat,
                                         const AluRail& moving, const glm::dvec3& dir) {
    std::vector<RailSnap> out;
    const AluProfileSpec* spec = cat.profile(moving.profile);
    if (!spec || moving.length_mm <= 0.0 || glm::length(dir) < 1e-9) return out;
    const Ctx c{doc, cat, moving, *spec, glm::normalize(dir), false, -1};
    std::vector<Feat> mine;
    features(moving, *spec, c.d, &mine);
    std::erase_if(mine, [](const Feat& f) { return f.what == kSlot; });
    collect(c, mine, &out);
    return out;
}

RailSnap pick_end_snap(const AluDoc& doc, const AluCatalog& cat, const AluRail& moving, int end,
                       const std::vector<RailSnap>& targets, double raw_length, double tol,
                       bool free) {
    const glm::dvec3 u = glm::normalize(moving.place.axis);
    const glm::dvec3 w = end ? u : -u;
    const glm::dvec3 fixed = rail_end_point(moving, 1 - end);
    RailSnap s;
    s.value = raw_length;
    if (!free) {
        if (const RailSnap* t = nearest(doc, cat, targets, raw_length, tol, [&](double len) {
                return rail_with_length(moving, end, len);
            }))
            return *t;
        const AluProfileSpec* spec = cat.profile(moving.profile);
        const double pitch = spec ? rail_pitch_mm(*spec) : 0.0;
        if (pitch > 0.0) {
            s.kind = RailSnapKind::Grid;
            s.value = std::max(quantize(raw_length, pitch), pitch);
        }
    }
    s.value = std::max(s.value, kMinLength);
    s.mine = fixed + w * s.value;
    return s;
}

RailSnap pick_slide_snap(const AluDoc& doc, const AluCatalog& cat, const AluRail& moving,
                         const glm::dvec3& dir, const std::vector<RailSnap>& targets, double raw,
                         double tol, bool free) {
    const glm::dvec3 d = glm::normalize(dir);
    const bool along = std::abs(glm::dot(glm::normalize(moving.place.axis), d)) > kPar;
    // The feature the lattice measures: the start plane along the axis, the
    // centre line across it.
    const glm::dvec3 ref = along ? moving.place.origin : rail_mid_point(moving);
    RailSnap s;
    s.value = raw;
    if (!free) {
        if (const RailSnap* t = nearest(doc, cat, targets, raw, tol,
                                        [&](double v) { return rail_moved(moving, d * v); }))
            return *t;
        const AluProfileSpec* spec = cat.profile(moving.profile);
        const double pitch = spec ? rail_pitch_mm(*spec) : 0.0;
        if (pitch > 0.0) {
            const double base = glm::dot(ref, d);
            s.kind = RailSnapKind::Grid;
            s.value = quantize(base + raw, pitch) - base;
        }
    }
    s.mine = ref + d * s.value;
    return s;
}

// --- connectors and mounts follow ------------------------------------------------------

glm::dmat4 placement_matrix(const AluPlacement& p) {
    const geom::PlaneFrame f = p.plane();
    glm::dmat4 m(1.0);
    m[0] = glm::dvec4(f.x, 0.0);
    m[1] = glm::dvec4(f.y, 0.0);
    m[2] = glm::dvec4(f.z, 0.0);
    m[3] = glm::dvec4(f.origin, 1.0);
    return m;
}

glm::dmat4 rail_motion(const AluRail& from, const AluRail& to) {
    glm::dmat4 stretch(1.0);
    if (from.length_mm > 0.0) stretch[2][2] = to.length_mm / from.length_mm;
    return placement_matrix(to.place) * stretch * glm::inverse(placement_matrix(from.place));
}

FollowReport follow_rails(AluDoc* doc, const AluDoc& before, const AluCatalog& cat) {
    FollowReport rep;
    if (!doc) return rep;
    auto changed = [&](uint32_t id) {
        if (!id) return false;
        const AluRail* a = doc->rail(id);
        const AluRail* b = before.rail(id);
        return a && b && !same_rail_geometry(*a, *b);
    };
    for (AluConnector& c : doc->connectors) {
        if (!changed(c.joint_rail_a) && !changed(c.joint_rail_b)) continue;
        const AluRail* ra = doc->rail(c.joint_rail_a);
        const AluProfileSpec* sa = ra ? cat.profile(ra->profile) : nullptr;
        if (!ra || !sa) continue;
        AluPlacement next = c.place;
        if (c.joint_rail_b == 0) {
            // Cap, cube, foot: back on the end face, wherever that end is now.
            if (!end_connector_placement(*ra, c.joint_end_a, *sa, &next)) continue;
        } else {
            const AluRail* rb = doc->rail(c.joint_rail_b);
            const AluProfileSpec* sb = rb ? cat.profile(rb->profile) : nullptr;
            if (!rb || !sb || !joint_holds(*ra, c.joint_end_a, *rb, *sb)) {
                rep.unseated.push_back(c.id); // JOINT GONE — BRACKET UNSEATED
                continue;
            }
            const AluPartSpec* part = cat.part(c.part);
            if (part && part->kind == "angle-set") {
                // Same side as before, unless its leg would now hang off b.
                const AluRail* rb0 = before.rail(c.joint_rail_b);
                int side = bracket_side(c.place, rb0 ? *rb0 : *rb);
                if (!leg_has_room(*ra, c.joint_end_a, *rb, *sa, *part, side) &&
                    leg_has_room(*ra, c.joint_end_a, *rb, *sa, *part, -side))
                    side = -side;
                if (!bracket_placement(*ra, c.joint_end_a, *rb, *sa, *part, side, &next)) continue;
            }
            // Fastening sets sit hidden inside the joint: nothing to place.
        }
        if (!same_placement(next, c.place)) {
            c.place = next;
            rep.moved.push_back(c.id);
        }
    }
    std::erase_if(doc->connectors,
                  [&](const AluConnector& c) { return contains(rep.unseated, c.id); });
    for (AluMount& m : doc->mounts) {
        if (!changed(m.rail)) continue;
        const AluRail* ra = doc->rail(m.rail);
        const AluRail* rb = before.rail(m.rail);
        if (ra->length_mm == rb->length_mm) { // moved, not re-cut: the part is bolted on
            rep.riding.push_back(m.id);
            continue;
        }
        // Re-cut: the part stays where it is while its seat is still on the rail.
        const glm::dvec3 ub = glm::normalize(rb->place.axis), ua = glm::normalize(ra->place.axis);
        const glm::dvec3 seat = rb->place.origin + ub * m.t_mm;
        const double t = glm::dot(seat - ra->place.origin, ua);
        if (glm::length(seat - (ra->place.origin + ua * t)) < 1e-6 && t >= -1e-6 &&
            t <= ra->length_mm + 1e-6)
            m.t_mm = std::clamp(t, 0.0, ra->length_mm);
        else
            rep.released.push_back(m.id);
    }
    std::erase_if(doc->mounts, [&](const AluMount& m) { return contains(rep.released, m.id); });
    return rep;
}

bool plan_rail_edit(const AluDoc& before, const AluCatalog& cat,
                    const std::vector<AluRail>& edited, RailEditPlan* out, std::string* why) {
    auto fail = [&](const char* text) {
        if (why) *why = text;
        return false;
    };
    if (!out) return false;
    RailEditPlan plan;
    plan.after = before;
    for (const AluRail& e : edited) {
        AluRail* r = plan.after.rail(e.id);
        if (!r) return fail("RAIL: RECORD GONE");
        if (!cat.profile(e.profile)) return fail("RAIL: PROFILE NOT IN THE CATALOG");
        if (!std::isfinite(e.length_mm) || e.length_mm < kMinLength)
            return fail("RAIL: LENGTH MUST BE \xE2\x89\xA5 10 MM");
        if (!finite(e.place.origin) || !finite(e.place.axis) || glm::length(e.place.axis) < 1e-9)
            return fail("RAIL: PLACEMENT IS NOT FINITE");
        *r = e;
    }
    plan.follow = follow_rails(&plan.after, before, cat);
    for (const AluRail& e : edited)
        if (const AluRail* b = before.rail(e.id); b && !same_rail_geometry(*b, e))
            plan.motions.push_back({e.id, rail_motion(*b, e), false});
    for (uint32_t id : plan.follow.moved) {
        const AluConnector* c0 = nullptr;
        const AluConnector* c1 = nullptr;
        for (const AluConnector& c : before.connectors) if (c.id == id) c0 = &c;
        for (const AluConnector& c : plan.after.connectors) if (c.id == id) c1 = &c;
        if (c0 && c1)
            plan.motions.push_back(
                {id, placement_matrix(c1->place) * glm::inverse(placement_matrix(c0->place)), false});
    }
    for (uint32_t id : plan.follow.riding)
        for (const AluMount& m : before.mounts)
            if (m.id == id)
                if (const AluRail* rb = before.rail(m.rail); rb)
                    if (const AluRail* ra = plan.after.rail(m.rail); ra)
                        plan.motions.push_back({id, rail_motion(*rb, *ra), false});
    for (uint32_t id : plan.follow.unseated) plan.motions.push_back({id, glm::dmat4(1.0), true});
    *out = std::move(plan);
    return true;
}

} // namespace photon::alu
