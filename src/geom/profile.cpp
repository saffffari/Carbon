#include "profile.hpp"

#include "../edit_mesh.hpp"

#include <manifold/cross_section.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace photon::geom {

namespace {

constexpr double kPi = 3.14159265358979323846;

double loop_area(const std::vector<glm::dvec2>& loop) {
    double a = 0.0;
    for (size_t i = 0; i < loop.size(); ++i) {
        const glm::dvec2& p = loop[i];
        const glm::dvec2& q = loop[(i + 1) % loop.size()];
        a += p.x * q.y - q.x * p.y;
    }
    return 0.5 * a;
}

// Strict segment-segment crossing (shared endpoints excluded by the callers).
bool segments_cross(const glm::dvec2& a, const glm::dvec2& b, const glm::dvec2& c,
                    const glm::dvec2& d, double eps) {
    auto orient = [](const glm::dvec2& p, const glm::dvec2& q, const glm::dvec2& r) {
        return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
    };
    const double d1 = orient(c, d, a), d2 = orient(c, d, b);
    const double d3 = orient(a, b, c), d4 = orient(a, b, d);
    return ((d1 > eps && d2 < -eps) || (d1 < -eps && d2 > eps)) &&
           ((d3 > eps && d4 < -eps) || (d3 < -eps && d4 > eps));
}

bool point_in_loop(const glm::dvec2& p, const std::vector<glm::dvec2>& loop) {
    bool in = false;
    for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) {
        const glm::dvec2& a = loop[i];
        const glm::dvec2& b = loop[j];
        if ((a.y > p.y) != (b.y > p.y) &&
            p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
            in = !in;
    }
    return in;
}

manifold::Polygons to_polygons(const Profile& p) {
    manifold::Polygons out;
    out.reserve(p.loops.size());
    for (const auto& loop : p.loops) {
        manifold::SimplePolygon sp;
        sp.reserve(loop.size());
        for (const glm::dvec2& v : loop) sp.push_back({v.x, v.y});
        out.push_back(std::move(sp));
    }
    return out;
}

Profile from_polygons(const manifold::Polygons& polys) {
    Profile p;
    p.loops.reserve(polys.size());
    for (const auto& sp : polys) {
        std::vector<glm::dvec2> loop;
        loop.reserve(sp.size());
        for (const auto& v : sp) loop.push_back({v.x, v.y});
        p.loops.push_back(std::move(loop));
    }
    return p;
}

} // namespace

PlaneFrame PlaneFrame::from_normal(const glm::dvec3& origin, const glm::dvec3& normal) {
    PlaneFrame f;
    f.origin = origin;
    const double len = glm::length(normal);
    f.z = len > 1e-30 ? normal / len : glm::dvec3(0.0, 0.0, 1.0);
    const glm::dvec3 pick = std::abs(f.z.z) < 0.9 ? glm::dvec3(0.0, 0.0, 1.0)
                                                  : glm::dvec3(1.0, 0.0, 0.0);
    f.x = glm::normalize(glm::cross(pick, f.z));
    f.y = glm::cross(f.z, f.x);
    return f;
}

bool Profile::empty() const {
    for (const auto& l : loops)
        if (l.size() >= 3) return false;
    return true;
}

double Profile::signed_area() const {
    double a = 0.0;
    for (const auto& l : loops)
        if (l.size() >= 3) a += loop_area(l);
    return a;
}

bool normalize(Profile* p) {
    if (!p) return false;

    // Drop consecutive duplicates and degenerate loops; find the size scale.
    glm::dvec2 lo(1e300), hi(-1e300);
    std::vector<std::vector<glm::dvec2>> loops;
    for (auto& raw : p->loops) {
        std::vector<glm::dvec2> l;
        for (const glm::dvec2& v : raw)
            if (l.empty() || glm::length(v - l.back()) > 1e-12) l.push_back(v);
        while (l.size() > 1 && glm::length(l.front() - l.back()) <= 1e-12) l.pop_back();
        if (l.size() < 3) {
            if (!l.empty()) {
                p->loops.clear();
                return false; // an explicit open/degenerate loop is an error
            }
            continue;
        }
        for (const glm::dvec2& v : l) {
            lo = glm::min(lo, v);
            hi = glm::max(hi, v);
        }
        loops.push_back(std::move(l));
    }
    if (loops.empty()) {
        p->loops.clear();
        return false;
    }
    const double diag = glm::length(hi - lo);
    const double eps = std::max(diag, 1e-9) * 1e-12;
    const double area_tol = std::max(diag * diag * 1e-12, 1e-24);

    // Self- and cross-intersection: profiles are small, brute force is fine.
    for (size_t li = 0; li < loops.size(); ++li)
        for (size_t lj = li; lj < loops.size(); ++lj) {
            const auto& A = loops[li];
            const auto& B = loops[lj];
            for (size_t i = 0; i < A.size(); ++i)
                for (size_t j = (li == lj ? i + 1 : 0); j < B.size(); ++j) {
                    if (li == lj) {
                        // Skip adjacent segments of the same loop.
                        const size_t n = A.size();
                        if (j == i || (j + 1) % n == i || (i + 1) % n == j) continue;
                    }
                    if (segments_cross(A[i], A[(i + 1) % A.size()], B[j],
                                       B[(j + 1) % B.size()], eps)) {
                        p->loops.clear();
                        return false;
                    }
                }
        }

    // Winding from containment depth: even = outer (CCW), odd = hole (CW).
    for (size_t li = 0; li < loops.size(); ++li) {
        if (std::abs(loop_area(loops[li])) <= area_tol) {
            p->loops.clear();
            return false;
        }
        int depth = 0;
        for (size_t lj = 0; lj < loops.size(); ++lj)
            if (lj != li && point_in_loop(loops[li][0], loops[lj])) ++depth;
        const bool want_ccw = (depth % 2) == 0;
        if ((loop_area(loops[li]) > 0.0) != want_ccw)
            std::reverse(loops[li].begin(), loops[li].end());
    }

    p->loops = std::move(loops);
    return p->signed_area() > area_tol;
}

bool is_valid(const Profile& p) {
    Profile copy = p;
    return normalize(&copy);
}

int circle_segments(double radius) {
    const int n = (int)std::ceil(std::sqrt(std::max(radius, 0.0)) * 32.0);
    return std::clamp(n, 48, 128);
}

Profile make_rect(const glm::dvec2& a, const glm::dvec2& b) {
    const glm::dvec2 lo = glm::min(a, b), hi = glm::max(a, b);
    Profile p;
    p.loops.push_back({{lo.x, lo.y}, {hi.x, lo.y}, {hi.x, hi.y}, {lo.x, hi.y}});
    return p;
}

Profile make_circle(const glm::dvec2& center, double diameter, int segments) {
    Profile p;
    const double r = 0.5 * diameter;
    const int n = segments > 2 ? segments : circle_segments(r);
    std::vector<glm::dvec2> loop;
    loop.reserve(n);
    for (int i = 0; i < n; ++i) {
        const double a = 2.0 * kPi * i / n;
        loop.push_back(center + r * glm::dvec2(std::cos(a), std::sin(a)));
    }
    p.loops.push_back(std::move(loop));
    return p;
}

std::vector<glm::dvec2> arc_points(const glm::dvec2& center, double radius,
                                   double a0, double a1, int segments) {
    const double sweep = a1 - a0;
    const int full = segments > 0 ? segments : circle_segments(radius);
    const int n = std::max(2, (int)std::ceil(std::abs(sweep) / (2.0 * kPi) * full));
    std::vector<glm::dvec2> pts;
    pts.reserve(n + 1);
    for (int i = 0; i <= n; ++i) {
        const double a = a0 + sweep * i / n;
        pts.push_back(center + radius * glm::dvec2(std::cos(a), std::sin(a)));
    }
    return pts;
}

Profile make_slot(const glm::dvec2& a, const glm::dvec2& b, double width,
                  int segments_per_cap) {
    Profile p;
    const double r = 0.5 * width;
    const glm::dvec2 d = b - a;
    const double len = glm::length(d);
    if (r <= 0.0) return p;
    if (len <= 1e-12) return make_circle(a, width, segments_per_cap * 2);

    const glm::dvec2 u = d / len;
    const double base = std::atan2(u.y, u.x);
    const int cap = segments_per_cap > 1 ? segments_per_cap
                                         : std::max(8, circle_segments(r) / 2);
    std::vector<glm::dvec2> loop;
    // CCW: half-circle around b (from -90° to +90° of the axis), then around a.
    auto cap_pts = [&](const glm::dvec2& c, double from, double to) {
        for (int i = 0; i <= cap; ++i)
            loop.push_back(c + r * glm::dvec2(std::cos(from + (to - from) * i / cap),
                                              std::sin(from + (to - from) * i / cap)));
    };
    cap_pts(b, base - 0.5 * kPi, base + 0.5 * kPi);
    cap_pts(a, base + 0.5 * kPi, base + 1.5 * kPi);
    p.loops.push_back(std::move(loop));
    return p;
}

Profile offset(const Profile& in, double delta) {
    Profile src = in;
    if (!normalize(&src)) return Profile{};
    if (delta == 0.0) return src;
    // Miter keeps CAD corners sharp; tessellated arcs stay round on their own.
    manifold::CrossSection cs(to_polygons(src), manifold::CrossSection::FillRule::Positive);
    manifold::CrossSection out =
        cs.Offset(delta, manifold::CrossSection::JoinType::Miter, 4.0);
    Profile result = from_polygons(out.ToPolygons());
    normalize(&result);
    return result;
}

Profile profile_boolean(const Profile& a, const Profile& b, ProfileBool op) {
    Profile na = a, nb = b;
    if (!normalize(&na) || !normalize(&nb)) return Profile{};
    manifold::CrossSection ca(to_polygons(na), manifold::CrossSection::FillRule::Positive);
    manifold::CrossSection cb(to_polygons(nb), manifold::CrossSection::FillRule::Positive);
    manifold::OpType mop = op == ProfileBool::Union       ? manifold::OpType::Add
                           : op == ProfileBool::Difference ? manifold::OpType::Subtract
                                                           : manifold::OpType::Intersect;
    Profile result = from_polygons(ca.Boolean(cb, mop).ToPolygons());
    normalize(&result);
    return result;
}

Profile face_profile(const EditMesh& em, uint32_t face, PlaneFrame* frame) {
    Profile p;
    if (face >= em.faces.size()) return p;
    const EditMesh::Face& F = em.faces[face];
    if (!F.planar || F.tris.empty()) return p;

    PlaneFrame f = PlaneFrame::from_normal(glm::dvec3(F.center), glm::dvec3(F.normal));
    if (frame) *frame = f;

    // Directed boundary edges (interior edges appear once in each direction
    // and cancel; boundary edges keep the face's winding).
    auto key = [](uint32_t a, uint32_t b) { return ((uint64_t)a << 32) | b; };
    std::unordered_map<uint64_t, int> count;
    for (uint32_t t : F.tris) {
        const glm::uvec3& tr = em.tris[t];
        const uint32_t v[3] = {tr.x, tr.y, tr.z};
        for (int k = 0; k < 3; ++k) ++count[key(v[k], v[(k + 1) % 3])];
    }
    // An edge is boundary when its reverse is absent (interior edges appear
    // once in each direction inside a manifold face patch).
    std::unordered_map<uint32_t, uint32_t> next; // boundary chain a -> b
    for (const auto& [k, c] : count) {
        const uint32_t a = (uint32_t)(k >> 32), b = (uint32_t)(k & 0xffffffffu);
        if (count.count(key(b, a))) continue; // interior
        if (c != 1 || next.count(a)) return p; // non-simple boundary
        next[a] = b;
    }
    if (next.empty()) return p;

    std::unordered_map<uint32_t, uint8_t> used;
    while (used.size() < next.size()) {
        uint32_t start = EditMesh::kNone;
        for (const auto& [a, b] : next)
            if (!used.count(a)) {
                start = a;
                break;
            }
        if (start == EditMesh::kNone) break;
        std::vector<glm::dvec2> loop;
        uint32_t cur = start;
        do {
            auto it = next.find(cur);
            if (it == next.end()) return Profile{}; // open chain — unsupported
            used.emplace(cur, 1);
            loop.push_back(f.to_plane(glm::dvec3(em.pos[cur])));
            cur = it->second;
        } while (cur != start && loop.size() <= next.size());
        if (cur != start) return Profile{};
        p.loops.push_back(std::move(loop));
    }

    if (!normalize(&p)) return Profile{};
    return p;
}

} // namespace photon::geom
