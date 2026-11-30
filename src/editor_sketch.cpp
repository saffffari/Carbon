// Sketching in the viewport (DESIGN.md: plane, sketch, constrain, extrude,
// repeat). A sketch lives on a pinned work plane: `Q` asks for the plane (an
// origin plane or a flat face, with an optional typed offset); the draw tools
// pin one implicitly on their first click, as they always did. Lines,
// rectangles, circles and slots become entities of the parametric sketch
// (src/sketch/); a polyline that contains an arc, and every Offset/Trim
// result, stays a fixed loop beside them. Nothing here mutates committed
// geometry until Extrude lowers the sketch to a feature (editor_part.cpp).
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
constexpr float kSketchPickPx = 9.0f;

bool project_px(const glm::mat4& vp, const glm::vec2& viewport, const glm::vec3& p,
                glm::vec2* out) {
    glm::vec4 c = vp * glm::vec4(p, 1.0f);
    if (c.w <= 1e-6f) return false;
    glm::vec3 ndc = glm::vec3(c) / c.w;
    out->x = (ndc.x * 0.5f + 0.5f) * viewport.x;
    out->y = (0.5f - ndc.y * 0.5f) * viewport.y;
    return true;
}

// Everything the sketch snap may grab: fixed loops, reference paths, the
// polyline in progress, each sketch line, and for circles and slots their
// centres and quadrant points (a tessellated outline would offer a fake
// midpoint every few degrees).
SketchSnapHit profile_snap(const geom::PlaneFrame& frame,
                           const std::vector<std::vector<glm::dvec2>>& loops,
                           const std::vector<std::vector<glm::dvec2>>& refs,
                           const std::vector<glm::dvec2>& active, const sketch::Sketch& sk,
                           const glm::mat4& vp, const glm::vec2& viewport,
                           const glm::vec2& cursor) {
    std::vector<std::vector<glm::dvec2>> owned;
    owned.reserve(sk.entities.size() * 5 + 1);
    owned.push_back({glm::dvec2(0.0)}); // the plane origin
    for (const sketch::Entity& e : sk.entities) {
        const glm::dvec2 a = sk.at(e.a);
        if (e.kind == sketch::EntityKind::Line) {
            owned.push_back({a, sk.at(e.b)});
        } else if (e.kind == sketch::EntityKind::Circle) {
            owned.push_back({a});
            for (int q = 0; q < 4; ++q)
                owned.push_back({a + e.size * glm::dvec2(std::cos(q * kPi / 2), std::sin(q * kPi / 2))});
        } else {
            owned.push_back({a, sk.at(e.b)}); // centreline: ends and midpoint
        }
    }
    std::vector<SketchPathView> paths;
    paths.reserve(loops.size() + refs.size() + owned.size() + 1);
    for (const auto& p : loops) paths.push_back({p, true});
    for (const auto& p : refs) paths.push_back({p, false});
    for (const auto& p : owned) paths.push_back({p, false});
    if (!active.empty()) paths.push_back({active, false});
    glm::dmat4 plane(1.0);
    plane[0] = glm::dvec4(frame.x, 0.0);
    plane[1] = glm::dvec4(frame.y, 0.0);
    plane[2] = glm::dvec4(frame.z, 0.0);
    plane[3] = glm::dvec4(frame.origin, 1.0);
    return query_sketch_snap(paths, plane, vp, viewport, cursor);
}

float segment_distance_px(const glm::vec2& p, const glm::vec2& a, const glm::vec2& b) {
    const glm::vec2 ab = b - a;
    const float len2 = glm::dot(ab, ab);
    const float t = len2 > 1e-6f ? std::clamp(glm::dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    return glm::length(a + ab * t - p);
}

// The one key that applies a relation to what the pointer rests on. Letters
// the draw tools own (L B K T, E, Q) are left alone.
char relation_key(sketch::RelationKind kind) {
    using sketch::RelationKind;
    switch (kind) {
        case RelationKind::Coincident: return 'C';
        case RelationKind::Horizontal: return 'H';
        case RelationKind::Vertical: return 'V';
        case RelationKind::Parallel: return 'P';
        case RelationKind::Perpendicular: return 'N';
        case RelationKind::Equal: return '=';
        case RelationKind::Distance: return 'D';
        case RelationKind::DistanceX: return 'X';
        case RelationKind::DistanceY: return 'Y';
        case RelationKind::Angle: return 'A';
        case RelationKind::Diameter: return 'D';
        case RelationKind::Radius: return 'R';
    }
    return 0;
}

std::string chip_label(const sketch::Sketch& sk, const sketch::Relation& r, float unit_scale,
                       const char* unit) {
    using sketch::RelationKind;
    char buf[96];
    const sketch::Entity* ea =
        r.a.type == sketch::Ref::Type::Entity ? sk.entity(r.a.id) : nullptr;
    switch (r.kind) {
        case RelationKind::Coincident: return "COINCIDENT";
        case RelationKind::Horizontal: return "HORIZONTAL";
        case RelationKind::Vertical: return "VERTICAL";
        case RelationKind::Parallel: return "PARALLEL";
        case RelationKind::Perpendicular: return "PERPENDICULAR";
        case RelationKind::Equal: return "EQUAL";
        case RelationKind::Distance:
            std::snprintf(buf, sizeof buf, "%s %.2f %s", r.b.valid() ? "DISTANCE" : "LENGTH",
                          r.value / unit_scale, unit);
            return buf;
        case RelationKind::DistanceX:
            std::snprintf(buf, sizeof buf, "X %.2f %s", r.value / unit_scale, unit);
            return buf;
        case RelationKind::DistanceY:
            std::snprintf(buf, sizeof buf, "Y %.2f %s", r.value / unit_scale, unit);
            return buf;
        case RelationKind::Angle:
            std::snprintf(buf, sizeof buf, "ANGLE %.1f\xC2\xB0", r.value);
            return buf;
        case RelationKind::Diameter:
            std::snprintf(buf, sizeof buf, "%s %.2f %s",
                          ea && ea->kind == sketch::EntityKind::Slot ? "WIDTH" : "DIAMETER",
                          r.value / unit_scale, unit);
            return buf;
        case RelationKind::Radius:
            std::snprintf(buf, sizeof buf, "RADIUS %.2f %s", r.value / unit_scale, unit);
            return buf;
    }
    return "";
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
        case Cmd::SkPlane:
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
    sk_ = sketch::Sketch{};
    sk_plane_ = sketch::PlaneRef{};
    sk_undo_.clear();
    sk_sel_.clear();
    sk_hot_ = sketch::Ref::none();
    sk_hot_relation_ = sk_sel_relation_ = 0;
    sk_fresh_relation_ = 0;
    sk_edit_feature_ = 0;
    sk_row_[0] = '\0';
    sk_glyphs_.clear();
    sketch_pts_snap_.clear();
    sketch_pts_len_.clear();
    sketch_pts_ortho_.clear();
    sketch_pts_arc_ = false;
    extrude_mode_explicit_ = false;
    extrude_through_ = false;
    plane_hover_axis_ = plane_hover_face_ = -1;
    sk_escape_armed_ = -1e9;
    ++sk_stamp_;
}

bool App::sketch_has_content() const {
    return !sk_.empty() || !sketch_loops_.empty() || !sketch_refs_.empty() ||
           !sketch_pts_.empty();
}

geom::Profile App::sketch_profile(int* open_paths) const {
    geom::Profile p = sk_.profile(open_paths);
    for (const auto& loop : sketch_loops_) p.loops.push_back(loop);
    return p;
}

void App::sk_push_undo() {
    sk_undo_.push_back(sk_);
    if (sk_undo_.size() > 64) sk_undo_.erase(sk_undo_.begin());
    ++sk_stamp_;
}

bool App::sk_undo() {
    if (sk_undo_.empty()) return false;
    sk_ = std::move(sk_undo_.back());
    sk_undo_.pop_back();
    sk_sel_.clear();
    sk_hot_ = sketch::Ref::none();
    sk_hot_relation_ = sk_sel_relation_ = 0;
    ++sk_stamp_;
    hint_ = "SKETCH UNDO";
    return true;
}

const sketch::SolveReport& App::sk_report() {
    if (sk_report_stamp_ != sk_stamp_) {
        sk_report_ = sk_.analyze();
        sk_report_stamp_ = sk_stamp_;
    }
    return sk_report_;
}

void App::sk_bake_to_loops() {
    if (sk_.empty()) return;
    geom::Profile p = sk_.profile();
    sk_push_undo();
    for (auto& loop : p.loops) sketch_loops_.push_back(std::move(loop));
    sk_ = sketch::Sketch{};
    sk_sel_.clear();
    sk_hot_ = sketch::Ref::none();
    sk_hot_relation_ = sk_sel_relation_ = 0;
}

uint32_t App::sk_point_at(const glm::dvec2& p) const {
    const double tol = 1e-7 * std::max(1.0, sk_.extent());
    for (const sketch::Point& q : sk_.points)
        if (glm::length(q.p - p) <= tol) return q.id;
    return sketch::kNone;
}

bool App::sk_world(const glm::dvec2& p, glm::vec2* px) const {
    return project_px(last_vp_, last_viewport_, glm::vec3(sketch_frame_.to_world(p)), px);
}

bool App::sk_anchor(sketch::Ref ref, glm::vec2* px) const {
    if (ref.type == sketch::Ref::Type::Point) return sk_world(sk_.at(ref.id), px);
    const sketch::Entity* e =
        ref.type == sketch::Ref::Type::Entity ? sk_.entity(ref.id) : nullptr;
    if (!e) return false;
    if (e->kind == sketch::EntityKind::Circle)
        return sk_world(sk_.at(e->a) + e->size * glm::dvec2(0.7071067811865476), px);
    return sk_world(0.5 * (sk_.at(e->a) + sk_.at(e->b)), px);
}

bool App::sketch_begin(const sketch::PlaneRef& plane, uint32_t body) {
    geom::PlaneFrame frame;
    std::string why;
    if (!sketch::resolve_plane(part_, plane, part_states_, &frame, &why)) {
        hint_ = "SKETCH PLANE: " + why;
        return false;
    }
    sketch_clear();
    sketch_frame_ = frame;
    sk_plane_ = plane;
    sketch_body_ = body;
    sketch_active_ = true;
    return true;
}

bool App::sketch_set_plane(int plane) {
    if (plane < 0 || plane > 2) return false;
    if (sketch_has_content() || cmd_stage_ > 0) {
        hint_ = "FINISH OR DISCARD THE SKETCH BEFORE CHANGING PLANE";
        return false;
    }
    if (cad_mode_) return cad_pin_origin(plane, 0.0);
    sketch::PlaneRef ref;
    ref.kind = sketch::PlaneKind::Origin;
    ref.axis = plane;
    if (!sketch_begin(ref, EditMesh::kNone)) return false;
    hint_ = std::string("SKETCH ON ") + (plane == 0 ? "XY" : plane == 1 ? "XZ" : "YZ") +
            " \xC2\xB7 L LINE \xC2\xB7 B RECT \xC2\xB7 K CIRCLE \xC2\xB7 T SLOT";
    return true;
}

void App::sketch_finish_path(std::vector<glm::dvec2> path, bool closed) {
    // Fixed geometry only: arc polylines and reference paths with arcs.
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
    if (cad_mode_) {
        const int face = emesh_.empty() ? -1 : pick(EditMode::Face);
        if (face >= 0 && (uint32_t)face < emesh_.faces.size() && emesh_.faces[face].planar &&
            cad_pin_face(face))
            return true;
        glm::vec3 ro, rd;
        cursor_ray(&ro, &rd);
        double height = 0.0;
        if (cur_snap_.valid()) height = cur_snap_.point.z;
        else if (std::fabs(rd.z) <= 1e-6f || -ro.z / rd.z <= 0.0f) return false;
        return cad_pin_origin(0, height);
    }

    // Planar face under the cursor pins its plane (and remembers the body so
    // Extrude knows what to union into / cut from).
    const int face = emesh_.empty() ? -1 : pick(EditMode::Face);
    if (face >= 0 && (uint32_t)face < emesh_.faces.size() && emesh_.faces[face].planar)
        return sketch_begin(part_plane_for_face((uint32_t)face), emesh_.faces[face].solid);

    // World grid: the XY plane at the height of the snapped point (or z = 0).
    glm::vec3 ro, rd;
    cursor_ray(&ro, &rd);
    double height = 0.0;
    if (cur_snap_.valid()) height = cur_snap_.point.z;
    else if (std::fabs(rd.z) <= 1e-6f || -ro.z / rd.z <= 0.0f) return false;
    sketch::PlaneRef ref;
    ref.kind = sketch::PlaneKind::Origin;
    ref.axis = 0;
    ref.offset = height;
    return sketch_begin(ref, EditMesh::kNone);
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
        // Points on bodies only: the sketch has its own grid-free inference
        // (profile_snap, offered relations), so the construction grid and the
        // tracking lines of the object snap stay out of it.
        if (cur_snap_.valid() && cur_snap_.type != SnapType::Plane &&
            cur_snap_.type != SnapType::OnFace && cur_snap_.type != SnapType::Grid &&
            cur_snap_.type != SnapType::Track && cur_snap_.type != SnapType::Intersection &&
            std::abs(glm::dot(glm::dvec3(cur_snap_.point) - sketch_frame_.origin, n)) <=
                std::max(double(scene_radius_) * 1e-6, 1e-8))
            result = sketch_frame_.to_plane(glm::dvec3(cur_snap_.point));
        double mx, my;
        cursor_pos(&mx, &my);
        const auto snap = profile_snap(sketch_frame_, sketch_loops_, sketch_refs_, sketch_pts_,
                                       sk_, last_vp_, last_viewport_, glm::vec2(mx, my));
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
    sk_sel_.clear();
    sk_sel_relation_ = 0;

    switch (c) {
        case Cmd::SkPlane:
            if (sketch_has_content()) {
                hint_ = "A SKETCH IS OPEN \xC2\xB7 E EXTRUDES IT \xC2\xB7 ESC TWICE DISCARDS IT";
                return;
            }
            sketch_clear();
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = std::string("SKETCH: CLICK XY / XZ / YZ OR A FLAT FACE \xC2\xB7 TYPE AN OFFSET ") +
                    unit_label() + " FIRST";
            return;
        case Cmd::SkLine:
            cmd_ = c;
            cmd_stage_ = 0;
            if (sketch_pts_.empty()) {
                sketch_pts_snap_.clear();
                sketch_pts_len_.clear();
                sketch_pts_ortho_.clear();
                sketch_pts_arc_ = false;
            }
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
            sk_bake_to_loops(); // Offset and Trim work on fixed loops
            if (sketch_loops_.empty()) {
                hint_ = "OFFSET: NO CLOSED PROFILE (DRAW WITH L/B/K/T)";
                return;
            }
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = std::string("OFFSET: \xC2\xB1 DISTANCE ") + unit_label() + " + ENTER";
            return;
        case Cmd::SkTrim: {
            sk_bake_to_loops();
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
            int open_paths = 0;
            geom::Profile prof = sketch_profile(&open_paths);
            if (prof.empty()) {
                if (open_paths || !sk_.empty()) {
                    hint_ = open_paths ? "PROFILE IS OPEN" : "EXTRUDE: NO CLOSED PROFILE YET";
                    return;
                }
                // E with no profile is a PushPull alias — same muscle memory
                // as SketchUp: hover a face and extrude it.
                if (!emesh_.empty()) start_command(Cmd::PushPull);
                else hint_ = "EXTRUDE: DRAW A CLOSED PROFILE FIRST (L/B/K/T)";
                return;
            }
            if (!geom::is_valid(prof)) {
                hint_ = geom::status_label(geom::OpStatus::SelfIntersecting);
                return;
            }
            cmd_ = c;
            cmd_stage_ = 0;
            extrude_mode_explicit_ = false;
            extrude_through_ = false;
            if (sk_edit_feature_) {
                // Re-extruding an edited sketch starts from the feature's own values.
                if (const sketch::Feature* f = part_.feature(sk_edit_feature_)) {
                    extrude_mode_ = f->mode;
                    extrude_mode_explicit_ = true;
                    extrude_through_ = f->through;
                }
            }
            hint_ = std::string("EXTRUDE: DRAG \xC2\xB7 TYPE \xC2\xB1") + unit_label() +
                    " + ENTER \xC2\xB7 TAB PICKS ADD / CUT / INTERSECT / NEW BODY";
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

// A straight polyline becomes sketch entities: one point per vertex (an
// existing sketch point where the click snapped onto one), one line per
// segment, a length relation for each typed segment and horizontal/vertical
// for each Shift-locked one. A polyline that contains an arc stays a fixed
// loop (or a reference path).
static void commit_polyline(sketch::Sketch& sk, const std::vector<glm::dvec2>& pts,
                            const std::vector<uint32_t>& snap, const std::vector<double>& len,
                            const std::vector<uint8_t>& ortho, bool closed, bool construction) {
    std::vector<uint32_t> ids(pts.size(), sketch::kNone);
    for (size_t i = 0; i < pts.size(); ++i) {
        const uint32_t reuse = i < snap.size() ? snap[i] : sketch::kNone;
        ids[i] = reuse != sketch::kNone && sk.point(reuse) ? reuse : sk.add_point(pts[i]);
    }
    const size_t segments = pts.size() - 1 + (closed ? 1 : 0);
    for (size_t i = 0; i < segments; ++i) {
        const uint32_t a = ids[i], b = ids[(i + 1) % pts.size()];
        const uint32_t line = sk.add_line(a, b, construction);
        if (line == sketch::kNone) continue;
        sketch::Relation r;
        r.a = sketch::Ref::entity(line);
        if (i < ortho.size() && ortho[i]) {
            r.kind = ortho[i] == 1 ? sketch::RelationKind::Horizontal
                                   : sketch::RelationKind::Vertical;
            sk.add_relation(r);
        }
        if (i < len.size() && len[i] > 0.0) {
            r.kind = sketch::RelationKind::Distance;
            r.value = len[i];
            sk.add_relation(r);
        }
    }
}

void App::plane_pick_hover() {
    plane_hover_axis_ = plane_hover_face_ = -1;
    if (ui_.wants_mouse() || orbiting_ || panning_) return;
    double cx = 0, cy = 0;
    cursor_pos(&cx, &cy);
    // Pointing at an origin plane's NAME always means that plane, even when a
    // body's face lies behind the name.
    {
        glm::vec2 o, r;
        const glm::vec3 right = glm::vec3(glm::inverse(camera_.view())[0]);
        if (project_px(last_vp_, last_viewport_, glm::vec3(0.0f), &o) &&
            project_px(last_vp_, last_viewport_, right, &r)) {
            const double half = 55.0 / std::max(1e-4f, glm::length(r - o));
            float nearest = 26.0f;
            for (int axis = 0; axis < 3; ++axis) {
                glm::vec2 label;
                if (!project_px(last_vp_, last_viewport_,
                                glm::vec3(sketch::origin_plane(axis).to_world({half, half})), &label))
                    continue;
                const float d = glm::length(label - glm::vec2((float)cx, (float)cy));
                if (d < nearest) {
                    nearest = d;
                    plane_hover_axis_ = axis;
                }
            }
            if (plane_hover_axis_ >= 0) return;
        }
    }
    const int face = emesh_.empty() ? -1 : pick(EditMode::Face);
    if (face >= 0 && (uint32_t)face < emesh_.faces.size() && emesh_.faces[face].planar) {
        plane_hover_face_ = face;
        return;
    }
    // Origin planes: three squares in the positive quadrants, a constant size
    // on screen. Seen at an angle the squares overlap, so of those under the
    // cursor the one whose centre (where its name is drawn) is nearest wins:
    // pointing at "XY" picks XY.
    glm::vec2 opx, rpx;
    const glm::vec3 cam_right = glm::vec3(glm::inverse(camera_.view())[0]);
    if (!project_px(last_vp_, last_viewport_, glm::vec3(0.0f), &opx) ||
        !project_px(last_vp_, last_viewport_, cam_right, &rpx))
        return;
    const double size = 110.0 / std::max(1e-4f, glm::length(rpx - opx));
    glm::vec3 ro, rd;
    cursor_ray(&ro, &rd);
    double mx = 0, my = 0;
    cursor_pos(&mx, &my);
    float best = 1e30f;
    for (int axis = 0; axis < 3; ++axis) {
        const geom::PlaneFrame f = sketch::origin_plane(axis);
        const double denom = glm::dot(glm::dvec3(rd), f.z);
        if (std::fabs(denom) < 1e-9) continue;
        const double t = glm::dot(f.origin - glm::dvec3(ro), f.z) / denom;
        if (t <= 0.0) continue;
        const glm::dvec2 p = f.to_plane(glm::dvec3(ro) + glm::dvec3(rd) * t);
        if (p.x < 0.0 || p.y < 0.0 || p.x > size || p.y > size) continue;
        glm::vec2 centre;
        if (!project_px(last_vp_, last_viewport_,
                        glm::vec3(f.to_world({size * 0.5, size * 0.5})), &centre))
            continue;
        const float d = glm::length(centre - glm::vec2((float)mx, (float)my));
        if (d < best) {
            best = d;
            plane_hover_axis_ = axis;
        }
    }
}

void App::plane_pick_click() {
    plane_pick_hover();
    char* tail = nullptr;
    const double typed = numbuf_.empty() ? 0.0 : std::strtod(numbuf_.c_str(), &tail);
    if (!numbuf_.empty() && (!tail || *tail || !std::isfinite(typed))) {
        hint_ = "ENTER A FINITE OFFSET IN DOCUMENT UNITS";
        return;
    }
    if (cad_mode_) {
        bool ok = false;
        if (plane_hover_face_ >= 0) ok = cad_pin_face(plane_hover_face_);
        else if (plane_hover_axis_ >= 0) ok = cad_pin_origin(plane_hover_axis_, typed * (double)unit_scale());
        else hint_ = "SKETCH: POINT AT XY / XZ / YZ OR A FLAT FACE";
        if (ok) {
            const std::string h = hint_;
            cancel_command(false);
            hint_ = h;
        }
        return;
    }
    sketch::PlaneRef ref;
    uint32_t body = EditMesh::kNone;
    if (plane_hover_face_ >= 0) {
        ref = part_plane_for_face((uint32_t)plane_hover_face_);
        body = emesh_.faces[(size_t)plane_hover_face_].solid;
    } else if (plane_hover_axis_ >= 0) {
        ref.kind = sketch::PlaneKind::Origin;
        ref.axis = plane_hover_axis_;
    } else {
        hint_ = "SKETCH: POINT AT XY / XZ / YZ OR A FLAT FACE";
        return;
    }
    ref.offset = typed * (double)unit_scale();
    const std::string name = sketch::plane_label(part_, ref, unit_scale());
    if (!sketch_begin(ref, body)) return;
    cancel_command(false);
    hint_ = "SKETCH ON " + name + " \xC2\xB7 L LINE \xC2\xB7 B RECT \xC2\xB7 K CIRCLE \xC2\xB7 T SLOT \xC2\xB7 E EXTRUDES";
}

void App::sketch_click() {
    if (cmd_ == Cmd::SkPlane) {
        plane_pick_click();
        return;
    }
    if (cmd_ == Cmd::Extrude) {
        // Commit at the dragged distance (numeric path goes through ENTER).
        const double v = extrude_drag_value();
        if (std::fabs(v) <= 1e-9 && !extrude_through_) return;
        numbuf_.clear();
        extrude_commit(v);
        return;
    }

    if (!sketch_pin_plane()) return;
    const glm::dvec2 p = sketch_cursor();
    const uint32_t on_point = sk_point_at(p);

    switch (cmd_) {
        case Cmd::SkLine: {
            if (sketch_pts_.size() >= 3) {
                // Clicking the first point (within pick tolerance px) closes.
                glm::vec2 first_px, cur_px;
                if (sk_world(sketch_pts_.front(), &first_px) && sk_world(p, &cur_px) &&
                    glm::length(first_px - cur_px) < 12.0f) {
                    if (sketch_pts_arc_) {
                        sketch_finish_path(sketch_pts_, true);
                    } else {
                        sk_push_undo();
                        commit_polyline(sk_, sketch_pts_, sketch_pts_snap_, sketch_pts_len_,
                                        sketch_pts_ortho_, true, sketch_path_construction_);
                        hint_ = sketch_path_construction_
                                    ? "REFERENCE LINES ADDED \xC2\xB7 EXCLUDED FROM EXTRUDE"
                                    : "PROFILE CLOSED \xC2\xB7 REST ON A LINE TO CONSTRAIN \xC2\xB7 E EXTRUDES";
                    }
                    sketch_pts_.clear();
                    cancel_command(false);
                    return;
                }
            }
            if (!sketch_pts_.empty()) {
                const glm::dvec2 d = p - sketch_pts_.back();
                if (glm::length(d) <= 1e-12) return; // a zero-length segment is a slip
                const bool shift = glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                                   glfwGetKey(window_, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
                sketch_pts_len_.push_back(0.0);
                sketch_pts_ortho_.push_back(!shift ? 0 : std::fabs(d.y) <= std::fabs(d.x) ? 1 : 2);
            }
            sketch_pts_.push_back(p);
            sketch_pts_snap_.push_back(on_point);
            return;
        }
        case Cmd::SkRect:
            if (cmd_stage_ == 0) {
                op_origin_ = glm::dvec3(p, 0.0);
                sketch_pts_snap_.assign(1, on_point);
                cmd_stage_ = 1;
                hint_ = "RECT: CLICK OPPOSITE CORNER";
            } else {
                const glm::dvec2 a(op_origin_);
                const uint32_t snap_a = sketch_pts_snap_.empty() ? sketch::kNone : sketch_pts_snap_[0];
                sketch_pts_snap_.clear();
                sk_push_undo();
                const std::vector<uint32_t> lines = sk_.add_rectangle(a, p);
                if (lines.empty()) {
                    sk_undo_.pop_back();
                    return;
                }
                if (sketch_path_construction_)
                    for (uint32_t id : lines) sk_.entity(id)->construction = true;
                // A corner drawn onto an existing point (or the origin) stays there.
                auto pin = [&](const glm::dvec2& corner, uint32_t onto) {
                    if (onto == sketch::kNone) return;
                    for (uint32_t id : lines)
                        if (glm::length(sk_.at(sk_.entity(id)->a) - corner) <= 1e-9) {
                            sketch::Relation r;
                            r.kind = sketch::RelationKind::Coincident;
                            r.a = sketch::Ref::point(sk_.entity(id)->a);
                            r.b = sketch::Ref::point(onto);
                            sk_.add_relation(r);
                            return;
                        }
                };
                pin(a, snap_a);
                pin(p, on_point);
                hint_ = "RECTANGLE " + sketch::ref_label(sk_, sketch::Ref::entity(lines[0])) +
                        "\xE2\x80\x93" + sketch::ref_label(sk_, sketch::Ref::entity(lines[3])) +
                        " \xC2\xB7 REST ON A SIDE AND TYPE ITS LENGTH";
                cancel_command(false);
            }
            return;
        case Cmd::SkCircle:
            if (cmd_stage_ == 0) {
                op_origin_ = glm::dvec3(p, 0.0);
                sketch_pts_snap_.assign(1, on_point);
                cmd_stage_ = 1;
                hint_ = std::string("CIRCLE: CLICK RADIUS OR TYPE \xC3\x98 ") +
                        unit_label() + " + ENTER";
            } else {
                const double radius = glm::length(p - glm::dvec2(op_origin_));
                if (radius <= 0.0) return;
                sk_push_undo();
                const uint32_t onto = sketch_pts_snap_.empty() ? sketch::kNone : sketch_pts_snap_[0];
                sketch_pts_snap_.clear();
                const uint32_t center =
                    onto != sketch::kNone ? onto : sk_.add_point(glm::dvec2(op_origin_));
                const uint32_t c = sk_.add_circle(center, radius, sketch_path_construction_);
                hint_ = "CIRCLE " + sketch::ref_label(sk_, sketch::Ref::entity(c)) +
                        " \xC2\xB7 REST ON IT AND TYPE ITS DIAMETER";
                cancel_command(false);
            }
            return;
        case Cmd::SkSlot:
            if (cmd_stage_ == 0) {
                op_origin_ = glm::dvec3(p, 0.0);
                sketch_pts_snap_.assign(1, on_point);
                cmd_stage_ = 1;
                hint_ = "SLOT: CLICK END OF CENTERLINE";
            } else if (cmd_stage_ == 1) {
                if (glm::length(p - glm::dvec2(op_origin_)) <= 1e-12) return;
                op_normal_ = glm::dvec3(p, 0.0); // stash the end point
                sketch_pts_snap_.resize(1, sketch::kNone);
                sketch_pts_snap_.push_back(on_point);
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
                numbuf_.clear();
                cmd_value_ = (float)w;
                sketch_enter(); // one place builds the slot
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
                sketch_pts_arc_ = true; // this path finishes as a fixed loop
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
    if (cmd_ == Cmd::SkPlane) {
        // A typed offset waits for the click that picks the plane.
        hint_ = "SKETCH: NOW CLICK THE PLANE";
        return;
    }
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
                const glm::dvec2 d = p - sketch_pts_.back();
                const bool shift = glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                                   glfwGetKey(window_, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
                sketch_pts_len_.push_back(v);
                sketch_pts_ortho_.push_back(!shift ? 0 : std::fabs(d.y) <= std::fabs(d.x) ? 1 : 2);
                sketch_pts_.push_back(p);
                sketch_pts_snap_.push_back(sketch::kNone);
                hint_ = "POINT ADDED \xC2\xB7 CONTINUE OR ENTER TO FINISH";
                return;
            }
            if (sketch_pts_arc_) {
                if (sketch_path_construction_ && sketch_pts_.size() >= 2)
                    sketch_finish_path(sketch_pts_, false);
                else if (sketch_pts_.size() >= 3)
                    sketch_finish_path(sketch_pts_, true);
                else hint_.clear();
            } else if (sketch_pts_.size() >= 2) {
                // Enter closes a chain of three or more points; two points
                // (or a reference path) stay an open chain of lines.
                const bool close = sketch_pts_.size() >= 3 && !sketch_path_construction_;
                sk_push_undo();
                commit_polyline(sk_, sketch_pts_, sketch_pts_snap_, sketch_pts_len_,
                                sketch_pts_ortho_, close, sketch_path_construction_);
                hint_ = close ? "PROFILE CLOSED \xC2\xB7 REST ON A LINE TO CONSTRAIN \xC2\xB7 E EXTRUDES"
                              : "LINES ADDED";
            } else {
                hint_.clear();
            }
            sketch_pts_.clear();
            cancel_command(false);
            return;
        case Cmd::SkCircle:
            if (cmd_stage_ == 1 && have_number && v > 0.0) {
                sk_push_undo();
                const uint32_t onto = sketch_pts_snap_.empty() ? sketch::kNone : sketch_pts_snap_[0];
                sketch_pts_snap_.clear();
                const uint32_t center =
                    onto != sketch::kNone ? onto : sk_.add_point(glm::dvec2(op_origin_));
                const uint32_t c = sk_.add_circle(center, 0.5 * v, sketch_path_construction_);
                sketch::Relation r; // a typed diameter is a driving dimension
                r.kind = sketch::RelationKind::Diameter;
                r.a = sketch::Ref::entity(c);
                r.value = v;
                sk_.add_relation(r);
                hint_ = "CIRCLE " + sketch::ref_label(sk_, r.a) + " \xC2\xB7 \xC3\x98 SET";
                cancel_command(false);
            }
            return;
        case Cmd::SkSlot:
            if (cmd_stage_ == 2 && (have_number ? v > 0.0 : cmd_value_ > 0.0f)) {
                const double width = have_number ? v : (double)cmd_value_;
                sk_push_undo();
                const uint32_t on_a = sketch_pts_snap_.size() > 0 ? sketch_pts_snap_[0] : sketch::kNone;
                const uint32_t on_b = sketch_pts_snap_.size() > 1 ? sketch_pts_snap_[1] : sketch::kNone;
                sketch_pts_snap_.clear();
                const uint32_t a = on_a != sketch::kNone ? on_a : sk_.add_point(glm::dvec2(op_origin_));
                const uint32_t b = on_b != sketch::kNone ? on_b : sk_.add_point(glm::dvec2(op_normal_));
                const uint32_t s = sk_.add_slot(a, b, width, sketch_path_construction_);
                if (s == sketch::kNone) {
                    sk_undo_.pop_back();
                    hint_ = "SLOT: ENDS MUST BE TWO DIFFERENT POINTS";
                    cancel_command(false);
                    return;
                }
                if (have_number) {
                    sketch::Relation r;
                    r.kind = sketch::RelationKind::Diameter;
                    r.a = sketch::Ref::entity(s);
                    r.value = width;
                    sk_.add_relation(r);
                }
                hint_ = "SLOT " + sketch::ref_label(sk_, sketch::Ref::entity(s));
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
            extrude_commit(dist);
            return;
        }
        default:
            return;
    }
}

// ---------------------------------------------------------------------------
// Idle sketch: point at an entity to name it and see what can be said about
// it; click to select (a second click or hover makes a pair); type a number
// and Enter to set its dimension.
// ---------------------------------------------------------------------------

sketch::Ref App::sk_pick(glm::vec2 cursor, uint32_t* relation) const {
    if (relation) *relation = 0;
    for (const SkGlyph& g : sk_glyphs_)
        if (cursor.x >= g.rect.x && cursor.x <= g.rect.z && cursor.y >= g.rect.y &&
            cursor.y <= g.rect.w) {
            if (relation) *relation = g.relation;
            return sketch::Ref::none();
        }
    // A circle that is small on screen is one target: anywhere on or in it
    // picks the circle, not the centre point hidden inside it.
    for (const sketch::Entity& e : sk_.entities) {
        if (e.kind != sketch::EntityKind::Circle) continue;
        glm::vec2 c, rim;
        if (!sk_world(sk_.at(e.a), &c) || !sk_world(sk_.at(e.a) + glm::dvec2(e.size, 0.0), &rim))
            continue;
        const float r = glm::length(rim - c);
        if (r < 14.0f && glm::length(cursor - c) <= r + kSketchPickPx)
            return sketch::Ref::entity(e.id);
    }
    // Points first (an end point is a smaller target than the line through it).
    sketch::Ref best;
    float best_d = kSketchPickPx;
    for (const sketch::Point& p : sk_.points) {
        if (p.id == sketch::kOrigin) continue;
        glm::vec2 px;
        if (!sk_world(p.p, &px)) continue;
        const float d = glm::length(px - cursor);
        if (d < best_d) {
            best_d = d;
            best = sketch::Ref::point(p.id);
        }
    }
    if (best.valid()) return best;
    best_d = kSketchPickPx - 2.0f;
    for (const sketch::Entity& e : sk_.entities) {
        bool closed = false;
        const std::vector<glm::dvec2> outline = sk_.outline(e, &closed);
        glm::vec2 prev;
        bool have_prev = false;
        const size_t n = outline.size() + (closed ? 1 : 0);
        for (size_t i = 0; i < n; ++i) {
            glm::vec2 px;
            if (!sk_world(outline[i % outline.size()], &px)) {
                have_prev = false;
                continue;
            }
            if (have_prev) {
                const float d = segment_distance_px(cursor, prev, px);
                if (d < best_d) {
                    best_d = d;
                    best = sketch::Ref::entity(e.id);
                }
            }
            prev = px;
            have_prev = true;
        }
    }
    return best;
}

void App::sketch_update_hover() {
    if (!sketch_idle()) {
        sk_hot_ = sketch::Ref::none();
        sk_hot_relation_ = 0;
        return;
    }
    if (ui_.wants_mouse() || orbiting_ || panning_) return; // over a panel: its rows decide
    double mx = 0, my = 0;
    cursor_pos(&mx, &my);
    uint32_t relation = 0;
    sk_hot_ = sk_pick(glm::vec2((float)mx, (float)my), &relation);
    sk_hot_relation_ = relation;
}

void App::sketch_context(sketch::Ref* a, sketch::Ref* b) const {
    *a = *b = sketch::Ref::none();
    if (!sk_sel_.empty()) {
        *a = sk_sel_[0];
        if (sk_sel_.size() > 1) *b = sk_sel_[1];
        else if (sk_hot_.valid() && !(sk_hot_ == *a)) *b = sk_hot_;
    } else {
        *a = sk_hot_;
    }
}

// H, V, P, N, =, C, D, X, Y, A: the key printed on an offered relation
// applies it to what the pointer rests on (or to the clicked pair). Only keys
// of relations on offer right now are taken; every other key keeps its meaning.
bool App::sketch_idle_key(int key) {
    if (!sketch_idle()) return false;
    sketch::Ref a, b;
    sketch_context(&a, &b);
    if (!a.valid()) return false;
    char want = 0;
    if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z) want = (char)('A' + (key - GLFW_KEY_A));
    else if (key == GLFW_KEY_EQUAL) want = '=';
    if (!want) return false;
    for (const sketch::Relation& offer : sketch::candidates(sk_, a, b))
        if (relation_key(offer.kind) == want) {
            numbuf_.clear();
            sk_apply(offer);
            return true;
        }
    return false;
}

bool App::sketch_idle_click() {
    double mx = 0, my = 0;
    cursor_pos(&mx, &my);
    uint32_t relation = 0;
    const sketch::Ref ref = sk_pick(glm::vec2((float)mx, (float)my), &relation);
    if (relation) {
        sk_sel_relation_ = relation;
        sk_sel_.clear();
        if (const sketch::Relation* r = sk_.relation(relation))
            hint_ = sketch::format_relation(sk_, *r, unit_scale()) +
                    (sketch::is_dimension(r->kind) ? " \xC2\xB7 TYPE A VALUE + ENTER \xC2\xB7 DEL REMOVES"
                                                   : " \xC2\xB7 DEL REMOVES");
        return true;
    }
    if (!ref.valid()) {
        const bool had = !sk_sel_.empty() || sk_sel_relation_ != 0;
        sk_sel_.clear();
        sk_sel_relation_ = 0;
        return had; // a click in the open only clears the sketch selection
    }
    sk_sel_relation_ = 0;
    const auto it = std::find(sk_sel_.begin(), sk_sel_.end(), ref);
    if (it != sk_sel_.end()) sk_sel_.erase(it);
    else {
        if (sk_sel_.size() >= 2) sk_sel_.erase(sk_sel_.begin());
        sk_sel_.push_back(ref);
    }
    numbuf_.clear();
    if (sk_sel_.size() == 1)
        hint_ = sketch::ref_label(sk_, sk_sel_[0]) +
                " \xC2\xB7 PICK A CHIP \xC2\xB7 TYPE ITS SIZE \xC2\xB7 CLICK A SECOND ONE FOR A PAIR";
    else if (sk_sel_.size() == 2)
        hint_ = sketch::ref_label(sk_, sk_sel_[0]) + " + " + sketch::ref_label(sk_, sk_sel_[1]) +
                " \xC2\xB7 PICK A CHIP OR TYPE THE DISTANCE";
    return true;
}

bool App::sk_apply(const sketch::Relation& relation) {
    const sketch::Sketch before = sk_;
    std::string why;
    uint32_t id = 0;
    sketch::SolveReport rep;
    if (!sk_.add_relation(relation, &id, &rep, &why)) {
        hint_ = why;
        return false;
    }
    sk_undo_.push_back(before);
    if (sk_undo_.size() > 64) sk_undo_.erase(sk_undo_.begin());
    ++sk_stamp_;
    sk_sel_relation_ = id;
    sk_fresh_relation_ = sketch::is_dimension(relation.kind) ? id : 0;
    sketch_context(&sk_fresh_a_, &sk_fresh_b_);
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s \xC2\xB7 %s",
                  sketch::format_relation(sk_, *sk_.relation(id), unit_scale()).c_str(),
                  rep.dof == 0 ? "FULLY DEFINED" : ("DOF " + std::to_string(rep.dof)).c_str());
    hint_ = buf;
    for (char& ch : hint_) ch = (char)std::toupper((unsigned char)ch);
    return true;
}

bool App::sk_apply_text(const std::string& row) {
    sketch::Relation r;
    std::string why;
    if (!sketch::parse_relation(sk_, row, unit_scale(), &r, &why)) {
        hint_ = why;
        return false;
    }
    return sk_apply(r);
}

bool App::sk_set_value(uint32_t relation, double value) {
    const sketch::Sketch before = sk_;
    std::string why;
    sketch::SolveReport rep;
    if (!sk_.set_value(relation, value, &rep, &why)) {
        hint_ = why;
        return false;
    }
    sk_undo_.push_back(before);
    if (sk_undo_.size() > 64) sk_undo_.erase(sk_undo_.begin());
    ++sk_stamp_;
    hint_ = sketch::format_relation(sk_, *sk_.relation(relation), unit_scale());
    for (char& ch : hint_) ch = (char)std::toupper((unsigned char)ch);
    return true;
}

void App::sk_delete_selected() {
    if (sk_sel_relation_) {
        sk_push_undo();
        sk_.remove_relation(sk_sel_relation_);
        sk_sel_relation_ = 0;
        hint_ = "RELATION REMOVED";
        return;
    }
    if (sk_sel_.empty()) return;
    sk_push_undo();
    int removed = 0;
    for (const sketch::Ref& ref : sk_sel_)
        if (ref.type == sketch::Ref::Type::Entity && sk_.remove_entity(ref.id)) ++removed;
    sk_sel_.clear();
    sk_hot_ = sketch::Ref::none();
    if (removed) hint_ = "ENTITY REMOVED";
    else {
        sk_undo_.pop_back();
        hint_ = "SELECT A LINE, CIRCLE OR SLOT TO DELETE";
    }
}

// A number typed while resting on (or having clicked) something sets its
// dimension: a line's length, a circle's diameter, a pair's distance, or the
// value of the relation that is selected.
bool App::sketch_idle_enter() {
    if (numbuf_.empty()) return false;
    char* tail = nullptr;
    const double typed = std::strtod(numbuf_.c_str(), &tail);
    if (!tail || *tail || !std::isfinite(typed)) {
        hint_ = "ENTER A FINITE NUMBER";
        numbuf_.clear();
        return true;
    }
    numbuf_.clear();
    // What does the number belong to? The dimension under the pointer first,
    // then the entity under the pointer or the clicked ones, and only then a
    // dimension that was clicked earlier.
    const bool on_entity = sk_hot_.valid() || !sk_sel_.empty();
    const uint32_t target = sk_hot_relation_ ? sk_hot_relation_
                            : on_entity ? 0 : sk_sel_relation_;
    if (target) {
        if (const sketch::Relation* r = sk_.relation(target)) {
            if (!sketch::is_dimension(r->kind)) {
                hint_ = "THIS RELATION HAS NO VALUE";
                return true;
            }
            sk_set_value(target, r->kind == sketch::RelationKind::Angle
                                     ? typed : typed * (double)unit_scale());
            return true;
        }
    }
    sketch::Ref a, b;
    sketch_context(&a, &b);
    if (!a.valid()) {
        hint_ = "REST ON A LINE OR CIRCLE, THEN TYPE ITS SIZE";
        return true;
    }
    // Right after a dimension was applied by its key or chip, the number is
    // for that dimension (X, then 20: the X offset is 20).
    if (sk_fresh_relation_ && a == sk_fresh_a_ && b == sk_fresh_b_) {
        if (const sketch::Relation* r = sk_.relation(sk_fresh_relation_)) {
            sk_set_value(r->id, r->kind == sketch::RelationKind::Angle
                                    ? typed : typed * (double)unit_scale());
            return true;
        }
    }
    // The first dimension on offer is the one a bare number means. If the
    // sketch already has it, the number retypes it.
    using sketch::RelationKind;
    const sketch::Entity* ea = a.type == sketch::Ref::Type::Entity ? sk_.entity(a.id) : nullptr;
    RelationKind kind = RelationKind::Distance;
    if (!b.valid() && ea && ea->kind == sketch::EntityKind::Circle) kind = RelationKind::Diameter;
    for (const sketch::Relation& r : sk_.relations)
        if (r.kind == kind && ((r.a == a && r.b == b) || (r.a == b && r.b == a))) {
            sk_set_value(r.id, typed * (double)unit_scale());
            return true;
        }
    sketch::Relation r;
    r.kind = kind;
    r.a = a;
    r.b = b;
    r.value = typed * (double)unit_scale();
    sk_apply(r);
    return true;
}

// ---------------------------------------------------------------------------
// Extrude: the sketch becomes a feature (editor_part.cpp publishes it).
// ---------------------------------------------------------------------------

void App::extrude_commit(double distance) {
    if (cad_mode_) {
        cad_extrude_commit(distance);
        return;
    }
    using sketch::FeatureMode;
    if (!extrude_through_ && (!std::isfinite(distance) || distance == 0.0)) {
        hint_ = "EXTRUDE: DISTANCE MUST BE NON-ZERO";
        return;
    }
    // A list the document has moved away from cannot take a new feature; the
    // current mesh becomes the seed of a fresh list.
    sketch::Part candidate = part_;
    const bool fresh = part_.empty() || part_detached_;
    if (fresh) candidate = sketch::Part{};
    const std::vector<sketch::FeatureState>& states =
        fresh ? std::vector<sketch::FeatureState>{} : part_states_;

    FeatureMode mode = extrude_mode_;
    if (!extrude_mode_explicit_)
        mode = distance < 0.0 ? FeatureMode::Cut
               : sketch_body_ != EditMesh::kNone ? FeatureMode::Add : FeatureMode::NewBody;
    if (emesh_.empty() && mode != FeatureMode::NewBody) {
        hint_ = std::string(sketch::mode_word(mode)) + ": THERE IS NO BODY YET \xE2\x80\x94 USE NEW BODY";
        return;
    }

    // Which bodies does it act on? The body of the sketched face, else every
    // visible unlocked body, written down now so a later body is never
    // caught by an earlier cut.
    std::vector<uint32_t> solids;
    if (mode != FeatureMode::NewBody) {
        if (sketch_body_ != EditMesh::kNone) solids = {sketch_body_};
        else {
            std::vector<uint8_t> live(emesh_.solid_count, 0);
            for (uint32_t s : emesh_.tri_solid)
                if (s < live.size()) live[s] = 1;
            for (uint32_t s = 0; s < emesh_.solid_count; ++s) {
                if (!live[s]) continue;
                if ((s < solid_hidden_.size() && solid_hidden_[s]) ||
                    (s < solid_locked_.size() && solid_locked_[s]))
                    continue;
                solids.push_back(s);
            }
        }
        if (mode == FeatureMode::Add && solids.size() != 1) {
            hint_ = "ADD: SKETCH ON A FACE OF THE BODY TO JOIN, OR USE NEW BODY";
            return;
        }
        if (solids.empty()) {
            hint_ = std::string(sketch::mode_word(mode)) + ": NO BODY TO ACT ON";
            return;
        }
    }

    sketch::Feature f;
    f.plane = sk_plane_;
    // A fresh list cannot name the features of the list it replaces: a plane
    // that referred to one becomes the numbers it currently resolves to.
    if (fresh && (f.plane.kind == sketch::PlaneKind::FeatureCap ||
                  f.plane.kind == sketch::PlaneKind::FeatureSide)) {
        f.plane = sketch::PlaneRef{};
        f.plane.kind = sketch::PlaneKind::Fixed;
        f.plane.fixed = sketch_frame_;
    }
    f.sketch = sk_;
    f.fixed_loops = sketch_loops_;
    f.mode = mode;
    f.through = extrude_through_ && mode != FeatureMode::NewBody && mode != FeatureMode::Add;
    f.distance = f.through ? -1.0 : distance; // unused while through; kept non-zero
    for (uint32_t s : solids) {
        sketch::BodyRef ref;
        ref.feature = sketch::body_feature(states, s);
        if (ref.feature == 0) ref.seed_solid = s;
        f.targets.push_back(ref);
    }

    char label[96];
    if (f.through) std::snprintf(label, sizeof label, "%s THROUGH", sketch::mode_word(mode));
    else
        std::snprintf(label, sizeof label, "%s %.2f %s", sketch::mode_word(mode),
                      std::fabs(distance) / unit_scale(), unit_label());

    uint32_t id = 0;
    if (sk_edit_feature_ && !fresh) {
        sketch::Feature* existing = candidate.feature(sk_edit_feature_);
        if (!existing) {
            hint_ = "THE FEATURE BEING EDITED IS GONE";
            return;
        }
        f.id = existing->id;
        f.name = existing->name;
        f.material = existing->material;
        *existing = std::move(f);
        id = sk_edit_feature_;
    } else {
        id = candidate.add(std::move(f));
    }
    if (!part_publish(std::move(candidate), std::string("F") + std::to_string(id) + " " + label,
                      fresh))
        return; // the sketch and the command stay as they were
    // The sketch now lives in its feature; the plane is released.
    const std::string done = hint_;
    sketch_clear();
    hint_ = done + " \xC2\xB7 Q SKETCHES ON A FACE";
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

void App::draw_plane_picker(ImDrawList* dl) {
    using namespace theme;
    plane_pick_hover();
    glm::vec2 opx, rpx;
    const glm::vec3 cam_right = glm::vec3(glm::inverse(camera_.view())[0]);
    if (!project_px(last_vp_, last_viewport_, glm::vec3(0.0f), &opx) ||
        !project_px(last_vp_, last_viewport_, cam_right, &rpx))
        return;
    const double size = 110.0 / std::max(1e-4f, glm::length(rpx - opx));
    const char* names[3] = {"XY", "XZ", "YZ"};
    for (int axis = 0; axis < 3; ++axis) {
        const geom::PlaneFrame f = sketch::origin_plane(axis);
        const glm::dvec2 corners[4] = {{0, 0}, {size, 0}, {size, size}, {0, size}};
        ImVec2 q[4];
        bool ok = true;
        for (int k = 0; k < 4; ++k) {
            glm::vec2 px;
            ok &= project_px(last_vp_, last_viewport_, glm::vec3(f.to_world(corners[k])), &px);
            q[k] = ImVec2(px.x, px.y);
        }
        if (!ok) continue;
        const bool hot = plane_hover_face_ < 0 && plane_hover_axis_ == axis;
        if (hot) dl->AddQuadFilled(q[0], q[1], q[2], q[3], u32a(ORANGE, 0.16f));
        dl->AddQuad(q[0], q[1], q[2], q[3], u32(hot ? INK : MUTE), hot ? 1.6f : 1.0f);
        glm::vec2 label;
        if (project_px(last_vp_, last_viewport_,
                       glm::vec3(f.to_world({size * 0.5, size * 0.5})), &label)) {
            const ImVec2 ts = ImGui::CalcTextSize(names[axis]);
            dl->AddText(ImVec2(label.x - ts.x * 0.5f, label.y - ts.y * 0.5f),
                        u32(hot ? INK : MUTE), names[axis]);
            const char* keys[3] = {"plane:xy", "plane:xz", "plane:yz"};
            ui_targets_.push_back({keys[axis], label});
        }
    }
    if (plane_hover_face_ >= 0 && (size_t)plane_hover_face_ < emesh_.faces.size()) {
        ImDrawListFlags keep = dl->Flags;
        dl->Flags &= ~ImDrawListFlags_AntiAliasedFill; // tris must tile without seams
        for (uint32_t t : emesh_.faces[(size_t)plane_hover_face_].tris) {
            const glm::uvec3& tr = emesh_.tris[t];
            glm::vec2 a, b, c;
            if (project_px(last_vp_, last_viewport_, emesh_.pos[tr.x], &a) &&
                project_px(last_vp_, last_viewport_, emesh_.pos[tr.y], &b) &&
                project_px(last_vp_, last_viewport_, emesh_.pos[tr.z], &c))
                dl->AddTriangleFilled(ImVec2(a.x, a.y), ImVec2(b.x, b.y), ImVec2(c.x, c.y),
                                      u32a(ORANGE, 0.20f));
        }
        dl->Flags = keep;
    }
    if (!numbuf_.empty()) {
        double mx, my;
        cursor_pos(&mx, &my);
        const std::string text = "OFFSET " + numbuf_ + " " + unit_label();
        dl->AddText(ImVec2((float)mx + 16, (float)my + 14), u32(INK), text.c_str());
    }
}

void App::draw_sketch_entities(ImDrawList* dl) {
    using namespace theme;
    using sketch::RelationKind;
    sk_glyphs_.clear();
    if (sk_.empty() && !sketch_active_) return;

    const ImU32 ink = u32(GREEN);
    const ImU32 hot = u32(INK);
    const ImU32 selected = u32(ORANGE);
    const ImU32 reference = u32(BLUE);
    const ImU32 quiet = u32a(GREEN, 0.75f);
    const ImU32 under = u32a(BG_CANVAS, 0.85f);

    // The pinned plane's origin and axes: small, neutral, always there.
    if (sketch_active_) {
        glm::vec2 o, x, y;
        const double tick = 0.06 * std::max(1e-3, (double)scene_radius_);
        if (sk_world({0, 0}, &o)) {
            if (sk_world({tick, 0}, &x)) dl->AddLine(ImVec2(o.x, o.y), ImVec2(x.x, x.y), u32(MUTE), 1.0f);
            if (sk_world({0, tick}, &y)) dl->AddLine(ImVec2(o.x, o.y), ImVec2(y.x, y.y), u32(MUTE), 1.0f);
            dl->AddCircle(ImVec2(o.x, o.y), 4.0f, u32(MUTE), 0, 1.2f);
        }
    }

    // Which entities does the hot or selected relation name?
    const uint32_t lit_relation = sk_hot_relation_ ? sk_hot_relation_ : sk_sel_relation_;
    const sketch::Relation* lit = lit_relation ? sk_.relation(lit_relation) : nullptr;
    auto named = [&](sketch::Ref ref) { return lit && (lit->a == ref || lit->b == ref); };
    auto is_selected = [&](sketch::Ref ref) {
        return std::find(sk_sel_.begin(), sk_sel_.end(), ref) != sk_sel_.end();
    };

    for (const sketch::Entity& e : sk_.entities) {
        const sketch::Ref ref = sketch::Ref::entity(e.id);
        const bool is_hot = (sk_hot_ == ref) || named(ref);
        const ImU32 col = is_selected(ref) ? selected : is_hot ? hot : e.construction ? reference : ink;
        const float w = is_selected(ref) || is_hot ? 2.6f : 2.0f;
        bool closed = false;
        const std::vector<glm::dvec2> outline = sk_.outline(e, &closed);
        const size_t n = outline.size() + (closed ? 1 : 0);
        glm::vec2 prev;
        bool have_prev = false;
        float run = 0.0f;
        for (size_t i = 0; i < n; ++i) {
            glm::vec2 px;
            if (!sk_world(outline[i % outline.size()], &px)) {
                have_prev = false;
                continue;
            }
            if (have_prev) {
                if (!e.construction) {
                    // A dark under-stroke keeps the sketch readable on a light body.
                    dl->AddLine(ImVec2(prev.x, prev.y), ImVec2(px.x, px.y), under, w + 2.5f);
                    dl->AddLine(ImVec2(prev.x, prev.y), ImVec2(px.x, px.y), col, w);
                } else { // reference geometry is dashed
                    const float len = glm::length(px - prev);
                    if (len > 0.01f) {
                        const glm::vec2 dir = (px - prev) / len;
                        for (float d = std::fmod(12.0f - std::fmod(run, 12.0f), 12.0f); d < len; d += 12.0f) {
                            const glm::vec2 p = prev + dir * d, q = prev + dir * std::min(d + 7.0f, len);
                            dl->AddLine(ImVec2(p.x, p.y), ImVec2(q.x, q.y), col, 1.5f);
                        }
                        run += len;
                    }
                }
            }
            prev = px;
            have_prev = true;
        }
        if (e.kind == sketch::EntityKind::Slot) { // its centreline, faint
            glm::vec2 a, b;
            if (sk_world(sk_.at(e.a), &a) && sk_world(sk_.at(e.b), &b))
                dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), u32a(GREEN, 0.35f), 1.0f);
        }
    }
    // Points: end points and centres are grabbable, so they are visible.
    for (const sketch::Point& p : sk_.points) {
        if (p.id == sketch::kOrigin) continue;
        glm::vec2 px;
        if (!sk_world(p.p, &px)) continue;
        const sketch::Ref ref = sketch::Ref::point(p.id);
        const bool is_hot = (sk_hot_ == ref) || named(ref);
        const ImU32 col = is_selected(ref) ? selected : is_hot ? hot : quiet;
        const float r = is_selected(ref) || is_hot ? 4.0f : 2.5f;
        dl->AddRectFilled(ImVec2(px.x - r, px.y - r), ImVec2(px.x + r, px.y + r), col);
    }

    // The name of what the cursor rests on.
    if (sketch_idle() && sk_hot_.valid() && !is_selected(sk_hot_)) {
        glm::vec2 a;
        if (sk_anchor(sk_hot_, &a)) {
            const std::string name = sketch::ref_label(sk_, sk_hot_);
            dl->AddText(ImVec2(a.x + 8, a.y - 20), hot, name.c_str());
        }
    }

    // --- relations: marks for the geometric ones, numbers for dimensions ------
    ImFont* mono = ui_.mono();
    const float mono_size = ImGui::GetFontSize();
    std::vector<std::pair<glm::vec2, int>> stacked; // marks that share an anchor fan out
    auto slot_for = [&](glm::vec2 at) {
        for (auto& s : stacked)
            if (glm::length(s.first - at) < 10.0f) return s.second++;
        stacked.push_back({at, 1});
        return 0;
    };
    auto relation_color = [&](const sketch::Relation& r) {
        return r.id == sk_sel_relation_ ? selected : r.id == sk_hot_relation_ ? hot : quiet;
    };
    auto mark = [&](const sketch::Relation& r, glm::vec2 at) {
        const int k = slot_for(at);
        const ImVec2 c(at.x + 14.0f * k, at.y);
        const ImU32 col = relation_color(r);
        const float s = 4.5f, t = 1.5f;
        switch (r.kind) {
            case RelationKind::Horizontal:
                dl->AddLine(ImVec2(c.x - s, c.y), ImVec2(c.x + s, c.y), col, t);
                break;
            case RelationKind::Vertical:
                dl->AddLine(ImVec2(c.x, c.y - s), ImVec2(c.x, c.y + s), col, t);
                break;
            case RelationKind::Parallel:
                dl->AddLine(ImVec2(c.x - s, c.y + s), ImVec2(c.x - 1, c.y - s), col, t);
                dl->AddLine(ImVec2(c.x + 1, c.y + s), ImVec2(c.x + s, c.y - s), col, t);
                break;
            case RelationKind::Perpendicular:
                dl->AddLine(ImVec2(c.x - s, c.y + s), ImVec2(c.x + s, c.y + s), col, t);
                dl->AddLine(ImVec2(c.x, c.y + s), ImVec2(c.x, c.y - s), col, t);
                break;
            case RelationKind::Equal:
                dl->AddLine(ImVec2(c.x - s, c.y - 2), ImVec2(c.x + s, c.y - 2), col, t);
                dl->AddLine(ImVec2(c.x - s, c.y + 2), ImVec2(c.x + s, c.y + 2), col, t);
                break;
            case RelationKind::Coincident:
                dl->AddCircle(c, s, col, 0, t);
                dl->AddCircleFilled(c, 1.6f, col);
                break;
            default:
                break;
        }
        sk_glyphs_.push_back({r.id, {c.x - 7, c.y - 7, c.x + 7, c.y + 7}});
    };
    auto number = [&](const sketch::Relation& r, glm::vec2 at, const char* prefix) {
        char buf[48];
        if (r.kind == RelationKind::Angle) std::snprintf(buf, sizeof buf, "%s%.1f\xC2\xB0", prefix, r.value);
        else std::snprintf(buf, sizeof buf, "%s%.2f", prefix, r.value / unit_scale());
        const ImVec2 ts = mono->CalcTextSizeA(mono_size, FLT_MAX, 0.0f, buf);
        const ImVec2 p(at.x - ts.x * 0.5f, at.y - ts.y * 0.5f);
        dl->AddRectFilled(ImVec2(p.x - 3, p.y - 1), ImVec2(p.x + ts.x + 3, p.y + ts.y + 1),
                          u32(BG_PANEL), 2.0f);
        dl->AddText(mono, mono_size, p, relation_color(r), buf);
        sk_glyphs_.push_back({r.id, {p.x - 4, p.y - 2, p.x + ts.x + 4, p.y + ts.y + 2}});
    };
    // A dimension line between two plane points, set off to one side.
    auto dimension = [&](const sketch::Relation& r, const glm::dvec2& a, const glm::dvec2& b,
                         const char* prefix) {
        glm::vec2 pa, pb;
        if (!sk_world(a, &pa) || !sk_world(b, &pb)) return;
        glm::vec2 dir = pb - pa;
        const float len = glm::length(dir);
        const glm::vec2 n = len > 1.0f ? glm::vec2(-dir.y, dir.x) / len : glm::vec2(0.0f, -1.0f);
        const glm::vec2 off = n * 18.0f;
        const ImU32 col = u32a(GREEN, 0.70f);
        const ImVec2 q[4] = {ImVec2(pa.x, pa.y), ImVec2(pa.x + off.x, pa.y + off.y),
                             ImVec2(pb.x + off.x, pb.y + off.y), ImVec2(pb.x, pb.y)};
        for (int k = 0; k < 3; ++k) dl->AddLine(q[k], q[k + 1], under, 3.0f);
        for (int k = 0; k < 3; ++k) dl->AddLine(q[k], q[k + 1], col, 1.0f);
        number(r, (pa + pb) * 0.5f + off, prefix);
    };
    auto point_of = [&](sketch::Ref ref, glm::dvec2* out) {
        if (ref.type == sketch::Ref::Type::Point) {
            *out = sk_.at(ref.id);
            return true;
        }
        const sketch::Entity* e = ref.type == sketch::Ref::Type::Entity ? sk_.entity(ref.id) : nullptr;
        if (e && e->kind == sketch::EntityKind::Circle) {
            *out = sk_.at(e->a);
            return true;
        }
        return false;
    };
    auto line_of = [&](sketch::Ref ref) -> const sketch::Entity* {
        const sketch::Entity* e = ref.type == sketch::Ref::Type::Entity ? sk_.entity(ref.id) : nullptr;
        return e && e->kind != sketch::EntityKind::Circle ? e : nullptr;
    };

    for (const sketch::Relation& r : sk_.relations) {
        glm::dvec2 pa, pb;
        const bool a_point = point_of(r.a, &pa), b_point = point_of(r.b, &pb);
        const sketch::Entity* la = line_of(r.a);
        const sketch::Entity* lb = line_of(r.b);
        glm::vec2 at;
        switch (r.kind) {
            case RelationKind::Horizontal:
            case RelationKind::Vertical:
                if (la && sk_anchor(r.a, &at)) mark(r, at + glm::vec2(0.0f, 14.0f));
                else if (a_point && b_point && sk_world(0.5 * (pa + pb), &at)) mark(r, at);
                break;
            case RelationKind::Parallel:
            case RelationKind::Perpendicular:
            case RelationKind::Equal:
                if (sk_anchor(r.a, &at)) mark(r, at + glm::vec2(0.0f, 14.0f));
                if (sk_anchor(r.b, &at)) mark(r, at + glm::vec2(0.0f, 14.0f));
                break;
            case RelationKind::Coincident:
                if (a_point && sk_world(pa, &at)) mark(r, at + glm::vec2(10.0f, -10.0f));
                else if (b_point && sk_world(pb, &at)) mark(r, at + glm::vec2(10.0f, -10.0f));
                break;
            case RelationKind::Distance:
                if (la && !r.b.valid()) dimension(r, sk_.at(la->a), sk_.at(la->b), "");
                else if (a_point && b_point) dimension(r, pa, pb, "");
                else {
                    // point (or the first line's start) to its foot on the line
                    const sketch::Entity* line = a_point ? lb : (b_point ? la : lb);
                    glm::dvec2 p = a_point ? pa : (b_point ? pb : (la ? sk_.at(la->a) : glm::dvec2(0)));
                    if (!line) break;
                    const glm::dvec2 l0 = sk_.at(line->a), d = sk_.at(line->b) - l0;
                    const double len2 = glm::dot(d, d);
                    if (len2 <= 1e-18) break;
                    dimension(r, p, l0 + d * (glm::dot(p - l0, d) / len2), "");
                }
                break;
            case RelationKind::DistanceX:
                if (a_point && b_point) dimension(r, pa, {pb.x, pa.y}, "X ");
                break;
            case RelationKind::DistanceY:
                if (a_point && b_point) dimension(r, pa, {pa.x, pb.y}, "Y ");
                break;
            case RelationKind::Angle: {
                glm::vec2 a2, b2;
                if (sk_anchor(r.a, &a2) && sk_anchor(r.b, &b2)) number(r, (a2 + b2) * 0.5f, "");
                break;
            }
            case RelationKind::Diameter:
            case RelationKind::Radius:
                if (sk_anchor(r.a, &at))
                    number(r, at + glm::vec2(22.0f, -14.0f),
                           r.kind == RelationKind::Radius ? "R " : "\xC3\x98 ");
                break;
        }
    }
}

void App::draw_sketch_overlay(ImDrawList* dl) {
    if (cmd_ == Cmd::SkPlane) {
        draw_plane_picker(dl);
        return;
    }
    if (!sketch_active_ && sketch_loops_.empty() && sketch_pts_.empty() && sketch_refs_.empty() &&
        sk_.empty())
        return;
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
    draw_sketch_entities(dl);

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
        // Unless the mode was picked, the sign decides: out of the plane adds
        // (or starts a body), into it cuts. A typed number counts, not the drag.
        const bool typed_negative = !numbuf_.empty() && numbuf_[0] == '-';
        const bool negative = numbuf_.empty() ? vraw < 0.0 : typed_negative;
        sketch::FeatureMode mode = extrude_mode_;
        if (!extrude_mode_explicit_)
            mode = negative ? sketch::FeatureMode::Cut
                   : sketch_body_ != EditMesh::kNone ? sketch::FeatureMode::Add
                                                     : sketch::FeatureMode::NewBody;
        char buf[128];
        if (!numbuf_.empty())
            std::snprintf(buf, sizeof buf, "EXTRUDE %s > %s %s \xC2\xB7 ENTER",
                          sketch::mode_word(mode), numbuf_.c_str(), unit_label());
        else if (extrude_through_)
            std::snprintf(buf, sizeof buf, "EXTRUDE %s THROUGH \xC2\xB7 ENTER", sketch::mode_word(mode));
        else
            std::snprintf(buf, sizeof buf, "EXTRUDE %s %+.2f %s \xC2\xB7 ENTER \xC2\xB7 TAB CHANGES MODE",
                          sketch::mode_word(mode), vraw / unit_scale(), unit_label());
        hint_ = buf;
        double shown = vraw;
        if (!numbuf_.empty()) shown = std::atof(numbuf_.c_str()) * unit_scale();
        glm::dvec3 base(0.0);
        if (extrude_through_ && !emesh_.empty()) {
            // Through: show the span of the scene along the normal, not the drag.
            double lo = 1e300, hi = -1e300;
            for (int corner = 0; corner < 8; ++corner) {
                const glm::dvec3 p(corner & 1 ? emesh_.bmax.x : emesh_.bmin.x,
                                   corner & 2 ? emesh_.bmax.y : emesh_.bmin.y,
                                   corner & 4 ? emesh_.bmax.z : emesh_.bmin.z);
                const double t = glm::dot(p - sketch_frame_.origin, sketch_frame_.z);
                lo = std::min(lo, t);
                hi = std::max(hi, t);
            }
            base = sketch_frame_.z * lo;
            shown = hi - lo;
        }
        const glm::dvec3 lift = base + sketch_frame_.z * shown;
        const geom::Profile prof = sketch_profile();
        for (const auto& loop : prof.loops) {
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
                if (project_px(last_vp_, last_viewport_, glm::vec3(w0 + base), &a) &&
                    project_px(last_vp_, last_viewport_, glm::vec3(w0 + lift), &b))
                    dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), dim, 1.0f);
            }
        }
    }

    if (is_sketch_cmd(cmd_) && cmd_ != Cmd::Extrude && snap_on_) {
        double mx, my;
        cursor_pos(&mx, &my);
        const auto snap = profile_snap(sketch_frame_, sketch_loops_, sketch_refs_, sketch_pts_,
                                       sk_, last_vp_, last_viewport_, glm::vec2(mx, my));
        if (snap.valid()) {
            glm::vec2 p;
            if (px(sketch_cursor(), &p) && glm::length(p - snap.px) < 1.0f) {
                dl->AddCircle(ImVec2(p.x, p.y), 7.0f, reference, 0, 2.0f);
                dl->AddText(ImVec2(p.x + 12, p.y - 10), reference, snap_name(snap.type));
            }
        }
    }
}

// The word chips: what can be said about the entity under the cursor (or the
// clicked pair), and the four extrude modes. Small flat buttons on the panel
// grey; a click applies.
void App::draw_sketch_chips() {
    using namespace theme;
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;
    auto chip = [&](const char* label, bool active) {
        ImGui::PushStyleColor(ImGuiCol_Button, lin(active ? BG_HOVER : BG_RAISED));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, lin(BG_HOVER));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, lin(BG_HOVER));
        ImGui::PushStyleColor(ImGuiCol_Text, lin(active ? INK : MUTE));
        const bool clicked = ImGui::Button(label);
        ImGui::PopStyleColor(4);
        return clicked;
    };

    if (cmd_ == Cmd::Extrude) {
        ImGui::SetNextWindowPos(ImVec2(ui_.sidebar_width() + 12.0f, ui_.menu_height() + 44.0f),
                                ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 3.0f));
        ImGui::Begin("##extrude_chips", nullptr, flags);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("EXTRUDE");
        sketch::FeatureMode shown = extrude_mode_;
        if (!extrude_mode_explicit_) {
            const bool negative = numbuf_.empty() ? cmd_value_ < 0.0f : numbuf_[0] == '-';
            shown = negative ? sketch::FeatureMode::Cut
                    : sketch_body_ != EditMesh::kNone ? sketch::FeatureMode::Add
                                                      : sketch::FeatureMode::NewBody;
        }
        const sketch::FeatureMode modes[4] = {sketch::FeatureMode::NewBody, sketch::FeatureMode::Add,
                                              sketch::FeatureMode::Cut,
                                              sketch::FeatureMode::Intersect};
        const char* mode_keys[4] = {"mode:new", "mode:add", "mode:cut", "mode:intersect"};
        for (int i = 0; i < 4; ++i) {
            ImGui::SameLine(0, i == 0 ? 6.0f : 2.0f);
            const bool clicked = chip(sketch::mode_word(modes[i]), shown == modes[i]);
            ui_target(mode_keys[i]);
            if (clicked) {
                extrude_mode_ = modes[i];
                extrude_mode_explicit_ = true;
            }
        }
        ImGui::SameLine(0, 10.0f);
        const bool through_clicked = chip("THROUGH", extrude_through_);
        ui_target("mode:through");
        if (through_clicked) {
            extrude_through_ = !extrude_through_;
            // Through only means something for a cut or an intersection.
            if (extrude_through_ && shown != sketch::FeatureMode::Cut &&
                shown != sketch::FeatureMode::Intersect) {
                extrude_mode_ = sketch::FeatureMode::Cut;
                extrude_mode_explicit_ = true;
            }
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("CUT / INTERSECT RIGHT THROUGH THE BODY; ENTER COMMITS");
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor();
        return;
    }

    if (!sketch_idle()) return;
    sketch::Ref a, b;
    sketch_context(&a, &b);
    if (!a.valid()) return;
    const std::vector<sketch::Relation> offers = sketch::candidates(sk_, a, b);
    glm::vec2 anchor;
    if (!sk_anchor(b.valid() ? b : a, &anchor)) return;
    std::string name = sketch::ref_label(sk_, a);
    if (b.valid()) name += " + " + sketch::ref_label(sk_, b);

    if (sk_sel_.empty()) {
        // Resting on an entity: a card that only informs. It takes no pointer
        // input, so it can never hide the next thing you point at. Each offer
        // carries the key that applies it; a typed number sets the dimension.
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        ImFont* font = ImGui::GetFont();
        const float size = ImGui::GetFontSize();
        struct Run { std::string text; ImU32 color; };
        std::vector<std::vector<Run>> lines(1);
        lines[0].push_back({name, u32(INK)});
        int shown = 0;
        for (const sketch::Relation& offer : offers) {
            if (shown && shown % 3 == 0) lines.emplace_back();
            std::vector<Run>& line = lines.back();
            line.push_back({std::string("   ") + relation_key(offer.kind) + " ", u32(INK)});
            line.push_back({chip_label(sk_, offer, unit_scale(), unit_label()), u32(MUTE)});
            ++shown;
        }
        if (!numbuf_.empty()) {
            lines.emplace_back();
            lines.back().push_back({"> " + numbuf_, u32(INK)});
            lines.back().push_back({"   ENTER SETS IT", u32(MUTE)});
        } else if (offers.empty()) {
            lines[0].push_back({"   FULLY SAID", u32(MUTE)});
        }
        float width = 0.0f;
        for (const auto& line : lines) {
            float w = 0.0f;
            for (const Run& run : line) w += font->CalcTextSizeA(size, FLT_MAX, 0.0f, run.text.c_str()).x;
            width = std::max(width, w);
        }
        const float row = size + 4.0f;
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImVec2 pos(anchor.x + 18.0f, anchor.y + 16.0f);
        pos.x = std::min(pos.x, display.x - width - 24.0f);
        pos.y = std::min(pos.y, display.y - row * (float)lines.size() - 24.0f);
        dl->AddRectFilled(ImVec2(pos.x - 7, pos.y - 4),
                          ImVec2(pos.x + width + 7, pos.y + row * (float)lines.size() + 2),
                          u32(BG_PANEL), 3.0f);
        for (size_t i = 0; i < lines.size(); ++i) {
            float x = pos.x;
            for (const Run& run : lines[i]) {
                dl->AddText(font, size, ImVec2(x, pos.y + row * (float)i), run.color, run.text.c_str());
                x += font->CalcTextSizeA(size, FLT_MAX, 0.0f, run.text.c_str()).x;
            }
        }
        return;
    }

    // Clicked: the same offers as buttons that stay until the selection goes.
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImVec2 pos(anchor.x + 18.0f, anchor.y + 16.0f);
    pos.x = std::clamp(pos.x, ui_.sidebar_width() + 8.0f, std::max(ui_.sidebar_width() + 8.0f, display.x - 440.0f));
    pos.y = std::clamp(pos.y, ui_.menu_height() + 8.0f, std::max(ui_.menu_height() + 8.0f, display.y - 90.0f));
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 3.0f));
    ImGui::Begin("##sketch_chips", nullptr, flags);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(lin(ORANGE), "%s", name.c_str());
    int shown = 0;
    for (const sketch::Relation& offer : offers) {
        if (shown == 0) ImGui::SameLine(0, 8.0f);
        else if (shown % 3 != 0) ImGui::SameLine(0, 2.0f); // three to a row
        ImGui::PushID(shown);
        const std::string label = std::string(1, relation_key(offer.kind)) + "  " +
                                  chip_label(sk_, offer, unit_scale(), unit_label());
        const bool clicked = chip(label.c_str(), false);
        ui_target(std::string("chip:") + sketch::relation_word(offer.kind));
        if (clicked) sk_apply(offer);
        ImGui::PopID();
        ++shown;
    }
    if (offers.empty()) {
        ImGui::SameLine(0, 8.0f);
        ImGui::TextDisabled("FULLY SAID");
    }
    if (!numbuf_.empty()) {
        ImGui::TextColored(lin(INK), "> %s", numbuf_.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("ENTER SETS IT");
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
}

} // namespace photon
