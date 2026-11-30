#include "ui_icons.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

namespace photon::icons {

namespace {

constexpr float kPi = 3.14159265358979f;

// A pen in icon space: x and y run -1..1 across the box, y down. `ink` strokes
// the part a tool acts on; `tone` fills the body it acts on.
struct Pen {
    ImDrawList* dl;
    ImVec2 c;
    float h; // half the box, px
    ImU32 ink, tone, hole;
    float w; // stroke, px

    ImVec2 p(float x, float y) const { return ImVec2(c.x + x * h, c.y + y * h); }

    // --- strokes -------------------------------------------------------------------------------
    void line(float x0, float y0, float x1, float y1, float k = 1.0f) const {
        dl->AddLine(p(x0, y0), p(x1, y1), ink, w * k);
    }
    void line_c(float x0, float y0, float x1, float y1, ImU32 col, float k = 1.0f) const {
        dl->AddLine(p(x0, y0), p(x1, y1), col, w * k);
    }
    std::vector<ImVec2> pts(std::initializer_list<float> xy) const {
        std::vector<ImVec2> out;
        for (auto it = xy.begin(); it != xy.end() && std::next(it) != xy.end(); it += 2)
            out.push_back(p(*it, *std::next(it)));
        return out;
    }
    void poly(std::initializer_list<float> xy, bool closed, float k = 1.0f) const {
        const std::vector<ImVec2> v = pts(xy);
        dl->AddPolyline(v.data(), (int)v.size(), ink, closed ? ImDrawFlags_Closed : 0, w * k);
    }
    void stroke(const std::vector<ImVec2>& v, bool closed, float k = 1.0f, ImU32 col = 0) const {
        dl->AddPolyline(v.data(), (int)v.size(), col ? col : ink, closed ? ImDrawFlags_Closed : 0, w * k);
    }
    void circle(float x, float y, float r, float k = 1.0f) const { dl->AddCircle(p(x, y), r * h, ink, 0, w * k); }
    void dot(float x, float y, float r = 0.13f) const { dl->AddCircleFilled(p(x, y), std::max(1.3f, r * h), ink); }
    // a0..a1 in radians, screen convention (0 = +x, pi/2 = down).
    void arc(float x, float y, float r, float a0, float a1, float k = 1.0f, ImU32 col = 0) const {
        dl->PathArcTo(p(x, y), r * h, a0, a1, 0);
        dl->PathStroke(col ? col : ink, 0, w * k);
    }
    std::vector<ImVec2> arc_pts(float x, float y, float rx, float ry, float a0, float a1, int n = 24) const {
        std::vector<ImVec2> out;
        for (int i = 0; i <= n; ++i) {
            const float a = a0 + (a1 - a0) * (float)i / (float)n;
            out.push_back(p(x + rx * std::cos(a), y + ry * std::sin(a)));
        }
        return out;
    }
    void ellipse(float x, float y, float rx, float ry, float a0 = 0.0f, float a1 = 2.0f * kPi, bool dash = false,
                 float k = 1.0f) const {
        const std::vector<ImVec2> v = arc_pts(x, y, rx, ry, a0, a1, 28);
        for (size_t i = 1; i < v.size(); ++i)
            if (!dash || (i % 2)) dl->AddLine(v[i - 1], v[i], ink, w * k);
    }
    void dashed(float x0, float y0, float x1, float y1, float dash = 0.17f, ImU32 col = 0, float k = 1.0f) const {
        const float len = std::hypot(x1 - x0, y1 - y0);
        const int n = std::max(1, (int)(len / dash));
        for (int i = 0; i < n; i += 2) {
            const float t0 = (float)i / (float)n, t1 = std::min(1.0f, (float)(i + 1) / (float)n);
            dl->AddLine(p(x0 + (x1 - x0) * t0, y0 + (y1 - y0) * t0), p(x0 + (x1 - x0) * t1, y0 + (y1 - y0) * t1),
                        col ? col : ink, w * k);
        }
    }
    // A filled arrow head at (x1, y1), pointing away from (x0, y0).
    void head(float x0, float y0, float x1, float y1, float len = 0.30f) const {
        float dx = x1 - x0, dy = y1 - y0;
        const float l = std::max(1e-6f, std::hypot(dx, dy));
        dx /= l;
        dy /= l;
        const float bx = x1 - dx * len, by = y1 - dy * len, nx = -dy * len * 0.55f, ny = dx * len * 0.55f;
        dl->AddTriangleFilled(p(x1, y1), p(bx + nx, by + ny), p(bx - nx, by - ny), ink);
    }
    void arrow(float x0, float y0, float x1, float y1, float len = 0.30f) const {
        const float l = std::max(1e-6f, std::hypot(x1 - x0, y1 - y0));
        const float t = std::max(0.0f, 1.0f - len * 0.6f / l);
        line(x0, y0, x0 + (x1 - x0) * t, y0 + (y1 - y0) * t);
        head(x0, y0, x1, y1, len);
    }
    std::vector<ImVec2> bez(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3,
                            int n = 20) const {
        std::vector<ImVec2> out;
        for (int i = 0; i <= n; ++i) {
            const float t = (float)i / (float)n, u = 1.0f - t;
            const float x = u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3;
            const float y = u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3;
            out.push_back(p(x, y));
        }
        return out;
    }
    void rect(float x0, float y0, float x1, float y1, float k = 1.0f) const {
        poly({x0, y0, x1, y0, x1, y1, x0, y1}, true, k);
    }

    // --- fills (the body, in tone) ---------------------------------------------------------------
    void fill(std::initializer_list<float> xy, ImU32 col = 0) const {
        const std::vector<ImVec2> v = pts(xy);
        dl->AddConvexPolyFilled(v.data(), (int)v.size(), col ? col : tone);
    }
    void fill_pts(const std::vector<ImVec2>& v, ImU32 col = 0) const {
        if (v.size() >= 3) dl->AddConcavePolyFilled(v.data(), (int)v.size(), col ? col : tone);
    }
    void rect_fill(float x0, float y0, float x1, float y1, ImU32 col = 0) const {
        dl->AddRectFilled(p(x0, y0), p(x1, y1), col ? col : tone);
    }
    void disk(float x, float y, float r, ImU32 col = 0) const {
        dl->AddCircleFilled(p(x, y), r * h, col ? col : tone);
    }
    void ellipse_fill(float x, float y, float rx, float ry, ImU32 col = 0) const {
        std::vector<ImVec2> v = arc_pts(x, y, rx, ry, 0.0f, 2.0f * kPi, 28);
        v.pop_back();
        dl->AddConvexPolyFilled(v.data(), (int)v.size(), col ? col : tone);
    }
    // A sketch point: a small square, solid body, inked edge.
    void node(float x, float y, float r = 0.15f) const {
        const ImVec2 a = p(x - r, y - r), b = p(x + r, y + r);
        dl->AddRectFilled(a, b, tone);
        dl->AddRect(a, b, ink, 0.0f, 0, std::max(1.0f, w * 0.8f));
    }
    // Isometric cube: solid silhouette, inked edges.
    void cube(float s = 1.0f, float ox = 0.0f, float oy = 0.0f) const {
        auto X = [&](float v) { return ox + v * s; };
        auto Y = [&](float v) { return oy + v * s; };
        fill({X(-0.78f), Y(-0.38f), X(0.0f), Y(-0.80f), X(0.78f), Y(-0.38f), X(0.78f), Y(0.44f), X(0.0f), Y(0.86f),
              X(-0.78f), Y(0.44f)});
        poly({X(-0.78f), Y(-0.38f), X(0.0f), Y(-0.80f), X(0.78f), Y(-0.38f), X(0.0f), Y(0.04f)}, true);
        line(X(-0.78f), Y(-0.38f), X(-0.78f), Y(0.44f));
        line(X(0.78f), Y(-0.38f), X(0.78f), Y(0.44f));
        line(X(0.0f), Y(0.04f), X(0.0f), Y(0.86f));
        poly({X(-0.78f), Y(0.44f), X(0.0f), Y(0.86f), X(0.78f), Y(0.44f)}, false);
    }
};

// Scale a colour's linear value, keeping its alpha.
ImU32 scaled(ImU32 col, float k) {
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(col);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(v.x * k, v.y * k, v.z * k, v.w));
}

} // namespace

// The body tone: the ink at about a third of its brightness on screen. Values
// are linear (the swapchain is sRGB), so ~0.17 linear lands near 45% on screen.
ImU32 tone_of(ImU32 ink) { return scaled(ink, 0.17f); }

void draw(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 ink) {
    draw(dl, icon, c, size, ink, tone_of(ink));
}

void draw(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 ink, ImU32 tone) {
    Pen q{dl, c, size * 0.5f, ink, tone, IM_COL32(1, 1, 1, 255), std::max(1.0f, size / 13.5f)};
    switch (icon) {
        case Icon::None: break;

        // --- create ------------------------------------------------------------------------------
        case Icon::Sketch: {
            q.fill({-0.92f, 0.32f, 0.0f, 0.80f, 0.92f, 0.32f, 0.0f, -0.16f});
            // the pencil
            q.poly({0.76f, -0.88f, 0.98f, -0.66f, 0.08f, 0.24f, -0.14f, 0.02f}, true);
            q.fill({-0.14f, 0.02f, 0.08f, 0.24f, -0.24f, 0.34f}, ink);
            break;
        }
        case Icon::Extrude: {
            q.fill({-0.84f, 0.46f, 0.0f, 0.88f, 0.84f, 0.46f, 0.0f, 0.04f});
            q.poly({-0.84f, 0.46f, 0.0f, 0.88f, 0.84f, 0.46f, 0.0f, 0.04f}, true);
            q.dashed(-0.84f, 0.46f, -0.84f, -0.34f, 0.16f, q.tone, 1.2f);
            q.dashed(0.84f, 0.46f, 0.84f, -0.34f, 0.16f, q.tone, 1.2f);
            q.arrow(0.0f, 0.46f, 0.0f, -0.92f, 0.34f);
            break;
        }
        case Icon::Revolve: {
            q.dashed(-0.25f, -0.95f, -0.25f, 0.95f, 0.15f, q.tone, 1.3f);
            q.rect_fill(0.05f, -0.64f, 0.64f, 0.16f);
            q.rect(0.05f, -0.64f, 0.64f, 0.16f);
            q.ellipse(-0.25f, 0.52f, 0.70f, 0.25f, 0.25f * kPi, 1.75f * kPi, false, 1.2f);
            q.head(-0.25f + 0.70f * std::cos(1.68f * kPi), 0.52f + 0.25f * std::sin(1.68f * kPi),
                   -0.25f + 0.70f * std::cos(1.80f * kPi), 0.52f + 0.25f * std::sin(1.80f * kPi), 0.30f);
            break;
        }
        case Icon::Sweep: {
            q.stroke(q.bez(-0.68f, 0.56f, -0.1f, 0.66f, 0.0f, -0.56f, 0.84f, -0.60f), false, 2.6f, q.tone);
            q.stroke(q.bez(-0.68f, 0.56f, -0.1f, 0.66f, 0.0f, -0.56f, 0.84f, -0.60f), false, 1.0f);
            q.ellipse_fill(-0.68f, 0.56f, 0.17f, 0.36f);
            q.ellipse(-0.68f, 0.56f, 0.17f, 0.36f);
            q.ellipse(0.84f, -0.60f, 0.11f, 0.24f, 0.0f, 2.0f * kPi, true);
            break;
        }
        case Icon::Loft: {
            q.fill({-0.80f, 0.56f, -0.38f, -0.63f, 0.38f, -0.63f, 0.80f, 0.56f});
            q.ellipse_fill(0.0f, 0.56f, 0.80f, 0.25f);
            q.ellipse(0.0f, 0.56f, 0.80f, 0.25f);
            q.rect_fill(-0.38f, -0.82f, 0.38f, -0.46f, q.hole);
            q.rect(-0.38f, -0.82f, 0.38f, -0.46f);
            q.line(-0.80f, 0.56f, -0.38f, -0.64f);
            q.line(0.80f, 0.56f, 0.38f, -0.64f);
            break;
        }
        case Icon::Box: q.cube(); break;
        case Icon::Cylinder: {
            q.rect_fill(-0.70f, -0.56f, 0.70f, 0.56f);
            q.ellipse_fill(0.0f, 0.56f, 0.70f, 0.25f);
            q.ellipse_fill(0.0f, -0.56f, 0.70f, 0.25f);
            q.ellipse(0.0f, -0.56f, 0.70f, 0.25f);
            q.line(-0.70f, -0.56f, -0.70f, 0.56f);
            q.line(0.70f, -0.56f, 0.70f, 0.56f);
            q.ellipse(0.0f, 0.56f, 0.70f, 0.25f, 0.0f, kPi);
            break;
        }
        case Icon::Sphere: {
            q.disk(0.0f, 0.0f, 0.84f);
            q.circle(0.0f, 0.0f, 0.84f);
            q.ellipse(0.0f, 0.0f, 0.84f, 0.28f, 0.0f, kPi);
            break;
        }
        case Icon::Torus: {
            q.ellipse_fill(0.0f, 0.0f, 0.90f, 0.54f);
            q.ellipse(0.0f, 0.0f, 0.90f, 0.54f);
            q.ellipse_fill(0.0f, 0.0f, 0.36f, 0.15f, q.hole);
            q.ellipse(0.0f, 0.0f, 0.36f, 0.15f, 0.0f, kPi);
            q.ellipse(0.0f, 0.06f, 0.30f, 0.12f, kPi, 2.0f * kPi);
            break;
        }
        case Icon::Cone: {
            q.fill({-0.72f, 0.56f, 0.0f, -0.86f, 0.72f, 0.56f});
            q.ellipse_fill(0.0f, 0.56f, 0.72f, 0.25f);
            q.ellipse(0.0f, 0.56f, 0.72f, 0.25f);
            q.line(-0.72f, 0.56f, 0.0f, -0.86f);
            q.line(0.72f, 0.56f, 0.0f, -0.86f);
            break;
        }

        // --- modify --------------------------------------------------------------------------------
        case Icon::Fillet:
        case Icon::SketchFillet: {
            std::vector<ImVec2> body = {q.p(-0.78f, 0.86f), q.p(-0.78f, -0.06f)};
            for (const ImVec2& v : q.arc_pts(-0.04f, -0.06f, 0.74f, 0.74f, kPi, 1.5f * kPi, 14)) body.push_back(v);
            body.push_back(q.p(0.86f, -0.80f));
            body.push_back(q.p(0.86f, 0.86f));
            q.fill_pts(body);
            q.line(-0.78f, 0.86f, -0.78f, -0.06f);
            q.line(-0.04f, -0.80f, 0.86f, -0.80f);
            q.arc(-0.04f, -0.06f, 0.74f, kPi, 1.5f * kPi, 1.9f);
            q.dashed(-0.78f, -0.06f, -0.78f, -0.80f, 0.12f, 0, 0.8f);
            q.dashed(-0.78f, -0.80f, -0.04f, -0.80f, 0.12f, 0, 0.8f);
            break;
        }
        case Icon::Chamfer: {
            q.fill({-0.78f, 0.86f, -0.78f, -0.06f, -0.04f, -0.80f, 0.86f, -0.80f, 0.86f, 0.86f});
            q.line(-0.78f, 0.86f, -0.78f, -0.06f);
            q.line(-0.04f, -0.80f, 0.86f, -0.80f);
            q.line(-0.78f, -0.06f, -0.04f, -0.80f, 1.9f);
            q.dashed(-0.78f, -0.06f, -0.78f, -0.80f, 0.12f, 0, 0.8f);
            q.dashed(-0.78f, -0.80f, -0.04f, -0.80f, 0.12f, 0, 0.8f);
            break;
        }
        case Icon::Shell: {
            q.fill_pts(q.pts({-0.84f, -0.64f, -0.84f, 0.80f, 0.84f, 0.80f, 0.84f, -0.64f, 0.50f, -0.64f, 0.50f,
                              0.46f, -0.50f, 0.46f, -0.50f, -0.64f}));
            q.poly({-0.84f, -0.64f, -0.84f, 0.80f, 0.84f, 0.80f, 0.84f, -0.64f, 0.50f, -0.64f, 0.50f, 0.46f, -0.50f,
                    0.46f, -0.50f, -0.64f},
                   true);
            break;
        }
        case Icon::Draft: {
            q.fill({-0.44f, -0.78f, 0.44f, -0.78f, 0.82f, 0.78f, -0.82f, 0.78f});
            q.poly({0.44f, -0.78f, -0.44f, -0.78f, -0.82f, 0.78f, 0.82f, 0.78f}, false);
            q.line(0.44f, -0.78f, 0.82f, 0.78f, 1.9f);
            q.dashed(0.44f, -0.78f, 0.44f, 0.78f, 0.13f, 0, 0.8f);
            break;
        }
        case Icon::Hole: {
            q.rect_fill(-0.84f, -0.84f, 0.84f, 0.84f);
            q.rect(-0.84f, -0.84f, 0.84f, 0.84f);
            q.disk(0.0f, 0.0f, 0.40f, q.hole);
            q.circle(0.0f, 0.0f, 0.40f, 1.5f);
            break;
        }
        case Icon::PushPull: {
            q.fill({-0.86f, 0.30f, 0.0f, 0.64f, 0.86f, 0.30f, 0.0f, -0.04f});
            q.poly({-0.86f, 0.30f, 0.0f, 0.64f, 0.86f, 0.30f, 0.0f, -0.04f}, true);
            q.arrow(0.0f, 0.30f, 0.0f, -0.94f, 0.32f);
            q.arrow(0.0f, 0.30f, 0.0f, 0.98f, 0.26f);
            break;
        }
        case Icon::Union:
        case Icon::Subtract:
        case Icon::Intersect: {
            const float d = 0.30f, r = 0.56f;
            const float th = std::acos(d / r); // where the circles cross, seen from either centre
            if (icon == Icon::Union) {
                q.disk(-d, 0.0f, r);
                q.disk(d, 0.0f, r);
                q.arc(-d, 0.0f, r, th, 2.0f * kPi - th, 1.2f);
                q.arc(d, 0.0f, r, -(kPi - th), kPi - th, 1.2f);
            } else if (icon == Icon::Subtract) {
                // the left disk with the right one taken out
                std::vector<ImVec2> v = q.arc_pts(-d, 0.0f, r, r, th, 2.0f * kPi - th, 20);
                for (const ImVec2& pt : q.arc_pts(d, 0.0f, r, r, kPi + th, kPi - th, 14)) v.push_back(pt);
                q.fill_pts(v);
                q.stroke(v, true, 1.2f);
                q.ellipse(d, 0.0f, r, r, 0.0f, 2.0f * kPi, true, 0.8f);
            } else {
                std::vector<ImVec2> v = q.arc_pts(-d, 0.0f, r, r, -th, th, 12);
                for (const ImVec2& pt : q.arc_pts(d, 0.0f, r, r, kPi - th, kPi + th, 12)) v.push_back(pt);
                q.fill_pts(v);
                q.ellipse(-d, 0.0f, r, r, 0.0f, 2.0f * kPi, true, 0.8f);
                q.ellipse(d, 0.0f, r, r, 0.0f, 2.0f * kPi, true, 0.8f);
                q.stroke(v, true, 1.5f);
            }
            break;
        }
        case Icon::Split: {
            const float nx = 0.644f * 0.08f, ny = 0.766f * 0.08f;
            q.fill({-0.72f - nx, -0.72f - ny, 0.72f - nx, -0.72f - ny, 0.72f - nx, -0.606f - ny, -0.72f - nx,
                    0.606f - ny});
            q.fill({-0.72f + nx, 0.606f + ny, 0.72f + nx, -0.606f + ny, 0.72f + nx, 0.72f + ny, -0.72f + nx,
                    0.72f + ny});
            q.line(-0.96f, 0.81f, 0.96f, -0.81f, 1.5f);
            break;
        }
        case Icon::Mirror: {
            q.dashed(0.0f, -0.96f, 0.0f, 0.96f, 0.15f, 0, 0.9f);
            q.fill({-0.84f, 0.64f, -0.18f, 0.64f, -0.18f, -0.58f});
            q.poly({-0.84f, 0.64f, -0.18f, 0.64f, -0.18f, -0.58f}, true);
            q.poly({0.84f, 0.64f, 0.18f, 0.64f, 0.18f, -0.58f}, true, 1.2f);
            break;
        }
        case Icon::Pattern: {
            q.rect_fill(-0.84f, -0.84f, -0.20f, -0.20f);
            q.rect(-0.84f, -0.84f, -0.20f, -0.20f);
            q.rect(0.20f, -0.84f, 0.84f, -0.20f);
            q.rect(-0.84f, 0.20f, -0.20f, 0.84f);
            q.rect(0.20f, 0.20f, 0.84f, 0.84f);
            break;
        }
        case Icon::Polar: {
            for (int i = 0; i < 6; ++i) {
                const float a = (float)i / 6.0f * 2.0f * kPi - 0.5f * kPi;
                if (i == 0) q.disk(0.64f * std::cos(a), 0.64f * std::sin(a), 0.19f);
                q.circle(0.64f * std::cos(a), 0.64f * std::sin(a), 0.19f);
            }
            q.dot(0.0f, 0.0f, 0.11f);
            break;
        }
        case Icon::Move: {
            q.rect_fill(-0.26f, -0.26f, 0.26f, 0.26f);
            q.arrow(0.0f, 0.0f, 0.94f, 0.0f, 0.30f);
            q.arrow(0.0f, 0.0f, -0.94f, 0.0f, 0.30f);
            q.arrow(0.0f, 0.0f, 0.0f, 0.94f, 0.30f);
            q.arrow(0.0f, 0.0f, 0.0f, -0.94f, 0.30f);
            break;
        }
        case Icon::DeleteFace: {
            q.fill({-0.86f, 0.30f, 0.0f, 0.74f, 0.86f, 0.30f, 0.0f, -0.14f});
            q.poly({-0.86f, 0.30f, 0.0f, 0.74f, 0.86f, 0.30f, 0.0f, -0.14f}, true);
            q.line(-0.32f, -0.88f, 0.32f, -0.30f, 1.5f);
            q.line(-0.32f, -0.30f, 0.32f, -0.88f, 1.5f);
            break;
        }
        case Icon::Import: {
            q.rect_fill(-0.84f, 0.30f, 0.84f, 0.84f);
            q.poly({-0.84f, 0.06f, -0.84f, 0.84f, 0.84f, 0.84f, 0.84f, 0.06f}, false);
            q.arrow(0.0f, -0.94f, 0.0f, 0.52f, 0.34f);
            break;
        }

        // --- curves and surfaces ---------------------------------------------------------------------
        case Icon::Curve: {
            q.stroke(q.bez(-0.84f, 0.62f, -0.2f, 1.0f, 0.2f, -1.0f, 0.84f, -0.62f), false, 1.3f);
            q.node(-0.84f, 0.62f);
            q.node(0.0f, 0.0f);
            q.node(0.84f, -0.62f);
            break;
        }
        case Icon::ControlCurve: {
            q.stroke(q.pts({-0.84f, 0.70f, -0.30f, -0.76f, 0.30f, 0.76f, 0.84f, -0.70f}), false, 1.4f, q.tone);
            q.stroke(q.bez(-0.84f, 0.70f, -0.30f, -0.76f, 0.30f, 0.76f, 0.84f, -0.70f), false, 1.3f);
            q.node(-0.30f, -0.76f, 0.13f);
            q.node(0.30f, 0.76f, 0.13f);
            break;
        }
        case Icon::Helix: {
            q.ellipse_fill(0.0f, 0.86f, 0.62f, 0.16f);
            ImVec2 prev = q.p(0.0f, 0.9f);
            const int n = 48;
            for (int i = 1; i <= n; ++i) {
                const float t = (float)i / (float)n;
                const float a = t * 3.0f * 2.0f * kPi;
                const ImVec2 r = q.p(0.62f * std::sin(a), 0.9f - 1.8f * t + 0.14f * std::cos(a));
                dl->AddLine(prev, r, ink, q.w * 1.2f);
                prev = r;
            }
            break;
        }
        case Icon::Surface: {
            std::vector<ImVec2> top = q.bez(-0.84f, -0.46f, -0.3f, -0.92f, 0.3f, -0.18f, 0.84f, -0.58f);
            std::vector<ImVec2> bot = q.bez(-0.84f, 0.58f, -0.3f, 0.18f, 0.3f, 0.92f, 0.84f, 0.46f);
            std::vector<ImVec2> region = top;
            region.insert(region.end(), bot.rbegin(), bot.rend());
            q.fill_pts(region);
            q.stroke(top, false);
            q.stroke(bot, false);
            q.line(-0.84f, -0.46f, -0.84f, 0.58f);
            q.line(0.84f, -0.58f, 0.84f, 0.46f);
            break;
        }
        case Icon::Patch: {
            std::vector<ImVec2> a = q.bez(-0.86f, 0.0f, -0.86f, -0.92f, 0.86f, -0.92f, 0.86f, 0.0f);
            std::vector<ImVec2> b = q.bez(0.86f, 0.0f, 0.6f, 0.6f, -0.6f, 0.9f, -0.86f, 0.0f);
            a.insert(a.end(), b.begin() + 1, b.end());
            q.fill_pts(a);
            q.stroke(a, true, 1.2f);
            break;
        }
        case Icon::PlanarSurface: {
            q.fill({-0.90f, 0.28f, 0.0f, 0.76f, 0.90f, 0.28f, 0.0f, -0.20f});
            q.poly({-0.90f, 0.28f, 0.0f, 0.76f, 0.90f, 0.28f, 0.0f, -0.20f}, true, 1.2f);
            break;
        }
        case Icon::ExtrudeCurve: {
            std::vector<ImVec2> bot = q.bez(-0.84f, 0.62f, -0.4f, 0.98f, 0.3f, 0.30f, 0.84f, 0.62f);
            std::vector<ImVec2> top = q.bez(-0.84f, -0.42f, -0.4f, -0.06f, 0.3f, -0.74f, 0.84f, -0.42f);
            std::vector<ImVec2> region = top;
            region.insert(region.end(), bot.rbegin(), bot.rend());
            q.fill_pts(region);
            q.stroke(bot, false, 1.4f);
            q.stroke(top, false);
            q.line(-0.84f, 0.62f, -0.84f, -0.42f);
            q.line(0.84f, 0.62f, 0.84f, -0.42f);
            break;
        }
        case Icon::RevolveSurface: {
            q.dashed(-0.25f, -0.95f, -0.25f, 0.95f, 0.15f, q.tone, 1.3f);
            q.stroke(q.bez(0.1f, -0.7f, 0.7f, -0.4f, 0.2f, 0.2f, 0.55f, 0.45f), false, 1.4f);
            q.ellipse(-0.25f, 0.58f, 0.70f, 0.25f, 0.25f * kPi, 1.75f * kPi);
            break;
        }
        case Icon::Join: {
            q.rect_fill(-0.88f, -0.48f, -0.04f, 0.48f);
            q.rect_fill(0.04f, -0.48f, 0.88f, 0.48f);
            q.rect(-0.88f, -0.48f, 0.88f, 0.48f);
            q.line(0.0f, -0.48f, 0.0f, 0.48f, 1.6f);
            break;
        }
        case Icon::Cap: {
            q.rect_fill(-0.80f, -0.40f, 0.80f, 0.82f);
            q.poly({-0.80f, -0.40f, -0.80f, 0.82f, 0.80f, 0.82f, 0.80f, -0.40f}, false);
            q.line(-0.94f, -0.74f, 0.94f, -0.74f, 1.8f);
            break;
        }
        case Icon::Thicken:
        case Icon::OffsetSurface: {
            std::vector<ImVec2> outer = q.arc_pts(0.0f, 1.05f, 1.15f, 1.15f, 1.23f * kPi, 1.77f * kPi, 18);
            std::vector<ImVec2> inner = q.arc_pts(0.0f, 1.05f, 0.76f, 0.76f, 1.23f * kPi, 1.77f * kPi, 18);
            if (icon == Icon::Thicken) {
                std::vector<ImVec2> band = outer;
                band.insert(band.end(), inner.rbegin(), inner.rend());
                q.fill_pts(band);
                q.stroke(band, true);
            } else {
                q.stroke(outer, false, 2.6f, q.tone);
                for (size_t i = 1; i < inner.size(); i += 2) dl->AddLine(inner[i - 1], inner[i], ink, q.w * 1.2f);
            }
            break;
        }

        // --- sketch: draw and edit -------------------------------------------------------------------
        case Icon::Line: {
            q.line(-0.70f, 0.62f, 0.70f, -0.62f, 1.3f);
            q.node(-0.70f, 0.62f);
            q.node(0.70f, -0.62f);
            break;
        }
        case Icon::Rectangle: {
            q.rect_fill(-0.82f, -0.58f, 0.82f, 0.58f);
            q.rect(-0.82f, -0.58f, 0.82f, 0.58f, 1.2f);
            break;
        }
        case Icon::Circle: {
            q.disk(0.0f, 0.0f, 0.80f);
            q.circle(0.0f, 0.0f, 0.80f, 1.2f);
            q.dot(0.0f, 0.0f, 0.11f);
            break;
        }
        case Icon::Arc: {
            q.dashed(0.0f, 0.42f, 0.86f * std::cos(1.12f * kPi), 0.42f + 0.86f * std::sin(1.12f * kPi), 0.14f, q.tone,
                     1.2f);
            q.dashed(0.0f, 0.42f, 0.86f * std::cos(1.88f * kPi), 0.42f + 0.86f * std::sin(1.88f * kPi), 0.14f, q.tone,
                     1.2f);
            q.arc(0.0f, 0.42f, 0.86f, 1.12f * kPi, 1.88f * kPi, 1.3f);
            q.node(0.86f * std::cos(1.12f * kPi), 0.42f + 0.86f * std::sin(1.12f * kPi));
            q.node(0.86f * std::cos(1.88f * kPi), 0.42f + 0.86f * std::sin(1.88f * kPi));
            break;
        }
        case Icon::Slot: {
            std::vector<ImVec2> v = q.arc_pts(-0.44f, 0.0f, 0.44f, 0.44f, 0.5f * kPi, 1.5f * kPi, 12);
            for (const ImVec2& pt : q.arc_pts(0.44f, 0.0f, 0.44f, 0.44f, -0.5f * kPi, 0.5f * kPi, 12)) v.push_back(pt);
            q.fill_pts(v);
            q.stroke(v, true, 1.2f);
            break;
        }
        case Icon::Spline: {
            q.stroke(q.bez(-0.86f, 0.50f, -0.4f, -0.9f, 0.3f, 0.9f, 0.86f, -0.50f), false, 1.3f);
            q.node(-0.86f, 0.50f, 0.14f);
            q.node(-0.24f, -0.08f, 0.13f);
            q.node(0.30f, 0.12f, 0.13f);
            q.node(0.86f, -0.50f, 0.14f);
            break;
        }
        case Icon::Polygon: {
            q.fill({0.84f, 0.0f, 0.42f, 0.73f, -0.42f, 0.73f, -0.84f, 0.0f, -0.42f, -0.73f, 0.42f, -0.73f});
            q.poly({0.84f, 0.0f, 0.42f, 0.73f, -0.42f, 0.73f, -0.84f, 0.0f, -0.42f, -0.73f, 0.42f, -0.73f}, true, 1.2f);
            break;
        }
        case Icon::Trim: {
            q.line(-0.90f, 0.28f, 0.10f, 0.28f, 1.3f);
            q.dashed(0.10f, 0.28f, 0.90f, 0.28f, 0.12f, q.tone, 2.2f);
            q.line(0.10f, -0.90f, 0.10f, 0.90f, 1.3f);
            q.node(0.10f, 0.28f);
            break;
        }
        case Icon::Offset: {
            q.arc(0.0f, 0.62f, 0.44f, kPi, 2.0f * kPi, 2.6f, q.tone);
            q.arc(0.0f, 0.62f, 0.86f, kPi, 2.0f * kPi, 1.3f);
            break;
        }
        case Icon::Project: {
            q.cube(0.50f, 0.0f, -0.46f);
            q.dashed(-0.39f, -0.24f, -0.39f, 0.64f, 0.12f, 0, 0.9f);
            q.dashed(0.39f, -0.24f, 0.39f, 0.64f, 0.12f, 0, 0.9f);
            q.line_c(-0.94f, 0.68f, 0.94f, 0.68f, q.tone, 2.2f);
            q.line(-0.39f, 0.68f, 0.39f, 0.68f, 2.0f);
            break;
        }
        case Icon::Construction: {
            q.dashed(-0.80f, 0.70f, 0.80f, -0.70f, 0.15f, 0, 1.3f);
            q.node(-0.80f, 0.70f);
            q.node(0.80f, -0.70f);
            break;
        }
        case Icon::Dimension: {
            q.line_c(-0.80f, -0.44f, -0.80f, 0.66f, q.tone, 1.6f);
            q.line_c(0.80f, -0.44f, 0.80f, 0.66f, q.tone, 1.6f);
            q.arrow(0.0f, 0.20f, -0.78f, 0.20f, 0.30f);
            q.arrow(0.0f, 0.20f, 0.78f, 0.20f, 0.30f);
            q.rect_fill(-0.34f, -0.46f, 0.34f, -0.20f, ink);
            break;
        }

        // --- sketch: constraints ----------------------------------------------------------------------
        case Icon::Coincident: {
            q.line_c(-0.86f, 0.64f, 0.0f, 0.0f, q.tone, 2.0f);
            q.line_c(0.0f, 0.0f, 0.86f, 0.42f, q.tone, 2.0f);
            q.disk(0.0f, 0.0f, 0.30f, q.hole);
            q.circle(0.0f, 0.0f, 0.30f, 1.3f);
            q.dot(0.0f, 0.0f, 0.13f);
            break;
        }
        case Icon::Horizontal: {
            q.line_c(-0.62f, 0.48f, 0.62f, 0.48f, q.tone, 2.6f);
            q.arrow(0.0f, -0.10f, -0.92f, -0.10f, 0.32f);
            q.arrow(0.0f, -0.10f, 0.92f, -0.10f, 0.32f);
            break;
        }
        case Icon::Vertical: {
            q.line_c(0.48f, -0.62f, 0.48f, 0.62f, q.tone, 2.6f);
            q.arrow(-0.10f, 0.0f, -0.10f, -0.92f, 0.32f);
            q.arrow(-0.10f, 0.0f, -0.10f, 0.92f, 0.32f);
            break;
        }
        case Icon::Parallel: {
            q.line_c(-0.80f, 0.54f, 0.20f, -0.76f, q.tone, 2.6f);
            q.line(-0.20f, 0.76f, 0.80f, -0.54f, 1.4f);
            break;
        }
        case Icon::Perpendicular: {
            q.line_c(-0.86f, 0.68f, 0.86f, 0.68f, q.tone, 2.6f);
            q.line(0.0f, 0.68f, 0.0f, -0.86f, 1.4f);
            q.poly({0.0f, 0.36f, 0.32f, 0.36f, 0.32f, 0.68f}, false, 1.2f);
            break;
        }
        case Icon::Tangent: {
            q.disk(0.0f, 0.20f, 0.56f);
            q.circle(0.0f, 0.20f, 0.56f);
            q.line(-0.92f, -0.36f, 0.92f, -0.36f, 1.4f);
            q.dot(0.0f, -0.36f, 0.12f);
            break;
        }
        case Icon::Equal: {
            q.rect_fill(-0.72f, -0.40f, 0.72f, -0.14f, ink);
            q.rect_fill(-0.72f, 0.14f, 0.72f, 0.40f, ink);
            break;
        }
        case Icon::Concentric: {
            q.disk(0.0f, 0.0f, 0.82f);
            q.circle(0.0f, 0.0f, 0.82f);
            q.disk(0.0f, 0.0f, 0.38f, q.hole);
            q.circle(0.0f, 0.0f, 0.38f, 1.3f);
            q.dot(0.0f, 0.0f, 0.10f);
            break;
        }
        case Icon::Midpoint: {
            q.line_c(-0.88f, 0.54f, 0.88f, -0.54f, q.tone, 2.4f);
            q.fill({0.0f, -0.30f, 0.28f, 0.0f, 0.0f, 0.30f, -0.28f, 0.0f}, ink);
            break;
        }
        case Icon::Symmetric: {
            q.dashed(0.0f, -0.94f, 0.0f, 0.94f, 0.15f, q.tone, 1.8f);
            q.dot(-0.62f, -0.12f, 0.16f);
            q.dot(0.62f, -0.12f, 0.16f);
            q.arc(0.0f, 0.12f, 0.62f, 0.15f * kPi, 0.85f * kPi, 1.2f);
            break;
        }
        case Icon::Fix: {
            q.rect_fill(-0.54f, -0.06f, 0.54f, 0.80f);
            q.rect(-0.54f, -0.06f, 0.54f, 0.80f);
            q.arc(0.0f, -0.06f, 0.34f, kPi, 2.0f * kPi, 1.3f);
            q.dot(0.0f, 0.36f, 0.11f);
            break;
        }
        case Icon::Collinear: {
            q.line_c(-0.94f, 0.56f, 0.94f, -0.56f, q.tone, 2.4f);
            q.line(-0.88f, 0.52f, -0.20f, 0.12f, 1.5f);
            q.line(0.20f, -0.12f, 0.88f, -0.52f, 1.5f);
            break;
        }

        // --- sketch session ------------------------------------------------------------------------------
        case Icon::Finish: {
            q.poly({-0.72f, 0.04f, -0.22f, 0.54f, 0.76f, -0.56f}, false, 1.7f);
            break;
        }
        case Icon::LookAt: {
            // a plane seen square-on, and the eye in front of it
            q.rect_fill(-0.36f, -0.80f, 0.86f, 0.42f);
            q.rect(-0.36f, -0.80f, 0.86f, 0.42f);
            q.ellipse(-0.40f, 0.52f, 0.52f, 0.30f, 0.0f, 2.0f * kPi, false, 1.1f);
            q.dot(-0.40f, 0.52f, 0.14f);
            break;
        }
        case Icon::Discard: {
            q.line(-0.56f, -0.56f, 0.56f, 0.56f, 1.5f);
            q.line(-0.56f, 0.56f, 0.56f, -0.56f, 1.5f);
            break;
        }

        // --- selection modes ---------------------------------------------------------------------------------
        case Icon::ModeObject: q.cube(0.94f); break;
        case Icon::ModePoint: {
            q.fill({-0.76f, 0.64f, 0.0f, -0.74f, 0.76f, 0.64f});
            q.dot(-0.76f, 0.64f, 0.19f);
            q.dot(0.0f, -0.74f, 0.19f);
            q.dot(0.76f, 0.64f, 0.19f);
            break;
        }
        case Icon::ModeEdge: {
            q.fill({-0.76f, 0.64f, 0.0f, -0.74f, 0.76f, 0.64f});
            q.line(-0.76f, 0.64f, 0.0f, -0.74f, 2.2f);
            break;
        }
        case Icon::ModeFace: {
            q.fill({-0.76f, 0.64f, 0.0f, -0.74f, 0.76f, 0.64f}, ink);
            break;
        }

        // --- timeline transport ------------------------------------------------------------------------------
        case Icon::First: {
            q.line(-0.56f, -0.56f, -0.56f, 0.56f, 1.4f);
            q.fill({0.56f, -0.56f, 0.56f, 0.56f, -0.36f, 0.0f}, ink);
            break;
        }
        case Icon::Prev: q.fill({0.42f, -0.56f, 0.42f, 0.56f, -0.50f, 0.0f}, ink); break;
        case Icon::Next: q.fill({-0.42f, -0.56f, -0.42f, 0.56f, 0.50f, 0.0f}, ink); break;
        case Icon::Last: {
            q.line(0.56f, -0.56f, 0.56f, 0.56f, 1.4f);
            q.fill({-0.56f, -0.56f, -0.56f, 0.56f, 0.36f, 0.0f}, ink);
            break;
        }

        // --- frames ------------------------------------------------------------------------------------------
        case Icon::Rail: {
            // the T-slot profile end-on: a square, a slot in every side, a core bore
            q.rect_fill(-0.80f, -0.80f, 0.80f, 0.80f);
            const float s = 0.16f, d = 0.30f;
            q.rect_fill(-s, -0.80f, s, -0.80f + d, q.hole);
            q.rect_fill(-s, 0.80f - d, s, 0.80f, q.hole);
            q.rect_fill(-0.80f, -s, -0.80f + d, s, q.hole);
            q.rect_fill(0.80f - d, -s, 0.80f, s, q.hole);
            q.poly({-0.80f, -0.80f, -s, -0.80f, -s, -0.80f + d, s, -0.80f + d, s, -0.80f, 0.80f, -0.80f, 0.80f, -s,
                    0.80f - d, -s, 0.80f - d, s, 0.80f, s, 0.80f, 0.80f, s, 0.80f, s, 0.80f - d, -s, 0.80f - d,
                    -s, 0.80f, -0.80f, 0.80f, -0.80f, s, -0.80f + d, s, -0.80f + d, -s, -0.80f, -s},
                   true);
            q.disk(0.0f, 0.0f, 0.16f, q.hole);
            q.circle(0.0f, 0.0f, 0.16f);
            break;
        }
        case Icon::Bracket: {
            q.fill_pts(q.pts({-0.82f, -0.82f, -0.46f, -0.82f, -0.46f, 0.46f, 0.82f, 0.46f, 0.82f, 0.82f, -0.82f, 0.82f}));
            q.poly({-0.82f, -0.82f, -0.46f, -0.82f, -0.46f, 0.46f, 0.82f, 0.46f, 0.82f, 0.82f, -0.82f, 0.82f}, true);
            q.line(-0.46f, -0.18f, 0.18f, 0.46f, 1.6f);
            q.disk(-0.64f, -0.40f, 0.09f, q.hole);
            q.disk(0.40f, 0.64f, 0.09f, q.hole);
            break;
        }
        case Icon::Mount: {
            q.rect_fill(-0.92f, 0.34f, 0.92f, 0.84f);
            q.rect(-0.92f, 0.34f, 0.92f, 0.84f);
            q.rect_fill(-0.16f, 0.34f, 0.16f, 0.52f, q.hole);
            q.rect(-0.46f, -0.66f, 0.46f, 0.34f, 1.2f);
            q.line(0.0f, -0.40f, 0.0f, 0.56f, 1.6f);
            break;
        }
        case Icon::RailGap: {
            q.rect_fill(-0.92f, -0.84f, -0.52f, 0.84f);
            q.rect_fill(0.52f, -0.84f, 0.92f, 0.84f);
            q.arrow(0.0f, 0.0f, -0.50f, 0.0f, 0.26f);
            q.arrow(0.0f, 0.0f, 0.50f, 0.0f, 0.26f);
            break;
        }
        case Icon::ConnCube: {
            q.cube(0.86f);
            q.dot(-0.34f, 0.24f, 0.10f);
            q.dot(0.34f, 0.24f, 0.10f);
            q.dot(0.0f, -0.36f, 0.10f);
            break;
        }
        case Icon::ConnCap: {
            q.rect_fill(-0.74f, -0.74f, 0.74f, 0.74f);
            q.rect(-0.74f, -0.74f, 0.74f, 0.74f, 1.2f);
            q.rect(-0.40f, -0.40f, 0.40f, 0.40f);
            break;
        }
        case Icon::ConnFoot: {
            q.line(0.0f, -0.92f, 0.0f, 0.40f, 1.6f);
            q.rect_fill(-0.26f, -0.30f, 0.26f, -0.06f);
            q.rect(-0.26f, -0.30f, 0.26f, -0.06f);
            q.ellipse_fill(0.0f, 0.60f, 0.82f, 0.26f);
            q.ellipse(0.0f, 0.60f, 0.82f, 0.26f);
            break;
        }

        // --- view layouts --------------------------------------------------------------------------------------
        case Icon::Layout1: {
            q.rect_fill(-0.84f, -0.68f, 0.84f, 0.68f);
            q.rect(-0.84f, -0.68f, 0.84f, 0.68f);
            break;
        }
        case Icon::Layout2: {
            q.rect_fill(-0.84f, -0.68f, -0.06f, 0.68f);
            q.rect_fill(0.06f, -0.68f, 0.84f, 0.68f);
            q.rect(-0.84f, -0.68f, 0.84f, 0.68f);
            q.line(0.0f, -0.68f, 0.0f, 0.68f);
            break;
        }
        case Icon::Layout4: {
            q.rect_fill(-0.84f, -0.68f, -0.06f, -0.06f);
            q.rect_fill(0.06f, -0.68f, 0.84f, -0.06f);
            q.rect_fill(-0.84f, 0.06f, -0.06f, 0.68f);
            q.rect_fill(0.06f, 0.06f, 0.84f, 0.68f);
            q.rect(-0.84f, -0.68f, 0.84f, 0.68f);
            q.line(0.0f, -0.68f, 0.0f, 0.68f);
            q.line(-0.84f, 0.0f, 0.84f, 0.0f);
            break;
        }

        // --- rows ----------------------------------------------------------------------------------------------
        case Icon::Eye:
        case Icon::EyeOff: {
            std::vector<ImVec2> v = q.bez(-0.90f, 0.0f, -0.4f, -0.64f, 0.4f, -0.64f, 0.90f, 0.0f, 12);
            std::vector<ImVec2> b = q.bez(0.90f, 0.0f, 0.4f, 0.64f, -0.4f, 0.64f, -0.90f, 0.0f, 12);
            v.insert(v.end(), b.begin() + 1, b.end() - 1);
            if (icon == Icon::Eye) {
                q.fill_pts(v);
                q.stroke(v, true);
                q.dot(0.0f, 0.0f, 0.24f);
            } else {
                q.stroke(v, true, 1.0f, q.tone);
                q.line(-0.72f, 0.72f, 0.72f, -0.72f, 1.2f);
            }
            break;
        }
        case Icon::Plus: {
            q.line(-0.62f, 0.0f, 0.62f, 0.0f, 1.3f);
            q.line(0.0f, -0.62f, 0.0f, 0.62f, 1.3f);
            break;
        }
        case Icon::More: {
            q.dot(-0.56f, 0.0f, 0.13f);
            q.dot(0.0f, 0.0f, 0.13f);
            q.dot(0.56f, 0.0f, 0.13f);
            break;
        }
        case Icon::Parameter: {
            q.line_c(-0.86f, 0.0f, 0.86f, 0.0f, q.tone, 2.4f);
            q.line(-0.86f, 0.0f, 0.24f, 0.0f, 1.4f);
            q.disk(0.24f, 0.0f, 0.28f);
            q.circle(0.24f, 0.0f, 0.28f, 1.2f);
            break;
        }
        case Icon::Body: q.cube(0.82f); break;
        case Icon::SurfaceBody: {
            std::vector<ImVec2> a = q.bez(-0.88f, 0.10f, -0.3f, -0.52f, 0.3f, 0.30f, 0.88f, -0.32f);
            std::vector<ImVec2> b = q.bez(0.88f, -0.32f, 0.70f, 0.12f, 0.5f, 0.52f, 0.10f, 0.68f);
            std::vector<ImVec2> c2 = q.bez(0.10f, 0.68f, -0.2f, 0.62f, -0.5f, 0.52f, -0.88f, 0.10f);
            a.insert(a.end(), b.begin() + 1, b.end());
            a.insert(a.end(), c2.begin() + 1, c2.end() - 1);
            q.fill_pts(a);
            q.stroke(a, true);
            break;
        }
        case Icon::SketchRow: {
            q.fill({-0.90f, 0.24f, 0.0f, 0.72f, 0.90f, 0.24f, 0.0f, -0.24f});
            q.line(-0.42f, 0.26f, 0.28f, -0.04f, 1.3f);
            break;
        }
        case Icon::Chevron: {
            q.poly({-0.30f, -0.56f, 0.30f, 0.0f, -0.30f, 0.56f}, false, 1.3f);
            break;
        }
    }
}

} // namespace photon::icons
