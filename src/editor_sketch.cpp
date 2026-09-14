// Lightweight profile sketching (DESIGN.md: profiles, not a sketch workbench).
// The work plane pins on the first click — the planar face under the cursor,
// else the world grid. Closed loops accumulate until Extrude consumes them,
// Escape (with no command active) discards them, or a new file loads. All
// loop coordinates are double-precision plane-local; the viewport overlay is
// the only render path (no committed geometry until Extrude).
#include "app.hpp"
#include "sketch_snap.hpp"
#include "theme.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace photon {

namespace {

constexpr double kPi = 3.14159265358979323846;

bool project_px(const glm::mat4& vp, const glm::vec2& viewport, const glm::vec3& p,
                glm::vec2* out) {
    glm::vec4 c = vp * glm::vec4(p, 1.0f);
    if (c.w <= 1e-6f) return false;
    glm::vec3 ndc = glm::vec3(c) / c.w;
    out->x = (ndc.x * 0.5f + 0.5f) * viewport.x;
    out->y = (0.5f - ndc.y * 0.5f) * viewport.y;
    return true;
}

SketchSnapHit profile_snap(const geom::PlaneFrame& frame,
                          const std::vector<std::vector<glm::dvec2>>& loops,
                          const std::vector<std::vector<glm::dvec2>>& refs,
                          const std::vector<glm::dvec2>& active,
                          const glm::mat4& vp, const glm::vec2& viewport,
                          const glm::vec2& cursor) {
    std::vector<SketchPathView> paths;
    paths.reserve(loops.size() + refs.size() + 1);
    for (const auto& p : loops) paths.push_back({p, true});
    for (const auto& p : refs) paths.push_back({p, false});
    if (!active.empty()) paths.push_back({active, false});
    glm::dmat4 plane(1.0);
    plane[0] = glm::dvec4(frame.x, 0.0);
    plane[1] = glm::dvec4(frame.y, 0.0);
    plane[2] = glm::dvec4(frame.z, 0.0);
    plane[3] = glm::dvec4(frame.origin, 1.0);
    return query_sketch_snap(paths, plane, vp, viewport, cursor);
}

} // namespace

bool App::is_sketch_cmd(Cmd c) {
    switch (c) {
        case Cmd::SkLine:
        case Cmd::SkRect:
        case Cmd::SkCircle:
        case Cmd::SkSlot:
        case Cmd::SkArc:
        case Cmd::SkOffset:
        case Cmd::SkTrim:
        case Cmd::Extrude:
            return true;
        default:
            return false;
    }
}

void App::sketch_clear() {
    sketch_active_ = false;
    sketch_loops_.clear();
    sketch_pts_.clear();
    sketch_refs_.clear();
    sketch_body_ = EditMesh::kNone;
}

bool App::sketch_set_plane(int plane) {
    if (plane < 0 || plane > 2) return false;
    if (!sketch_loops_.empty() || !sketch_refs_.empty() || !sketch_pts_.empty() || cmd_stage_ > 0) {
        hint_ = "CLEAR PROFILES AND REFERENCES BEFORE CHANGING PLANE";
        return false;
    }
    sketch_frame_ = geom::PlaneFrame{};
    if (plane == 1) {
        sketch_frame_.y = {0, 0, 1};
        sketch_frame_.z = {0, -1, 0};
    } else if (plane == 2) {
        sketch_frame_.x = {0, 1, 0};
        sketch_frame_.y = {0, 0, 1};
        sketch_frame_.z = {1, 0, 0};
    }
    sketch_active_ = true;
    sketch_body_ = EditMesh::kNone;
    hint_ = plane == 0 ? "WORK PLANE XY" : plane == 1 ? "WORK PLANE XZ" : "WORK PLANE YZ";
    return true;
}

void App::sketch_finish_path(std::vector<glm::dvec2> path, bool closed) {
    if (sketch_path_construction_) {
        if (path.size() < 2) return;
        if (closed && path.back() != path.front()) path.push_back(path.front());
        sketch_refs_.push_back(std::move(path));
        hint_ = "REFERENCE ADDED \xC2\xB7 EXCLUDED FROM EXTRUDE";
    } else if (closed && path.size() >= 3) {
        sketch_loops_.push_back(std::move(path));
        hint_ = "PROFILE CLOSED \xC2\xB7 E EXTRUDES";
    }
}

bool App::sketch_pin_plane() {
    if (sketch_active_) return true;

    // Planar face under the cursor pins its plane (and remembers the body so
    // Extrude knows what to union into / cut from).
    const int face = emesh_.empty() ? -1 : pick(EditMode::Face);
    if (face >= 0 && (uint32_t)face < emesh_.faces.size() &&
        emesh_.faces[face].planar) {
        const EditMesh::Face& F = emesh_.faces[face];
        sketch_frame_ = geom::PlaneFrame::from_normal(glm::dvec3(F.center),
                                                      glm::dvec3(F.normal));
        sketch_body_ = F.solid;
        sketch_active_ = true;
        return true;
    }

    // World grid: XY plane through the snapped point (or under the ray).
    glm::vec3 ro, rd;
    cursor_ray(&ro, &rd);
    glm::dvec3 origin(0.0);
    if (cur_snap_.valid()) {
        origin = glm::dvec3(cur_snap_.point);
    } else if (std::fabs(rd.z) > 1e-6f) {
        const float t = -ro.z / rd.z;
        if (t <= 0.0f) return false;
        origin = glm::dvec3(ro + rd * t);
    } else {
        return false;
    }
    sketch_frame_ = geom::PlaneFrame{};
    sketch_frame_.origin = origin;
    sketch_body_ = EditMesh::kNone;
    sketch_active_ = true;
    return true;
}

glm::dvec2 App::sketch_cursor() const {
    glm::vec3 ro, rd;
    cursor_ray(&ro, &rd);
    const glm::dvec3 n = sketch_frame_.z;
    const double denom = glm::dot(glm::dvec3(rd), n);
    if (std::fabs(denom) < 1e-9) return {0.0, 0.0};
    const double t = glm::dot(sketch_frame_.origin - glm::dvec3(ro), n) / denom;
    glm::dvec2 result = sketch_frame_.to_plane(glm::dvec3(ro) + glm::dvec3(rd) * t);
    if (snap_on_) {
        // The fallback XY plane must never steal a pinned XZ/YZ/face plane.
        // Accept object features only when they actually lie on this plane.
        if (cur_snap_.valid() && cur_snap_.type != SnapType::Plane &&
            cur_snap_.type != SnapType::OnFace &&
            std::abs(glm::dot(glm::dvec3(cur_snap_.point) - sketch_frame_.origin, n)) <=
                std::max(double(scene_radius_) * 1e-6, 1e-8))
            result = sketch_frame_.to_plane(glm::dvec3(cur_snap_.point));
        double mx, my;
        glfwGetCursorPos(window_, &mx, &my);
        const auto snap = profile_snap(sketch_frame_, sketch_loops_, sketch_refs_, sketch_pts_,
                                       last_vp_, last_viewport_, glm::vec2(mx, my));
        if (snap.valid()) result = snap.point;
    }
    const bool shift = glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                       glfwGetKey(window_, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
    if (shift && cmd_ == Cmd::SkLine && !sketch_pts_.empty())
        result = sketch_orthogonal(sketch_pts_.back(), result);
    else if (shift && cmd_ == Cmd::SkSlot && cmd_stage_ == 1)
        result = sketch_orthogonal(glm::dvec2(op_origin_), result);
    return result;
}

double App::extrude_drag_value() const {
    // Closest approach between the cursor ray and the plane-normal axis.
    glm::vec3 ro, rd;
    cursor_ray(&ro, &rd);
    const glm::dvec3 u = sketch_frame_.z;      // axis direction (unit)
    const glm::dvec3 v(rd);                    // ray direction (unit)
    const glm::dvec3 d = sketch_frame_.origin - glm::dvec3(ro);
    const double b = glm::dot(u, v);
    const double denom = 1.0 - b * b;
    if (std::fabs(denom) < 1e-9) return 0.0;
    // Axis param of the closest point (derived from the two-line system).
    return (b * glm::dot(v, d) - glm::dot(u, d)) / denom;
}

void App::start_sketch_command(Cmd c) {
    numbuf_.clear();
    // Sketch preview is separate state; no whole-mesh copy or GPU rebuild.
    if (c != Cmd::SkArc || sketch_pts_.empty()) sketch_path_construction_ = sketch_construction_;

    switch (c) {
        case Cmd::SkLine:
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = sketch_path_construction_ ? "REFERENCE: CLICK POINTS \xC2\xB7 LENGTH + ENTER \xC2\xB7 ENTER FINISHES" :
                    "LINE: CLICK POINTS \xC2\xB7 LENGTH + ENTER \xC2\xB7 SHIFT ORTHO";
            return;
        case Cmd::SkRect:
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = "RECT: CLICK FIRST CORNER";
            return;
        case Cmd::SkCircle:
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = "CIRCLE: CLICK CENTER";
            return;
        case Cmd::SkSlot:
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = "SLOT: CLICK START OF CENTERLINE";
            return;
        case Cmd::SkArc:
            if (sketch_pts_.empty()) {
                hint_ = "ARC CONTINUES A POLYLINE \xE2\x80\x94 START WITH L";
                return;
            }
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = "ARC: CLICK END POINT";
            return;
        case Cmd::SkOffset:
            if (sketch_loops_.empty()) {
                hint_ = "OFFSET: NO CLOSED PROFILE (DRAW WITH L/B/K/T)";
                return;
            }
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = std::string("OFFSET: \xC2\xB1 DISTANCE ") + unit_label() + " + ENTER";
            return;
        case Cmd::SkTrim: {
            if (sketch_loops_.size() < 2) {
                hint_ = "TRIM: NEEDS 2+ LOOPS (LAST ONE CUTS THE OTHERS)";
                return;
            }
            geom::Profile keep, cut;
            keep.loops.assign(sketch_loops_.begin(), sketch_loops_.end() - 1);
            cut.loops = {sketch_loops_.back()};
            geom::Profile out =
                geom::profile_boolean(keep, cut, geom::ProfileBool::Difference);
            if (out.empty()) {
                hint_ = "TRIM: RESULT IS EMPTY \xE2\x80\x94 NOT APPLIED";
                return;
            }
            sketch_loops_ = std::move(out.loops);
            hint_ = "TRIMMED";
            return;
        }
        case Cmd::Extrude: {
            if (sketch_loops_.empty()) {
                // E with no profile is a PushPull alias — same muscle memory
                // as SketchUp: hover a face and extrude it.
                if (!emesh_.empty()) start_command(Cmd::PushPull);
                else hint_ = "EXTRUDE: DRAW A CLOSED PROFILE FIRST (L/B/K/T)";
                return;
            }
            geom::Profile prof;
            prof.loops = sketch_loops_;
            if (!geom::is_valid(prof)) {
                hint_ = geom::status_label(geom::OpStatus::SelfIntersecting);
                return;
            }
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = std::string("EXTRUDE: DRAG \xC2\xB7 TYPE \xC2\xB1") + unit_label() +
                    " + ENTER (+ADD / \xE2\x88\x92" + "CUT)";
            return;
        }
        default:
            return;
    }
}

// Circumcircle arc through (a via m to b), tessellated. Falls back to the
// straight segment when the three points are collinear.
static std::vector<glm::dvec2> arc_through(const glm::dvec2& a, const glm::dvec2& m,
                                           const glm::dvec2& b) {
    const double d = 2.0 * (a.x * (m.y - b.y) + m.x * (b.y - a.y) + b.x * (a.y - m.y));
    if (std::fabs(d) < 1e-12) return {b};
    const double a2 = glm::dot(a, a), m2 = glm::dot(m, m), b2 = glm::dot(b, b);
    const glm::dvec2 c((a2 * (m.y - b.y) + m2 * (b.y - a.y) + b2 * (a.y - m.y)) / d,
                       (a2 * (b.x - m.x) + m2 * (a.x - b.x) + b2 * (m.x - a.x)) / d);
    const double r = glm::length(a - c);
    double a0 = std::atan2(a.y - c.y, a.x - c.x);
    double a1 = std::atan2(b.y - c.y, b.x - c.x);
    double am = std::atan2(m.y - c.y, m.x - c.x);
    // Choose the sweep that passes through m.
    auto wrap = [](double x) { return x < 0.0 ? x + 2.0 * kPi : x; };
    const double fwd_m = wrap(am - a0), fwd_b = wrap(a1 - a0);
    const double sweep = (fwd_m <= fwd_b) ? fwd_b : fwd_b - 2.0 * kPi;
    std::vector<glm::dvec2> pts = geom::arc_points(c, r, a0, a0 + sweep);
    pts.erase(pts.begin()); // caller already has the start point
    return pts;
}

void App::sketch_click() {
    if (cmd_ == Cmd::Extrude) {
        // Commit at the dragged distance (numeric path goes through ENTER).
        const double v = extrude_drag_value();
        if (std::fabs(v) <= 1e-9) return;
        numbuf_.clear();
        cmd_value_ = (float)v;
        sketch_enter();
        return;
    }

    if (!sketch_pin_plane()) return;
    const glm::dvec2 p = sketch_cursor();

    switch (cmd_) {
        case Cmd::SkLine: {
            if (sketch_pts_.size() >= 3) {
                // Clicking the first point (within pick tolerance px) closes.
                glm::vec2 first_px, cur_px;
                const glm::dvec3 w0 = sketch_frame_.to_world(sketch_pts_.front());
                const glm::dvec3 wc = sketch_frame_.to_world(p);
                if (project_px(last_vp_, last_viewport_, glm::vec3(w0), &first_px) &&
                    project_px(last_vp_, last_viewport_, glm::vec3(wc), &cur_px) &&
                    glm::length(first_px - cur_px) < 12.0f) {
                    sketch_finish_path(sketch_pts_, true);
                    sketch_pts_.clear();
                    cancel_command(false);
                    return;
                }
            }
            sketch_pts_.push_back(p);
            return;
        }
        case Cmd::SkRect:
            if (cmd_stage_ == 0) {
                op_origin_ = glm::dvec3(p, 0.0);
                cmd_stage_ = 1;
                hint_ = "RECT: CLICK OPPOSITE CORNER";
            } else {
                geom::Profile r = geom::make_rect(glm::dvec2(op_origin_), p);
                if (!r.empty()) sketch_finish_path(r.loops[0], true);
                cancel_command(false);
            }
            return;
        case Cmd::SkCircle:
            if (cmd_stage_ == 0) {
                op_origin_ = glm::dvec3(p, 0.0);
                cmd_stage_ = 1;
                hint_ = std::string("CIRCLE: CLICK RADIUS OR TYPE \xC3\x98 ") +
                        unit_label() + " + ENTER";
            } else {
                const double dia = 2.0 * glm::length(p - glm::dvec2(op_origin_));
                if (dia <= 0.0) return;
                geom::Profile c = geom::make_circle(glm::dvec2(op_origin_), dia);
                sketch_finish_path(c.loops[0], true);
                cancel_command(false);
            }
            return;
        case Cmd::SkSlot:
            if (cmd_stage_ == 0) {
                op_origin_ = glm::dvec3(p, 0.0);
                cmd_stage_ = 1;
                hint_ = "SLOT: CLICK END OF CENTERLINE";
            } else if (cmd_stage_ == 1) {
                op_normal_ = glm::dvec3(p, 0.0); // stash the end point
                cmd_stage_ = 2;
                hint_ = std::string("SLOT: CLICK WIDTH OR TYPE ") + unit_label() +
                        " + ENTER";
            } else {
                // Width = twice the distance from the click to the centerline.
                const glm::dvec2 a(op_origin_), b(op_normal_);
                const glm::dvec2 ab = b - a;
                const double len2 = glm::dot(ab, ab);
                const double t =
                    len2 > 1e-18 ? std::clamp(glm::dot(p - a, ab) / len2, 0.0, 1.0)
                                 : 0.0;
                const double w = 2.0 * glm::length(p - (a + ab * t));
                if (w <= 0.0) return;
                geom::Profile s = geom::make_slot(a, b, w);
                if (!s.empty()) sketch_finish_path(s.loops[0], true);
                cancel_command(false);
            }
            return;
        case Cmd::SkArc:
            if (cmd_stage_ == 0) {
                op_origin_ = glm::dvec3(p, 0.0); // arc end point
                cmd_stage_ = 1;
                hint_ = "ARC: CLICK A POINT ON THE ARC";
            } else {
                const glm::dvec2 start = sketch_pts_.back();
                std::vector<glm::dvec2> pts =
                    arc_through(start, p, glm::dvec2(op_origin_));
                sketch_pts_.insert(sketch_pts_.end(), pts.begin(), pts.end());
                // Hand back to LINE to keep drawing the same polyline.
                cmd_ = Cmd::SkLine;
                cmd_stage_ = 0;
                hint_ = "LINE: CLICK POINTS \xC2\xB7 CLICK FIRST POINT OR ENTER CLOSES";
            }
            return;
        default:
            return;
    }
}

void App::sketch_enter() {
    const bool have_number = !numbuf_.empty();
    char* tail = nullptr;
    const double typed = have_number ? std::strtod(numbuf_.c_str(), &tail) : 0.0;
    if (have_number && (!tail || *tail || !std::isfinite(typed))) {
        hint_ = "ENTER A FINITE NUMBER IN DOCUMENT UNITS";
        return;
    }
    const double v = typed * (double)unit_scale();
    numbuf_.clear();

    switch (cmd_) {
        case Cmd::SkLine:
            if (have_number) {
                glm::dvec2 p;
                if (sketch_pts_.empty() || !sketch_point_at_length(sketch_pts_.back(), sketch_cursor(), v, &p)) {
                    hint_ = "LINE: PICK START, AIM DIRECTION, TYPE A POSITIVE LENGTH";
                    return;
                }
                sketch_pts_.push_back(p);
                hint_ = "POINT ADDED \xC2\xB7 CONTINUE OR ENTER TO FINISH";
                return;
            }
            if (sketch_path_construction_ && sketch_pts_.size() >= 2) {
                sketch_finish_path(sketch_pts_, false);
                sketch_pts_.clear();
            } else if (sketch_pts_.size() >= 3) {
                sketch_finish_path(sketch_pts_, true);
                sketch_pts_.clear();
            } else {
                sketch_pts_.clear();
                hint_.clear();
            }
            cancel_command(false);
            return;
        case Cmd::SkCircle:
            if (cmd_stage_ == 1 && have_number && v > 0.0) {
                geom::Profile c = geom::make_circle(glm::dvec2(op_origin_), v);
                sketch_finish_path(c.loops[0], true);
                cancel_command(false);
            }
            return;
        case Cmd::SkSlot:
            if (cmd_stage_ == 2 && have_number && v > 0.0) {
                geom::Profile s =
                    geom::make_slot(glm::dvec2(op_origin_), glm::dvec2(op_normal_), v);
                if (!s.empty()) sketch_finish_path(s.loops[0], true);
                cancel_command(false);
            }
            return;
        case Cmd::SkOffset: {
            if (!have_number || v == 0.0) {
                hint_ = "OFFSET: DISTANCE MUST BE NON-ZERO";
                return;
            }
            geom::Profile prof;
            prof.loops = sketch_loops_;
            geom::Profile out = geom::offset(prof, v);
            if (out.empty()) {
                hint_ = "OFFSET: RESULT IS EMPTY \xE2\x80\x94 NOT APPLIED";
                return;
            }
            sketch_loops_ = std::move(out.loops);
            char buf[64];
            std::snprintf(buf, sizeof buf, "OFFSET %+.2f %s", typed, unit_label());
            hint_ = buf;
            cancel_command(false);
            return;
        }
        case Cmd::Extrude: {
            const double dist = have_number ? v : (double)cmd_value_;
            if (!std::isfinite(dist) || dist == 0.0) {
                hint_ = "EXTRUDE: DISTANCE MUST BE NON-ZERO";
                return;
            }
            geom::ExtrudeProfile op;
            op.profile.loops = sketch_loops_;
            op.frame = sketch_frame_;
            op.distance = dist;
            if (dist > 0.0) {
                op.mode = geom::BoolMode::Add;
                if (sketch_body_ != EditMesh::kNone) op.targets = {sketch_body_};
            } else {
                op.mode = geom::BoolMode::Cut;
                if (sketch_body_ != EditMesh::kNone) op.targets = {sketch_body_};
                // Grid sketches cut every body the tool reaches (targets empty).
            }
            char buf[64];
            std::snprintf(buf, sizeof buf, "%s %.2f %s", dist > 0.0 ? "EXTRUDE" : "CUT",
                          std::fabs(dist) / unit_scale(), unit_label());
            if (commit_geom_op(op, buf)) {
                // Reference geometry remains available for the next feature.
                sketch_loops_.clear();
                sketch_pts_.clear();
                if (sketch_refs_.empty()) sketch_clear();
            }
            return;
        }
        default:
            return;
    }
}

void App::draw_sketch_overlay(ImDrawList* dl) {
    if (!sketch_active_ && sketch_loops_.empty() && sketch_pts_.empty() && sketch_refs_.empty()) return;
    using namespace theme;
    const ImU32 col = u32(GREEN);
    const ImU32 dim = (u32(GREEN) & 0x00FFFFFFu) | 0x66000000u;

    auto px = [&](const glm::dvec2& p, glm::vec2* out) {
        return project_px(last_vp_, last_viewport_,
                          glm::vec3(sketch_frame_.to_world(p)), out);
    };
    auto polyline = [&](const std::vector<glm::dvec2>& pts, bool closed, ImU32 c,
                        float w) {
        for (size_t i = 0; i + 1 < pts.size() + (closed ? 1 : 0); ++i) {
            glm::vec2 a, b;
            if (px(pts[i], &a) && px(pts[(i + 1) % pts.size()], &b))
                dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), c, w);
        }
    };

    for (const auto& loop : sketch_loops_) polyline(loop, true, col, 2.0f);

    // Reference paths are distinct dashed blue geometry. They remain outside
    // sketch_loops_, so Offset, Trim and Extrude cannot accidentally consume them.
    const ImU32 reference = u32(BLUE);
    for (const auto& path : sketch_refs_)
        for (size_t i = 1; i < path.size(); ++i) {
            glm::vec2 a, b;
            if (!px(path[i - 1], &a) || !px(path[i], &b)) continue;
            const float length = glm::length(b - a);
            if (length <= 0.01f) continue;
            const auto dir = (b - a) / length;
            for (float d = 0; d < length; d += 12.0f) {
                const auto p = a + dir * d, q = a + dir * std::min(d + 7.0f, length);
                dl->AddLine(ImVec2(p.x, p.y), ImVec2(q.x, q.y), reference, 1.5f);
            }
        }

    if (!sketch_pts_.empty()) {
        polyline(sketch_pts_, false, sketch_path_construction_ ? reference : col, 2.0f);
        // Rubber band to the cursor while drawing.
        if (cmd_ == Cmd::SkLine || cmd_ == Cmd::SkArc) {
            glm::vec2 a, b;
            glm::dvec2 aim = sketch_cursor();
            if (!numbuf_.empty()) {
                glm::dvec2 typed_point;
                if (sketch_point_at_length(sketch_pts_.back(), aim,
                        std::atof(numbuf_.c_str()) * unit_scale(), &typed_point)) aim = typed_point;
            }
            if (px(sketch_pts_.back(), &a) && px(aim, &b)) {
                dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), dim, 1.5f);
                char measure[64];
                std::snprintf(measure, sizeof measure, "%.3f %s",
                              glm::length(aim - sketch_pts_.back()) / unit_scale(), unit_label());
                const auto mid = (a + b) * 0.5f;
                dl->AddText(ImVec2(mid.x + 8, mid.y - 20), col, measure);
            }
        }
        // First-point close target.
        glm::vec2 f;
        if (sketch_pts_.size() >= 3 && px(sketch_pts_.front(), &f))
            dl->AddCircle(ImVec2(f.x, f.y), 6.0f, col, 0, 1.5f);
    }

    // In-progress rubber shapes.
    if (cmd_ == Cmd::SkRect && cmd_stage_ == 1) {
        geom::Profile r = geom::make_rect(glm::dvec2(op_origin_), sketch_cursor());
        if (!r.empty()) polyline(r.loops[0], true, dim, 1.5f);
    } else if (cmd_ == Cmd::SkCircle && cmd_stage_ == 1) {
        const double dia =
            2.0 * glm::length(sketch_cursor() - glm::dvec2(op_origin_));
        if (dia > 0.0) {
            geom::Profile c = geom::make_circle(glm::dvec2(op_origin_), dia);
            polyline(c.loops[0], true, dim, 1.5f);
        }
    } else if (cmd_ == Cmd::SkSlot && cmd_stage_ >= 1) {
        const glm::dvec2 a(op_origin_);
        const glm::dvec2 b = cmd_stage_ == 1 ? sketch_cursor() : glm::dvec2(op_normal_);
        if (cmd_stage_ == 1) {
            std::vector<glm::dvec2> line = {a, b};
            polyline(line, false, dim, 1.5f);
        } else {
            const glm::dvec2 ab = b - a;
            const double len2 = glm::dot(ab, ab);
            const glm::dvec2 p = sketch_cursor();
            const double t =
                len2 > 1e-18 ? std::clamp(glm::dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
            const double w = 2.0 * glm::length(p - (a + ab * t));
            if (w > 0.0) {
                geom::Profile s = geom::make_slot(a, b, w);
                if (!s.empty()) polyline(s.loops[0], true, dim, 1.5f);
            }
        }
    } else if (cmd_ == Cmd::Extrude) {
        // Prism preview: profile repeated at the dragged height + verticals.
        const double vraw = extrude_drag_value();
        cmd_value_ = (float)vraw;
        char buf[96];
        std::snprintf(buf, sizeof buf, "EXTRUDE %+.2f %s (%s) \xC2\xB7 ENTER",
                      vraw / unit_scale(), unit_label(), vraw >= 0.0 ? "ADD" : "CUT");
        hint_ = buf;
        const glm::dvec3 lift = sketch_frame_.z * vraw;
        for (const auto& loop : sketch_loops_) {
            for (size_t i = 0; i < loop.size(); ++i) {
                glm::vec2 a, b;
                const glm::dvec3 wa = sketch_frame_.to_world(loop[i]) + lift;
                const glm::dvec3 wb =
                    sketch_frame_.to_world(loop[(i + 1) % loop.size()]) + lift;
                if (project_px(last_vp_, last_viewport_, glm::vec3(wa), &a) &&
                    project_px(last_vp_, last_viewport_, glm::vec3(wb), &b))
                    dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), col, 2.0f);
            }
            const size_t step = std::max<size_t>(1, loop.size() / 16);
            for (size_t i = 0; i < loop.size(); i += step) {
                glm::vec2 a, b;
                const glm::dvec3 w0 = sketch_frame_.to_world(loop[i]);
                if (project_px(last_vp_, last_viewport_, glm::vec3(w0), &a) &&
                    project_px(last_vp_, last_viewport_, glm::vec3(w0 + lift), &b))
                    dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), dim, 1.0f);
            }
        }
    }

    if (is_sketch_cmd(cmd_) && snap_on_) {
        double mx, my;
        glfwGetCursorPos(window_, &mx, &my);
        const auto snap = profile_snap(sketch_frame_, sketch_loops_, sketch_refs_, sketch_pts_,
                                       last_vp_, last_viewport_, glm::vec2(mx, my));
        if (snap.valid()) {
            glm::vec2 p;
            if (px(sketch_cursor(), &p) && glm::length(p - snap.px) < 1.0f) {
                dl->AddCircle(ImVec2(p.x, p.y), 7.0f, reference, 0, 2.0f);
                dl->AddText(ImVec2(p.x + 12, p.y - 10), reference, snap_name(snap.type));
            }
        }
    }
}

} // namespace photon
