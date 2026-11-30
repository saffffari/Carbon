// The exact document inside the app (GEOMETRY.md "Exact modeling core",
// DESIGN.md "Timeline and command line").
//
// An exact document is a timeline (cad::Document). Every commit builds a
// candidate timeline, evaluates it through the kernel, and publishes it with
// one undo step; emesh_ becomes the tessellation of the result. The mesh
// commands keep their pointer flow (picks, snaps, typed numbers) and commit
// features instead of mesh edits: a chamfer is a Chamfer feature, a gumball
// drag is a Move feature, PushPull is Press Pull. The tools that only exist
// for exact geometry (fillet, shell, revolve, sweep, loft, NURBS curves and
// surfaces, primitives) live here, as do the command line, the timeline and
// the browser.
#include "app.hpp"
#include "ui_icons.hpp"
#include "trace.hpp"

#include "cad/document_json.hpp"
#include "step_loader.hpp"
#include "theme.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>

namespace photon {

namespace {

bool project(const glm::mat4& vp, const glm::vec2& viewport, const glm::vec3& p, glm::vec2* out) {
    glm::vec4 c = vp * glm::vec4(p, 1.0f);
    if (c.w <= 1e-6f) return false;
    glm::vec3 ndc = glm::vec3(c) / c.w;
    out->x = (ndc.x * 0.5f + 0.5f) * viewport.x;
    out->y = (0.5f - ndc.y * 0.5f) * viewport.y;
    return true;
}

float seg_dist(glm::vec2 p, glm::vec2 a, glm::vec2 b) {
    const glm::vec2 ab = b - a;
    const float l2 = glm::dot(ab, ab);
    const float t = l2 > 1e-9f ? std::clamp(glm::dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
    return glm::length(p - (a + ab * t));
}

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string upper(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

// Two letters for a timeline chip; the full name lives in the tooltip.
// The glyph a timeline chip draws: the same one as the tool that made it.
icons::Icon chip_icon(const cad::FeatureData& d) {
    using namespace cad;
    using icons::Icon;
    return std::visit(
        [](const auto& f) -> Icon {
            using T = std::decay_t<decltype(f)>;
            if constexpr (std::is_same_v<T, SketchF>) return Icon::Sketch;
            else if constexpr (std::is_same_v<T, ExtrudeF>) return Icon::Extrude;
            else if constexpr (std::is_same_v<T, RevolveF>) return Icon::Revolve;
            else if constexpr (std::is_same_v<T, SweepF>) return Icon::Sweep;
            else if constexpr (std::is_same_v<T, LoftF>) return Icon::Loft;
            else if constexpr (std::is_same_v<T, FilletF>) return Icon::Fillet;
            else if constexpr (std::is_same_v<T, ChamferF>) return Icon::Chamfer;
            else if constexpr (std::is_same_v<T, ShellF>) return Icon::Shell;
            else if constexpr (std::is_same_v<T, DraftF>) return Icon::Draft;
            else if constexpr (std::is_same_v<T, HoleF>) return Icon::Hole;
            else if constexpr (std::is_same_v<T, CombineF>)
                return f.op == Op::Cut ? Icon::Subtract : f.op == Op::Intersect ? Icon::Intersect : Icon::Union;
            else if constexpr (std::is_same_v<T, MirrorF>) return Icon::Mirror;
            else if constexpr (std::is_same_v<T, PatternF>)
                return f.kind == PatternKind::Linear ? Icon::Pattern : Icon::Polar;
            else if constexpr (std::is_same_v<T, MoveF>) return Icon::Move;
            else if constexpr (std::is_same_v<T, SplitF>) return Icon::Split;
            else if constexpr (std::is_same_v<T, DeleteFaceF>) return Icon::DeleteFace;
            else if constexpr (std::is_same_v<T, PressPullF>) return Icon::PushPull;
            else if constexpr (std::is_same_v<T, PrimitiveF>)
                return f.kind == PrimitiveKind::Box ? Icon::Box : f.kind == PrimitiveKind::Cylinder ? Icon::Cylinder
                       : f.kind == PrimitiveKind::Sphere ? Icon::Sphere : f.kind == PrimitiveKind::Cone ? Icon::Cone
                                                                                                 : Icon::Torus;
            else if constexpr (std::is_same_v<T, DeleteBodyF>) return Icon::Discard;
            else if constexpr (std::is_same_v<T, ImportF>) return Icon::Import;
            else if constexpr (std::is_same_v<T, CurveF>)
                return f.kind == CurveKind::Helix ? Icon::Helix : f.kind == CurveKind::Circle ? Icon::Circle
                       : f.kind == CurveKind::Polyline ? Icon::Line : Icon::Curve;
            else if constexpr (std::is_same_v<T, SurfaceF>)
                return f.kind == SurfaceKind::Loft ? Icon::Surface : f.kind == SurfaceKind::Patch ? Icon::Patch
                       : f.kind == SurfaceKind::Planar ? Icon::PlanarSurface
                       : f.kind == SurfaceKind::Extrude ? Icon::ExtrudeCurve
                       : f.kind == SurfaceKind::Revolve ? Icon::RevolveSurface
                       : f.kind == SurfaceKind::Offset ? Icon::OffsetSurface : Icon::Surface;
            else if constexpr (std::is_same_v<T, JoinF>) return Icon::Join;
            else if constexpr (std::is_same_v<T, CapF>) return Icon::Cap;
            else if constexpr (std::is_same_v<T, ThickenF>) return Icon::Thicken;
            else return Icon::More;
        },
        d);
}

const char* chip_code(const cad::FeatureData& d) {
    using namespace cad;
    return std::visit(
        [](const auto& f) -> const char* {
            using T = std::decay_t<decltype(f)>;
            if constexpr (std::is_same_v<T, SketchF>) return "SK";
            else if constexpr (std::is_same_v<T, ExtrudeF>) return "EX";
            else if constexpr (std::is_same_v<T, RevolveF>) return "RV";
            else if constexpr (std::is_same_v<T, SweepF>) return "SW";
            else if constexpr (std::is_same_v<T, LoftF>) return "LO";
            else if constexpr (std::is_same_v<T, FilletF>) return "FI";
            else if constexpr (std::is_same_v<T, ChamferF>) return "CH";
            else if constexpr (std::is_same_v<T, ShellF>) return "SH";
            else if constexpr (std::is_same_v<T, DraftF>) return "DR";
            else if constexpr (std::is_same_v<T, HoleF>) return "HO";
            else if constexpr (std::is_same_v<T, CombineF>) return "CB";
            else if constexpr (std::is_same_v<T, MirrorF>) return "MI";
            else if constexpr (std::is_same_v<T, PatternF>) return "PA";
            else if constexpr (std::is_same_v<T, MoveF>) return "MV";
            else if constexpr (std::is_same_v<T, SplitF>) return "SL";
            else if constexpr (std::is_same_v<T, DeleteFaceF>) return "DF";
            else if constexpr (std::is_same_v<T, PressPullF>) return "PP";
            else if constexpr (std::is_same_v<T, PrimitiveF>)
                return f.kind == PrimitiveKind::Box ? "BX" : f.kind == PrimitiveKind::Cylinder ? "CY"
                       : f.kind == PrimitiveKind::Sphere ? "SP" : f.kind == PrimitiveKind::Cone ? "CN" : "TO";
            else if constexpr (std::is_same_v<T, DeleteBodyF>) return "DL";
            else if constexpr (std::is_same_v<T, ImportF>) return "IM";
            else if constexpr (std::is_same_v<T, CurveF>)
                return f.kind == CurveKind::Helix ? "HX" : f.kind == CurveKind::Circle ? "CI"
                       : f.kind == CurveKind::Polyline ? "PL" : "CV";
            else if constexpr (std::is_same_v<T, SurfaceF>)
                return f.kind == SurfaceKind::Loft ? "LS" : f.kind == SurfaceKind::Patch ? "PT"
                       : f.kind == SurfaceKind::Planar ? "PS" : f.kind == SurfaceKind::Extrude ? "EC"
                       : f.kind == SurfaceKind::Revolve ? "RS" : f.kind == SurfaceKind::Offset ? "OS"
                       : f.kind == SurfaceKind::EdgeSurface ? "ES" : "SW";
            else if constexpr (std::is_same_v<T, JoinF>) return "JN";
            else if constexpr (std::is_same_v<T, CapF>) return "CP";
            else if constexpr (std::is_same_v<T, ThickenF>) return "TH";
            else return "??";
        },
        d);
}

const char* tool_word(CadTool t) {
    switch (t) {
        case CadTool::Fillet: return "FILLET";
        case CadTool::Shell: return "SHELL";
        case CadTool::Draft: return "DRAFT";
        case CadTool::Revolve: return "REVOLVE";
        case CadTool::Sweep: return "SWEEP";
        case CadTool::Loft: return "LOFT";
        case CadTool::Curve: return "CURVE";
        case CadTool::Polyline: return "POLYLINE";
        case CadTool::ControlCurve: return "CONTROL CURVE";
        case CadTool::Circle3D: return "CIRCLE";
        case CadTool::Helix: return "HELIX";
        case CadTool::Box: return "BOX";
        case CadTool::Cylinder: return "CYLINDER";
        case CadTool::Sphere: return "SPHERE";
        case CadTool::Cone: return "CONE";
        case CadTool::Torus: return "TORUS";
        case CadTool::LoftSrf: return "LOFT SURFACE";
        case CadTool::PlanarSrf: return "PLANAR SURFACE";
        case CadTool::Patch: return "PATCH";
        case CadTool::EdgeSrf: return "EDGE SURFACE";
        case CadTool::ExtrudeCrv: return "EXTRUDE CURVE";
        case CadTool::RevolveSrf: return "REVOLVE SURFACE";
        case CadTool::Sweep1: return "SWEEP1";
        case CadTool::Thicken: return "THICKEN";
        case CadTool::OffsetSrf: return "OFFSET SURFACE";
        case CadTool::None: return "";
    }
    return "";
}

// The command line's vocabulary: Rhino names and Fusion names both work.
struct Verb {
    const char* name;
    const char* help;
};
const std::vector<Verb>& verbs() {
    static const std::vector<Verb> v = {
        {"box", "solid box: corner, length, width, height"},
        {"cylinder", "solid cylinder: centre, diameter, height"},
        {"sphere", "solid sphere: centre, diameter"},
        {"cone", "solid cone: centre, base diameter, height, top diameter"},
        {"torus", "solid torus: centre, ring diameter, tube diameter"},
        {"sketch", "pick a plane or a flat face and sketch on it"},
        {"line", "sketch polyline"},
        {"rectangle", "sketch rectangle"},
        {"circle", "sketch circle"},
        {"slot", "sketch slot"},
        {"arc", "sketch arc: start, end, a point on it (A in a line: tangent arc)"},
        {"spline", "sketch spline through clicked points"},
        {"polygon", "sketch regular polygon: centre, corner (type the sides)"},
        {"trim", "trim a sketch piece back to its crossings"},
        {"project", "bring a body edge into the sketch"},
        {"finish", "finish the open sketch into the timeline"},
        {"extrude", "extrude the open sketch: new body, join, cut, intersect"},
        {"revolve", "revolve the open sketch about a line or an axis"},
        {"sweep", "sweep the open sketch along a curve"},
        {"loft", "loft solid through sketches in order"},
        {"fillet", "round the selected edges"},
        {"chamfer", "bevel the selected edges"},
        {"shell", "hollow a body, opening the selected faces"},
        {"draft", "tilt the selected faces from a neutral plane"},
        {"hole", "drill a hole on a face"},
        {"presspull", "push or pull a flat face"},
        {"deleteface", "remove the selected faces and heal the body"},
        {"union", "join bodies (first selected keeps)"},
        {"subtract", "cut the other selected bodies from the first"},
        {"intersect", "keep what the selected bodies share"},
        {"mirror", "mirror the selected bodies across a flat face"},
        {"array", "linear pattern of the selected bodies"},
        {"polar", "circular pattern of the selected bodies"},
        {"split", "split bodies with a flat face's plane"},
        {"move", "move the selection"},
        {"copy", "copy the selection"},
        {"rotate", "rotate the selection"},
        {"scale", "scale the selection"},
        {"delete", "delete the selected bodies or faces"},
        {"curve", "NURBS curve through clicked points (InterpCrv)"},
        {"controlcurve", "NURBS curve from control points (Curve)"},
        {"polyline3d", "3D polyline through clicked points"},
        {"circle3d", "3D circle: centre, radius"},
        {"helix", "helix: centre, radius, pitch, turns"},
        {"loftsrf", "surface through curves in order"},
        {"planarsrf", "flat surface from closed curves"},
        {"patch", "surface that fills a closed boundary"},
        {"edgesrf", "surface from two to four edge curves"},
        {"extrudecrv", "surface by extruding a curve"},
        {"revolvesrf", "surface by revolving a curve"},
        {"sweep1", "surface: one rail, profile curves"},
        {"join", "sew the selected surfaces; closed becomes solid"},
        {"cap", "close flat openings of the selected surface"},
        {"thicken", "give the selected surface thickness"},
        {"offsetsrf", "offset the selected surface"},
        {"param", "param NAME = EXPRESSION (or just NAME = EXPRESSION)"},
        {"rollback", "move the timeline marker to the selected feature"},
        {"rollforward", "move the timeline marker to the end"},
        {"suppress", "suppress or restore the selected timeline feature"},
        {"exact", "make the open STEP/IGES file an exact timeline"},
        {"new", "new exact document"},
        {"save", "save the document"},
        {"exportstep", "export exact STEP"},
        {"exportiges", "export exact IGES"},
        {"exportstl", "export STL from the exact bodies"},
        {"volume", "volume, area and centroid of the selection"},
        {"undo", "undo"},
        {"redo", "redo"},
    };
    return v;
}

const std::map<std::string, std::string>& aliases() {
    static const std::map<std::string, std::string> a = {
        {"interpcrv", "curve"},      {"curvecv", "controlcurve"}, {"booleanunion", "union"},
        {"booleandifference", "subtract"}, {"booleanintersection", "intersect"},
        {"filletedge", "fillet"},    {"chamferedge", "chamfer"},  {"arraypolar", "polar"},
        {"pattern", "array"},        {"combine", "union"},        {"rect", "rectangle"},
        {"cyl", "cylinder"},         {"pushpull", "presspull"},   {"pp", "presspull"},
        {"extrudesrf", "extrudecrv"}, {"loftsurface", "loftsrf"}, {"networksrf", "patch"},
        {"massprops", "volume"},     {"step", "exportstep"},      {"stl", "exportstl"},
        {"iges", "exportiges"},
    };
    return a;
}

} // namespace

std::string App::cad_label(double mm) const {
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.2f %s", mm / unit_scale(), unit_label());
    return buf;
}

// --- document lifecycle -------------------------------------------------------------

void App::cad_new() {
    cad_doc_ = cad::Document{};
    cad_doc_.units = units_;
    if (!cad_eval_) cad_eval_ = std::make_unique<cad::Evaluator>();
    cad_eval_->clear();
    cad_ev_ = cad::Evaluation{};
    cad_face_body_.clear();
    cad_face_local_.clear();
    cad_curves_.clear();
    cad_undo_.clear();
    cad_redo_.clear();
    cad_sel_feature_ = cad_edit_feature_ = cad_sk_edit_ = 0;
    cad_path_.clear();
    cad_mode_ = cad::kernel_available();
}

bool App::cad_open(const std::string& path) {
    cad::Document doc;
    std::string err;
    if (!cad::load_document(path, &doc, &err)) {
        hint_ = "OPEN FAILED: " + upper(err);
        return false;
    }
    if (!cad::kernel_available()) {
        hint_ = "THIS CARBON WAS BUILT WITHOUT THE EXACT KERNEL";
        return false;
    }
    sketch_clear();
    part_clear();
    alu_clear();
    cad_new();
    undo_stack_.clear();
    redo_stack_.clear();
    cad_doc_ = std::move(doc);
    units_ = cad_doc_.units;
    std::vector<std::pair<uint32_t, std::string>> errs;
    cad::resolve(&cad_doc_, &errs, &err);
    cad_ev_ = cad_eval_->run(cad_doc_, errs);
    emesh_ = EditMesh{};
    cad_publish(true);
    refit();
    cad_path_ = path;
    current_path_ = path;
    std::string stem = std::filesystem::path(path).stem().string();
    file_name_ = upper(stem);
    if (cad_doc_.name.empty()) cad_doc_.name = stem;
    dirty_ = false;
    char buf[160];
    std::snprintf(buf, sizeof buf, "%zu FEATURES \xC2\xB7 %zu BODIES \xC2\xB7 %d MS", cad_doc_.features.size(),
                  cad_ev_.model.bodies().size(), (int)(cad_ev_.ms + 0.5));
    hint_ = cad_ev_.ok ? std::string(buf) : std::string(buf) + " \xC2\xB7 " + cad_ev_.message;
    return true;
}

bool App::cad_save(const std::string& path, bool replace) {
    if (cad_doc_.name.empty()) cad_doc_.name = std::filesystem::path(path).stem().string();
    cad_doc_.units = units_;
    std::string err;
    if (!cad::save_document(path, cad_doc_, replace, &err)) {
        hint_ = "SAVE FAILED: " + upper(err);
        return false;
    }
    cad_path_ = path;
    current_path_ = path;
    file_name_ = upper(std::filesystem::path(path).stem().string());
    dirty_ = false;
    hint_ = "SAVED " + std::filesystem::path(path).filename().string();
    return true;
}

// The open STEP/IGES file becomes the first feature of an exact timeline.
bool App::cad_make_exact() {
    if (cad_mode_) return true;
    if (!cad::kernel_available()) {
        hint_ = "THIS CARBON WAS BUILT WITHOUT THE EXACT KERNEL";
        return false;
    }
    if (!emesh_.empty() && (current_path_.empty() || !file_is_step(current_path_) || !alu_.empty() ||
                            workshop_bound_)) {
        hint_ = "EXACT TOOLS NEED A STEP/IGES FILE OR A NEW DOCUMENT \xC2\xB7 FILE > NEW";
        return false;
    }
    if (emesh_.empty()) {
        cad_new();
        return cad_mode_;
    }
    cad::ImportF im;
    std::string err;
    if (!cad::import_file(current_path_, &im, &err)) {
        hint_ = "EXACT IMPORT FAILED: " + err;
        return false;
    }
    const std::string source = current_path_;
    cad_new();
    cad::Document d;
    d.units = units_;
    d.name = std::filesystem::path(source).stem().string();
    d.add(cad::Feature{0, "", false, im});
    if (!cad_commit(std::move(d), "EXACT: " + std::filesystem::path(source).filename().string())) {
        cad_mode_ = false;
        return false;
    }
    // The source stays sacred: saving writes a new .carbon beside it.
    cad_path_.clear();
    hint_ += " \xC2\xB7 PICK AGAIN, EVERYTHING IS EXACT NOW";
    return true;
}

bool App::cad_commit(cad::Document candidate, const std::string& ok_hint, uint32_t added) {
    if (!cad::kernel_available()) {
        hint_ = "THIS CARBON WAS BUILT WITHOUT THE EXACT KERNEL";
        return false;
    }
    if (!cad_eval_) cad_eval_ = std::make_unique<cad::Evaluator>();
    candidate.units = units_;
    std::vector<std::pair<uint32_t, std::string>> errs;
    std::string why;
    if (!cad::resolve(&candidate, &errs, &why)) {
        hint_ = "PARAMETERS: " + why;
        return false;
    }
    Trace t_commit("exact commit");
    cad::Evaluation ev;
    {
        Trace t("  evaluate");
        ev = cad_eval_->run(candidate, errs);
    }
    if (added) {
        for (const cad::FeatureResult& r : ev.results)
            if (r.feature == added && r.state == cad::FeatureState::Failed) {
                const cad::Feature* f = candidate.feature(added);
                hint_ = (f ? upper(f->name) + ": " : std::string()) + r.message;
                if (!r.detail.empty()) std::fprintf(stderr, "[carbon] %s: %s\n", hint_.c_str(), r.detail.c_str());
                return false;
            }
    }
    {
        Trace t("  undo snapshot");
        backup_ = emesh_;
        push_undo();
    }
    cad_doc_ = std::move(candidate);
    cad_ev_ = std::move(ev);
    cad_mode_ = true;
    cad_publish(true);
    dirty_ = true;
    char timing[48];
    std::snprintf(timing, sizeof timing, " \xC2\xB7 %d MS", (int)(cad_ev_.ms + 0.5));
    hint_ = ok_hint + timing;
    if (!cad_ev_.ok) hint_ += " \xC2\xB7 " + upper(cad_ev_.message);
    if (added) {
        cad_sel_feature_ = added;
        cad_edit_feature_ = 0; // a new feature closes the editor of an older one
    }
    return true;
}

void App::cad_publish(bool frame_view) {
    Trace t_pub("  publish");
    cad::Tessellation t;
    {
        Trace tt("    tessellate");
        t = cad_ev_.model.tessellate();
    }
    const bool was_empty = emesh_.empty();
    const float old_radius = scene_radius_;
    emesh_ = std::move(t.mesh);
    cad_face_body_ = std::move(t.face_body);
    cad_face_local_ = std::move(t.face_local);
    cad_curves_ = std::move(t.curves);
    const auto& bodies = cad_ev_.model.bodies();
    solid_hidden_.assign(emesh_.solid_count, 0);
    solid_locked_.assign(emesh_.solid_count, 0);
    emesh_.imported_materials = cad_doc_.materials; // ids >= kMaterialCount in the styles below
    for (uint32_t i = 0; i < (uint32_t)bodies.size() && i < emesh_.solid_count; ++i) {
        if (const cad::BodyStyle* s = cad_doc_.style(bodies[i].key)) {
            if (s->hidden) solid_hidden_[i] = 1;
            if (s->material >= 0) emesh_.set_material_solids({i}, (uint8_t)s->material);
        }
    }
    sel_.clear();
    hover_ = -1;
    if (!emesh_.empty()) {
        scene_radius_ = std::max(emesh_.radius(), 1e-4f);
        camera_.set_scene_scale(scene_radius_);
    }
    rebuild_grid();
    cad_refresh_snaps();
    rebuild_render_data();
    if (frame_view && !emesh_.empty() && (was_empty || scene_radius_ > old_radius * 3.0f)) refit();
}

void App::cad_refresh_snaps() {
    cad_snap_points_.clear();
    if (!cad_mode_) return;
    for (const cad::SnapPoint& s : cad_ev_.model.snap_points()) {
        SnapType t = SnapType::End;
        switch (s.kind) {
            case cad::SnapPoint::Vertex: t = SnapType::End; break;
            case cad::SnapPoint::Mid: t = SnapType::Mid; break;
            case cad::SnapPoint::Center:
            case cad::SnapPoint::FaceCenter: t = SnapType::Cen; break;
            case cad::SnapPoint::Quadrant: t = SnapType::Quad; break;
        }
        cad_snap_points_.push_back({glm::vec3(s.p), t, s.body});
    }
}

void App::cad_restore(CadRev rev) {
    cad_doc_ = std::move(rev.doc);
    cad_ev_ = std::move(rev.ev);
    cad_face_body_ = std::move(rev.face_body);
    cad_face_local_ = std::move(rev.face_local);
    cad_curves_ = std::move(rev.curves);
    cad_mode_ = rev.mode;
    if (cad_sel_feature_ && !cad_doc_.feature(cad_sel_feature_)) cad_sel_feature_ = 0;
    if (cad_edit_feature_ && !cad_doc_.feature(cad_edit_feature_)) cad_edit_feature_ = 0;
    if (cad_mode_) {
        solid_hidden_.assign(emesh_.solid_count, 0);
        solid_locked_.assign(emesh_.solid_count, 0);
        const auto& bodies = cad_ev_.model.bodies();
        for (uint32_t i = 0; i < (uint32_t)bodies.size() && i < emesh_.solid_count; ++i)
            if (const cad::BodyStyle* s = cad_doc_.style(bodies[i].key); s && s->hidden) solid_hidden_[i] = 1;
    }
    cad_refresh_snaps();
}

// --- picks -> references --------------------------------------------------------------

cad::BodyKey App::cad_body_of_solid(uint32_t solid) const {
    const auto& b = cad_ev_.model.bodies();
    return solid < b.size() ? b[solid].key : cad::BodyKey{};
}

bool App::cad_face_of(uint32_t f, uint32_t* body, uint32_t* face) const {
    if (f >= emesh_.faces.size()) return false;
    const uint32_t g = emesh_.faces[f].seed;
    if (g >= cad_face_body_.size()) return false;
    *body = cad_face_body_[g];
    *face = cad_face_local_[g];
    return true;
}

bool App::cad_face_ref_of(uint32_t f, const glm::dvec3& point, cad::FaceRef* out) const {
    uint32_t b = 0, k = 0;
    if (!cad_face_of(f, &b, &k)) return false;
    *out = cad_ev_.model.face_ref(b, k, point);
    return out->body.valid();
}

bool App::cad_edge_ref_of(uint32_t e, cad::EdgeRef* out) const {
    if (e >= emesh_.edges.size()) return false;
    const EditMesh::Edge& E = emesh_.edges[e];
    if (E.t0 == EditMesh::kNone || E.t1 == EditMesh::kNone) return false;
    uint32_t ba = 0, ka = 0, bb = 0, kb = 0;
    if (!cad_face_of(emesh_.tri_face[E.t0], &ba, &ka) || !cad_face_of(emesh_.tri_face[E.t1], &bb, &kb) || ba != bb)
        return false;
    const glm::dvec3 mid = 0.5 * (glm::dvec3(emesh_.pos[E.v0]) + glm::dvec3(emesh_.pos[E.v1]));
    const int edge = cad_ev_.model.edge_between(ba, ka, kb, mid);
    if (edge < 0) return false;
    *out = cad_ev_.model.edge_ref(ba, (uint32_t)edge, mid);
    return out->body.valid();
}

const std::vector<uint32_t>& App::cad_edge_group(uint32_t e) const {
    static const std::vector<uint32_t> none;
    if (cad_edge_groups_rev_ != geometry_rev_) {
        cad_edge_groups_.clear();
        for (uint32_t i = 0; i < (uint32_t)emesh_.edges.size(); ++i) {
            const EditMesh::Edge& E = emesh_.edges[i];
            if (!E.feature || E.t0 == EditMesh::kNone || E.t1 == EditMesh::kNone) continue;
            uint32_t a = emesh_.tri_face[E.t0], b = emesh_.tri_face[E.t1];
            if (a > b) std::swap(a, b);
            cad_edge_groups_[((uint64_t)a << 32) | b].push_back(i);
        }
        cad_edge_groups_rev_ = geometry_rev_;
    }
    if (e >= emesh_.edges.size()) return none;
    const EditMesh::Edge& E = emesh_.edges[e];
    if (E.t0 == EditMesh::kNone || E.t1 == EditMesh::kNone) return none;
    uint32_t a = emesh_.tri_face[E.t0], b = emesh_.tri_face[E.t1];
    if (a > b) std::swap(a, b);
    auto it = cad_edge_groups_.find(((uint64_t)a << 32) | b);
    return it == cad_edge_groups_.end() ? none : it->second;
}

std::vector<cad::BodyKey> App::cad_selected_bodies() const {
    std::vector<cad::BodyKey> out;
    auto add = [&](uint32_t solid) {
        if (solid < solid_hidden_.size() && solid_hidden_[solid]) return;
        const cad::BodyKey k = cad_body_of_solid(solid);
        if (k.valid() && std::find(out.begin(), out.end(), k) == out.end()) out.push_back(k);
    };
    if (sel_kind_ == EditMode::Object)
        for (uint32_t s : sel_) add(s);
    else if (sel_kind_ == EditMode::Face)
        for (uint32_t f : sel_)
            if (f < emesh_.faces.size()) add(emesh_.faces[f].solid);
    return out;
}

// --- the mesh commands, committed as features ------------------------------------------

namespace {
template <class... Ts>
struct overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts>
overloaded(Ts...) -> overloaded<Ts...>;
} // namespace

bool App::cad_commit_geom_op(const geom::GeometryOp& op, const std::string& ok_hint) {
    cad::Document d = cad_doc_;
    uint32_t added = 0;
    std::string refusal;
    auto body_keys = [&](const std::vector<uint32_t>& solids) {
        std::vector<cad::BodyKey> keys;
        for (uint32_t s : solids)
            if (cad::BodyKey k = cad_body_of_solid(s); k.valid()) keys.push_back(k);
        return keys;
    };
    auto fixed_plane = [](const geom::PlaneFrame& f) {
        cad::PlaneRef p;
        p.kind = cad::PlaneKind::Fixed;
        p.fixed = f;
        return p;
    };
    // A profile on a picked face becomes a sketch on that face (fixed loops in
    // the face's own frame), so it follows the face when it moves.
    auto face_sketch = [&](const geom::Profile& prof, const geom::PlaneFrame& frame) {
        cad::SketchF s;
        s.plane = fixed_plane(frame);
        geom::PlaneFrame target = frame;
        cad::FaceRef fr;
        if (op_face_ < emesh_.faces.size() &&
            cad_face_ref_of(op_face_, glm::dvec3(emesh_.faces[op_face_].center), &fr)) {
            cad::PlaneRef pr;
            pr.kind = cad::PlaneKind::Face;
            pr.face = fr;
            geom::PlaneFrame resolved;
            if (cad_ev_.model.resolve_plane(pr, &resolved)) {
                s.plane = pr;
                target = resolved;
            }
        }
        for (const auto& loop : prof.loops) {
            std::vector<glm::dvec2> l;
            for (const glm::dvec2& p : loop) l.push_back(target.to_plane(frame.to_world(p)));
            s.fixed_loops.push_back(std::move(l));
        }
        return s;
    };
    std::visit(
        overloaded{
            [&](const geom::ChamferEdges& o) {
                cad::ChamferF c;
                for (uint32_t e : o.edges) {
                    cad::EdgeRef r;
                    if (!cad_edge_ref_of(e, &r)) continue;
                    bool dup = false;
                    for (const auto& x : c.edges)
                        if (x.body == r.body && x.name == r.name) dup = true;
                    if (!dup) c.edges.push_back(r);
                }
                if (c.edges.empty()) refusal = "CHAMFER: PICK EDGES BETWEEN TWO FACES";
                c.distance = cad::Expr(o.distance);
                added = d.add(cad::Feature{0, "", false, c});
            },
            [&](const geom::Hole& o) {
                cad::HoleF h;
                if (op_face_ >= emesh_.faces.size() || !cad_face_ref_of(op_face_, o.frame.origin, &h.face)) {
                    refusal = "HOLE: PICK A FLAT FACE";
                    return;
                }
                h.points = {o.frame.origin};
                h.diameter = cad::Expr(o.diameter);
                h.through = o.through;
                h.depth = cad::Expr(o.through ? 10.0 : o.depth);
                added = d.add(cad::Feature{0, "", false, h});
            },
            [&](const geom::BooleanBodies& o) {
                cad::CombineF c;
                const auto lhs = body_keys(o.lhs), rhs = body_keys(o.rhs);
                if (lhs.empty() || rhs.empty()) {
                    refusal = "BOOLEAN: SELECT 2+ BODIES";
                    return;
                }
                c.target = lhs[0];
                c.tools = rhs;
                c.op = o.mode == geom::BodyBool::Union ? cad::Op::Join
                       : o.mode == geom::BodyBool::Difference ? cad::Op::Cut
                                                              : cad::Op::Intersect;
                added = d.add(cad::Feature{0, "", false, c});
            },
            [&](const geom::MirrorBodies& o) {
                cad::MirrorF m;
                m.bodies = body_keys(o.bodies);
                m.plane = fixed_plane(o.plane);
                added = d.add(cad::Feature{0, "", false, m});
            },
            [&](const geom::SplitBodies& o) {
                for (const cad::BodyKey& k : body_keys(o.bodies)) {
                    const int bi = cad_ev_.model.body_index(k);
                    if (bi < 0) continue;
                    const cad::BodyInfo& info = cad_ev_.model.bodies()[(size_t)bi];
                    // only bodies the plane crosses
                    double lo = 1e300, hi = -1e300;
                    for (int c = 0; c < 8; ++c) {
                        const glm::dvec3 p((c & 1) ? info.bmax.x : info.bmin.x, (c & 2) ? info.bmax.y : info.bmin.y,
                                           (c & 4) ? info.bmax.z : info.bmin.z);
                        const double s = glm::dot(p - o.plane.origin, o.plane.z);
                        lo = std::min(lo, s);
                        hi = std::max(hi, s);
                    }
                    if (lo > -1e-9 || hi < 1e-9) continue;
                    cad::SplitF s;
                    s.body = k;
                    s.plane = fixed_plane(o.plane);
                    added = d.add(cad::Feature{0, "", false, s});
                }
                if (!added) refusal = "SPLIT: THE PLANE CROSSES NO BODY";
            },
            [&](const geom::LinearPattern& o) {
                cad::PatternF p;
                p.bodies = body_keys(o.bodies);
                p.kind = cad::PatternKind::Linear;
                const double len = glm::length(o.step);
                if (len < 1e-12) {
                    refusal = "ARRAY: OFFSET IS ZERO";
                    return;
                }
                p.direction = o.step / len;
                p.spacing = cad::Expr(len);
                p.count = cad::Expr((double)o.count);
                added = d.add(cad::Feature{0, "", false, p});
            },
            [&](const geom::CircularPattern& o) {
                cad::PatternF p;
                p.bodies = body_keys(o.bodies);
                p.kind = cad::PatternKind::Circular;
                p.axis.kind = cad::AxisKind::Fixed;
                p.axis.origin = o.axis_origin;
                p.axis.dir = o.axis_dir;
                p.count = cad::Expr((double)o.count);
                p.angle = cad::Expr(o.step_deg * (double)o.count);
                added = d.add(cad::Feature{0, "", false, p});
            },
            [&](const geom::ExtrudeProfile& o) {
                cad::SketchF s = face_sketch(o.profile, o.frame);
                const uint32_t sid = d.add(cad::Feature{0, "", false, s});
                cad::ExtrudeF e;
                e.profile.sketch = sid;
                e.distance = cad::Expr(o.distance);
                e.op = o.mode == geom::BoolMode::Add ? cad::Op::Join
                       : o.mode == geom::BoolMode::Cut ? cad::Op::Cut
                                                       : cad::Op::Intersect;
                e.targets = body_keys(o.targets);
                added = d.add(cad::Feature{0, "", false, e});
            },
            [&](const geom::Pocket& o) {
                cad::SketchF s = face_sketch(o.profile, o.frame);
                const uint32_t sid = d.add(cad::Feature{0, "", false, s});
                cad::ExtrudeF e;
                e.profile.sketch = sid;
                e.distance = cad::Expr(-o.depth);
                e.op = cad::Op::Cut;
                e.targets = body_keys(o.targets);
                added = d.add(cad::Feature{0, "", false, e});
            },
            [&](const auto&) { refusal = "NOT AVAILABLE IN AN EXACT DOCUMENT YET"; },
        },
        op);
    if (!refusal.empty()) {
        hint_ = refusal;
        return false;
    }
    if (!cad_commit(std::move(d), ok_hint, added)) return false;
    reset_transform_state();
    return true;
}

bool App::cad_commit_edit(const glm::mat4& M) {
    if (cmd_ == Cmd::PushPull) {
        const double dist = glm::dot(glm::dvec3(glm::vec3(M[3])), glm::dvec3(cmd_dir_));
        const uint32_t face = op_face_;
        if (!backup_.empty()) emesh_ = backup_; // undo the mesh prepare; seeds are intact
        cad::FaceRef fr;
        const bool ok = face < emesh_.faces.size() &&
                        cad_face_ref_of(face, glm::dvec3(emesh_.faces[face].center), &fr);
        reset_transform_state();
        rebuild_render_data();
        if (!ok || std::fabs(dist) < 1e-9) {
            hint_ = ok ? "PRESS PULL: DISTANCE IS ZERO" : "PRESS PULL: PICK A FLAT FACE";
            return false;
        }
        cad::Document d = cad_doc_;
        cad::PressPullF p;
        p.face = fr;
        p.distance = cad::Expr(dist);
        const uint32_t id = d.add(cad::Feature{0, "", false, p});
        return cad_commit(std::move(d), std::string(dist > 0 ? "PULL " : "PUSH ") + cad_label(std::fabs(dist)), id);
    }
    // Whole bodies only: an exact body moves as one.
    const bool copy = cmd_ == Cmd::Copy;
    std::vector<cad::BodyKey> keys;
    if (sel_kind_ == EditMode::Object) {
        for (uint32_t s : sel_) {
            const cad::BodyKey k = cad_body_of_solid(s);
            if (k.valid() && std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
        }
    }
    if (!backup_.empty()) emesh_ = backup_;
    reset_transform_state();
    rebuild_render_data();
    if (keys.empty()) {
        hint_ = "MOVE WHOLE BODIES IN AN EXACT DOCUMENT (TAB TO OBJ)";
        return false;
    }
    cad::Document d = cad_doc_;
    cad::MoveF m;
    m.bodies = keys;
    m.copy = copy;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) m.matrix[c][r] = (double)M[c][r];
    const uint32_t id = d.add(cad::Feature{0, "", false, m});
    const std::vector<uint32_t> keep = sel_;
    const bool ok = cad_commit(std::move(d), copy ? "COPIED" : "MOVED", id);
    if (ok && !copy) {
        // the moved bodies stay selected, gumball-ready
        edit_mode_ = sel_kind_ = EditMode::Object;
        for (const cad::BodyKey& k : keys)
            if (int bi = cad_ev_.model.body_index(k); bi >= 0) sel_.push_back((uint32_t)bi);
    }
    (void)keep;
    return ok;
}

bool App::cad_delete_selection() {
    cad::Document d = cad_doc_;
    uint32_t id = 0;
    if (sel_kind_ == EditMode::Object) {
        cad::DeleteBodyF del;
        del.bodies = cad_selected_bodies();
        if (del.bodies.empty()) {
            hint_ = "DELETE: NOTHING SELECTED";
            return false;
        }
        id = d.add(cad::Feature{0, "", false, del});
    } else if (sel_kind_ == EditMode::Face) {
        cad::DeleteFaceF del;
        for (uint32_t f : sel_) {
            cad::FaceRef r;
            if (f < emesh_.faces.size() && cad_face_ref_of(f, glm::dvec3(emesh_.faces[f].center), &r))
                del.faces.push_back(r);
        }
        if (del.faces.empty()) {
            hint_ = "DELETE FACE: NOTHING SELECTED";
            return false;
        }
        id = d.add(cad::Feature{0, "", false, del});
    } else {
        hint_ = "DELETE NEEDS OBJECT OR FACE MODE";
        return false;
    }
    return cad_commit(std::move(d), sel_kind_ == EditMode::Face ? "FACES REMOVED, BODY HEALED" : "DELETED", id);
}

void App::cad_add_primitive(int kind, float a, float b, float c) {
    cad::Document d = cad_doc_;
    cad::PrimitiveF p;
    p.frame = geom::PlaneFrame{};
    switch (kind) {
        case 0:
            p.kind = cad::PrimitiveKind::Box;
            p.a = cad::Expr((double)a);
            p.b = cad::Expr((double)b);
            p.c = cad::Expr((double)c);
            p.frame.origin = {-0.5 * a, -0.5 * b, 0.0};
            break;
        case 1:
            p.kind = cad::PrimitiveKind::Cylinder;
            p.a = cad::Expr((double)a);
            p.b = cad::Expr((double)b);
            break;
        case 2:
            p.kind = cad::PrimitiveKind::Sphere;
            p.a = cad::Expr((double)a);
            p.frame.origin = {0.0, 0.0, 0.5 * a};
            break;
        case 3:
            p.kind = cad::PrimitiveKind::Cone;
            p.a = cad::Expr((double)a);
            p.b = cad::Expr((double)b);
            p.c = cad::Expr(0.0);
            break;
        default:
            hint_ = "PLANE: USE PLANARSRF ON A CLOSED CURVE";
            return;
    }
    const uint32_t id = d.add(cad::Feature{0, "", false, p});
    if (cad_commit(std::move(d), std::string("ADDED ") + cad::primitive_word(p.kind), id)) {
        edit_mode_ = sel_kind_ = EditMode::Object;
        if (int bi = cad_ev_.model.body_index({id, 0}); bi >= 0) sel_.assign(1, (uint32_t)bi);
    }
}

// --- sketches ----------------------------------------------------------------------------

bool App::cad_sketch_begin(const cad::PlaneRef& plane, uint32_t body) {
    geom::PlaneFrame frame;
    std::string why;
    if (!cad_ev_.model.resolve_plane(plane, &frame, &why)) {
        hint_ = "SKETCH PLANE: " + why;
        return false;
    }
    sketch_clear();
    sketch_frame_ = frame;
    sk_plane_ = sketch::PlaneRef{};
    sk_plane_.kind = sketch::PlaneKind::Fixed;
    sk_plane_.fixed = frame;
    cad_sk_plane_ = plane;
    sketch_body_ = body;
    sketch_active_ = true;
    return true;
}

bool App::cad_pin_face(int face) {
    if (face < 0 || (uint32_t)face >= emesh_.faces.size()) return false;
    uint32_t b = 0, k = 0;
    if (!cad_face_of((uint32_t)face, &b, &k)) return false;
    cad::FaceInfo info;
    if (!cad_ev_.model.face_info(b, k, &info) || info.type != cad::SurfaceType::Plane) {
        hint_ = "SKETCH: THAT FACE IS NOT FLAT";
        return false;
    }
    char* tail = nullptr;
    const double typed = numbuf_.empty() ? 0.0 : std::strtod(numbuf_.c_str(), &tail);
    cad::PlaneRef p;
    p.kind = cad::PlaneKind::Face;
    p.face = cad_ev_.model.face_ref(b, k, info.center);
    p.offset = cad::Expr(typed * unit_scale());
    if (!cad_sketch_begin(p, emesh_.faces[(size_t)face].solid)) return false;
    hint_ = "SKETCH ON " + upper(cad_ev_.model.bodies()[b].name) + " FACE \xC2\xB7 L LINE \xC2\xB7 B RECT \xC2\xB7 K CIRCLE \xC2\xB7 E EXTRUDES";
    return true;
}

bool App::cad_pin_origin(int axis, double offset) {
    cad::PlaneRef p;
    p.kind = axis == 1 ? cad::PlaneKind::XZ : axis == 2 ? cad::PlaneKind::YZ : cad::PlaneKind::XY;
    p.offset = cad::Expr(offset);
    if (!cad_sketch_begin(p, EditMesh::kNone)) return false;
    hint_ = std::string("SKETCH ON ") + (axis == 1 ? "XZ" : axis == 2 ? "YZ" : "XY") +
            (offset != 0.0 ? " " + cad_label(offset) : std::string()) +
            " \xC2\xB7 L LINE \xC2\xB7 B RECT \xC2\xB7 K CIRCLE \xC2\xB7 E EXTRUDES";
    return true;
}

cad::SketchF App::cad_open_sketch() const {
    cad::SketchF s;
    s.plane = cad_sk_plane_;
    s.sketch = sk_;
    s.fixed_loops = sketch_loops_;
    return s;
}

void App::cad_extrude_commit(double distance) {
    if (cad_sk_edit_) { // re-editing a sketch: E finishes it in place
        cad_finish_sketch();
        return;
    }
    if (!extrude_through_ && (!std::isfinite(distance) || distance == 0.0)) {
        hint_ = "EXTRUDE: DISTANCE MUST BE NON-ZERO";
        return;
    }
    using sketch::FeatureMode;
    FeatureMode mode = extrude_mode_;
    if (!extrude_mode_explicit_)
        mode = distance < 0.0 ? FeatureMode::Cut
               : sketch_body_ != EditMesh::kNone ? FeatureMode::Add : FeatureMode::NewBody;
    const cad::Op op = mode == FeatureMode::Add ? cad::Op::Join
                       : mode == FeatureMode::Cut ? cad::Op::Cut
                       : mode == FeatureMode::Intersect ? cad::Op::Intersect
                                                        : cad::Op::NewBody;
    if (cad_ev_.model.bodies().empty() && op != cad::Op::NewBody) {
        hint_ = std::string(cad::op_word(op)) + ": THERE IS NO BODY YET \xE2\x80\x94 USE NEW BODY";
        return;
    }
    cad::Document d = cad_doc_;
    const uint32_t sid = d.add(cad::Feature{0, "", false, cad_open_sketch()});
    cad::ExtrudeF e;
    e.profile.sketch = sid;
    e.op = op;
    if (op != cad::Op::NewBody && sketch_body_ != EditMesh::kNone)
        if (cad::BodyKey k = cad_body_of_solid(sketch_body_); k.valid()) e.targets = {k};
    const bool through = extrude_through_ && (op == cad::Op::Cut || op == cad::Op::Intersect);
    e.extent = through ? cad::Extent::Through : cad::Extent::Distance;
    e.distance = cad::Expr(through ? -1.0 : distance);
    const uint32_t eid = d.add(cad::Feature{0, "", false, e});
    const std::string label = std::string(cad::op_word(op)) + " " + (through ? std::string("THROUGH ALL") : cad_label(std::fabs(distance)));
    if (!cad_commit(std::move(d), label, eid)) return; // the sketch stays open
    reset_transform_state();
    sketch_clear();
    hint_ += " \xC2\xB7 Q SKETCHES ON A FACE";
}

bool App::cad_finish_sketch(uint32_t* id_out) {
    if (!sketch_active_) {
        hint_ = "NO SKETCH IS OPEN";
        return false;
    }
    if (sk_.empty() && sketch_loops_.empty() && !cad_sk_edit_) {
        hint_ = "THE SKETCH IS EMPTY";
        return false;
    }
    cad::Document d = cad_doc_;
    uint32_t id = 0;
    std::string label;
    if (cad_sk_edit_) {
        cad::Feature* f = d.feature(cad_sk_edit_);
        if (!f || !std::holds_alternative<cad::SketchF>(f->data)) {
            hint_ = "THE SKETCH BEING EDITED IS GONE";
            return false;
        }
        cad::SketchF s = cad_open_sketch();
        s.plane = std::get<cad::SketchF>(f->data).plane;
        f->data = s;
        id = f->id;
        label = upper(f->name) + " UPDATED";
    } else {
        id = d.add(cad::Feature{0, "", false, cad_open_sketch()});
        label = "SKETCH FINISHED";
    }
    if (!cad_commit(std::move(d), label, cad_sk_edit_ ? 0 : id)) return false;
    reset_transform_state();
    sketch_clear();
    cad_sk_edit_ = 0;
    if (id_out) *id_out = id;
    return true;
}

bool App::cad_edit_sketch(uint32_t feature) {
    const cad::Feature* f = cad_doc_.feature(feature);
    if (!f || !std::holds_alternative<cad::SketchF>(f->data)) return false;
    geom::PlaneFrame frame;
    if (!cad_ev_.model.sketch_frame(feature, &frame)) {
        hint_ = upper(f->name) + " IS NOT BUILT (ROLLED BACK OR FAILED)";
        return false;
    }
    const cad::SketchF& s = std::get<cad::SketchF>(f->data);
    if (transform_active()) cancel_command(true);
    sketch_clear();
    sketch_frame_ = frame;
    sk_plane_ = sketch::PlaneRef{};
    sk_plane_.kind = sketch::PlaneKind::Fixed;
    sk_plane_.fixed = frame;
    cad_sk_plane_ = s.plane;
    sk_ = s.sketch;
    sketch_loops_ = s.fixed_loops;
    sketch_active_ = true;
    cad_sk_edit_ = feature;
    sk_edit_feature_ = 0;
    ++sk_stamp_;
    hint_ = "EDITING " + upper(f->name) + " \xC2\xB7 ENTER FINISHES \xC2\xB7 ESC ESC LEAVES IT AS IT WAS";
    return true;
}

// --- exact tools ------------------------------------------------------------------------

bool App::cad_value(double* out, cad::Dim dim) {
    if (numbuf_.empty()) return false;
    std::map<std::string, const cad::Parameter*> by;
    for (const cad::Parameter& p : cad_doc_.params) by[p.name] = &p;
    cad::Lookup look = [&](const std::string& n, double* v, cad::Dim* d) {
        auto it = by.find(n);
        if (it == by.end()) return false;
        *v = it->second->value;
        *d = it->second->dim;
        return true;
    };
    std::string why;
    const double unit_mm = dim == cad::Dim::Length ? (double)unit_scale() : 1.0;
    if (!cad::eval(numbuf_, dim, unit_mm, look, out, &why)) {
        hint_ = why;
        numbuf_.clear();
        return false;
    }
    numbuf_.clear();
    return true;
}

bool App::cad_place_point(glm::dvec3* out) const {
    if (cur_snap_.valid()) {
        *out = glm::dvec3(cur_snap_.point);
        return true;
    }
    glm::vec3 ro, rd;
    cursor_ray(&ro, &rd);
    if (!emesh_.empty()) {
        EditMesh::RayHit h;
        if (bvh().raycast(emesh_, ro, rd, &h, &tree_skip_)) {
            *out = glm::dvec3(h.point);
            return true;
        }
    }
    const geom::PlaneFrame f = sketch_active_ ? sketch_frame_ : geom::PlaneFrame{};
    const double denom = glm::dot(glm::dvec3(rd), f.z);
    if (std::fabs(denom) < 1e-9) return false;
    const double t = glm::dot(f.origin - glm::dvec3(ro), f.z) / denom;
    if (t <= 0.0) return false;
    *out = glm::dvec3(ro) + glm::dvec3(rd) * t;
    return true;
}

void App::start_cad_tool(CadTool t) {
    if (transform_active()) return;
    if (!cad_mode_ && !cad_make_exact()) return;
    numbuf_.clear();
    cad_pts_.clear();
    cad_picks_.clear();
    cad_vals_.clear();
    cad_axis_ = 2;
    cad_axis_entity_ = 0;
    cad_hover_curve_ = -1;
    cad_place_ = geom::PlaneFrame{};
    const std::string W = tool_word(t);
    auto begin = [&](const std::string& prompt, int stage = 0) {
        backup_ = emesh_;
        cmd_ = Cmd::Cad;
        cmd_stage_ = stage;
        cad_tool_ = t;
        hint_ = W + ": " + prompt;
        cad_last_command_ = lower(W);
    };
    const std::string U = unit_label();
    switch (t) {
        case CadTool::Fillet:
            if (sel_kind_ != EditMode::Edge || sel_.empty()) {
                hint_ = "FILLET: SELECT EDGES FIRST (TAB TO EDG)";
                return;
            }
            begin("RADIUS " + U + " + ENTER");
            return;
        case CadTool::Shell:
            if (sel_.empty() || (sel_kind_ != EditMode::Face && sel_kind_ != EditMode::Object)) {
                hint_ = "SHELL: SELECT FACES TO OPEN, OR ONE BODY";
                return;
            }
            begin("WALL THICKNESS " + U + " + ENTER");
            return;
        case CadTool::Draft:
            if (sel_kind_ != EditMode::Face || sel_.empty()) {
                hint_ = "DRAFT: SELECT FACES FIRST (TAB TO FACE)";
                return;
            }
            begin("CLICK THE NEUTRAL FLAT FACE (ENTER = XY)");
            return;
        case CadTool::Revolve:
        case CadTool::Sweep:
            if (!sketch_active_ || (sk_.empty() && sketch_loops_.empty())) {
                hint_ = W + ": DRAW THE PROFILE FIRST (Q SKETCH)";
                return;
            }
            if (t == CadTool::Revolve) begin("CLICK A SKETCH LINE AS AXIS, OR X / Y / Z");
            else begin("CLICK THE PATH CURVE");
            return;
        case CadTool::Loft:
            if (sketch_active_) {
                uint32_t id = 0;
                if (!cad_finish_sketch(&id)) return;
                cad_picks_.push_back(cad::CurveRef{id, 0, {}});
            }
            begin("CLICK PROFILE SKETCHES IN ORDER \xC2\xB7 ENTER LOFTS");
            return;
        case CadTool::Curve:
        case CadTool::Polyline:
        case CadTool::ControlCurve:
            begin("CLICK POINTS \xC2\xB7 ENTER FINISHES \xC2\xB7 C CLOSES");
            return;
        case CadTool::Circle3D:
        case CadTool::Helix:
        case CadTool::Box:
        case CadTool::Cylinder:
        case CadTool::Sphere:
        case CadTool::Cone:
        case CadTool::Torus:
            begin(t == CadTool::Box ? "CLICK THE BASE CORNER" : "CLICK THE CENTRE");
            return;
        case CadTool::LoftSrf:
        case CadTool::PlanarSrf:
        case CadTool::Patch:
        case CadTool::EdgeSrf:
            begin("CLICK CURVES \xC2\xB7 ENTER BUILDS");
            return;
        case CadTool::ExtrudeCrv:
        case CadTool::RevolveSrf:
            begin("CLICK A CURVE");
            return;
        case CadTool::Sweep1:
            begin("CLICK THE RAIL CURVE");
            return;
        case CadTool::Thicken:
        case CadTool::OffsetSrf: {
            std::vector<cad::BodyKey> keys = cad_selected_bodies();
            if (keys.size() != 1) {
                hint_ = W + ": SELECT ONE SURFACE (TAB TO OBJ)";
                return;
            }
            begin((t == CadTool::Thicken ? "THICKNESS " : "DISTANCE ") + U + " + ENTER");
            return;
        }
        case CadTool::None:
            return;
    }
}

void App::cad_update_hover() {
    cad_hover_curve_ = -1;
    if (cmd_ != Cmd::Cad) return;
    const bool wants_curve =
        cad_tool_ == CadTool::Sweep || cad_tool_ == CadTool::Loft || cad_tool_ == CadTool::LoftSrf ||
        cad_tool_ == CadTool::PlanarSrf || cad_tool_ == CadTool::Patch || cad_tool_ == CadTool::EdgeSrf ||
        cad_tool_ == CadTool::ExtrudeCrv || cad_tool_ == CadTool::RevolveSrf || cad_tool_ == CadTool::Sweep1;
    if (!wants_curve || ui_.wants_mouse()) return;
    double mx = 0, my = 0;
    cursor_pos(&mx, &my);
    const glm::vec2 c((float)mx, (float)my);
    float best = 10.0f;
    for (int i = 0; i < (int)cad_curves_.size(); ++i) {
        const auto& cv = cad_curves_[(size_t)i];
        // Loft (solid) takes sketches; the surface tools take curves and sketch chains.
        const cad::Feature* f = cad_doc_.feature(cv.feature);
        if (!f) continue;
        const bool is_sketch = std::holds_alternative<cad::SketchF>(f->data);
        if (cad_tool_ == CadTool::Loft && !is_sketch) continue;
        for (size_t k = 0; k + 1 < cv.pts.size(); ++k) {
            glm::vec2 a, b;
            if (!project(last_vp_, last_viewport_, cv.pts[k], &a) ||
                !project(last_vp_, last_viewport_, cv.pts[k + 1], &b))
                continue;
            const float dd = seg_dist(c, a, b);
            if (dd < best) {
                best = dd;
                cad_hover_curve_ = i;
            }
        }
    }
}

void App::cad_click() {
    const std::string W = tool_word(cad_tool_);
    const std::string U = unit_label();
    auto pick_curve = [&]() -> bool {
        if (cad_hover_curve_ < 0 || (size_t)cad_hover_curve_ >= cad_curves_.size()) {
            hint_ = W + ": POINT AT A CURVE OR SKETCH";
            return false;
        }
        const uint32_t f = cad_curves_[(size_t)cad_hover_curve_].feature;
        for (const auto& p : cad_picks_)
            if (p.feature == f) {
                hint_ = W + ": ALREADY PICKED";
                return false;
            }
        cad_picks_.push_back(cad::CurveRef{f, 0, {}});
        return true;
    };
    switch (cad_tool_) {
        case CadTool::Draft: {
            if (cmd_stage_ != 0) return;
            const int face = pick(EditMode::Face);
            cad::FaceRef fr;
            if (face < 0 || !cad_face_ref_of((uint32_t)face, glm::dvec3(emesh_.faces[(size_t)face].center), &fr) ||
                !emesh_.faces[(size_t)face].planar) {
                hint_ = "DRAFT: CLICK A FLAT FACE";
                return;
            }
            cad_picks_.clear();
            cad_picks_.push_back(cad::CurveRef{});
            cad_pts_ = {fr.point, fr.normal};
            cad_vals_.clear();
            // remember the face reference in the place frame slot
            cad_plane_pick_ = cad::PlaneRef{};
            cad_plane_pick_.kind = cad::PlaneKind::Face;
            cad_plane_pick_.face = fr;
            cmd_stage_ = 1;
            hint_ = "DRAFT: ANGLE DEG + ENTER";
            return;
        }
        case CadTool::Revolve: {
            if (cmd_stage_ != 0) return;
            double mx = 0, my = 0;
            cursor_pos(&mx, &my);
            const sketch::Ref r = sk_pick(glm::vec2((float)mx, (float)my));
            const sketch::Entity* e = r.type == sketch::Ref::Type::Entity ? sk_.entity(r.id) : nullptr;
            if (!e || e->kind != sketch::EntityKind::Line) {
                hint_ = "REVOLVE: CLICK A SKETCH LINE, OR PRESS X / Y / Z";
                return;
            }
            cad_axis_entity_ = e->id;
            cmd_stage_ = 1;
            hint_ = "REVOLVE ABOUT L" + std::to_string(e->id) + ": ANGLE DEG + ENTER (ENTER = 360)";
            return;
        }
        case CadTool::Sweep: {
            if (!pick_curve()) return;
            cad::Document d = cad_doc_;
            const uint32_t sid = d.add(cad::Feature{0, "", false, cad_open_sketch()});
            cad::SweepF s;
            s.profile.sketch = sid;
            s.path = cad_picks_.back();
            s.op = sketch_body_ != EditMesh::kNone ? cad::Op::Join : cad::Op::NewBody;
            if (s.op == cad::Op::Join)
                if (cad::BodyKey k = cad_body_of_solid(sketch_body_); k.valid()) s.targets = {k};
            const uint32_t id = d.add(cad::Feature{0, "", false, s});
            if (cad_commit(std::move(d), "SWEPT", id)) {
                reset_transform_state();
                sketch_clear();
            } else {
                cad_picks_.pop_back();
            }
            return;
        }
        case CadTool::Loft:
        case CadTool::LoftSrf:
        case CadTool::PlanarSrf:
        case CadTool::Patch:
        case CadTool::EdgeSrf:
            if (pick_curve())
                hint_ = W + ": " + std::to_string(cad_picks_.size()) + " PICKED \xC2\xB7 CLICK MORE \xC2\xB7 ENTER BUILDS";
            return;
        case CadTool::ExtrudeCrv:
        case CadTool::RevolveSrf:
            if (cmd_stage_ != 0 || !pick_curve()) return;
            cmd_stage_ = 1;
            hint_ = cad_tool_ == CadTool::ExtrudeCrv ? "EXTRUDE CURVE: DISTANCE " + U + " + ENTER (ALONG Z)"
                                                     : "REVOLVE SURFACE: X / Y / Z AXIS, THEN ANGLE + ENTER";
            return;
        case CadTool::Sweep1:
            if (!pick_curve()) return;
            hint_ = cad_picks_.size() == 1 ? "SWEEP1: CLICK PROFILE CURVES \xC2\xB7 ENTER BUILDS"
                                           : "SWEEP1: " + std::to_string(cad_picks_.size() - 1) + " PROFILES \xC2\xB7 ENTER BUILDS";
            return;
        case CadTool::Curve:
        case CadTool::Polyline:
        case CadTool::ControlCurve: {
            glm::dvec3 p;
            if (!cad_place_point(&p)) return;
            if (!cad_pts_.empty() && glm::length(p - cad_pts_.back()) < 1e-9) return;
            cad_pts_.push_back(p);
            hint_ = W + ": " + std::to_string(cad_pts_.size()) + " POINTS \xC2\xB7 ENTER FINISHES \xC2\xB7 C CLOSES \xC2\xB7 BACKSPACE UNDOES";
            return;
        }
        case CadTool::Circle3D:
        case CadTool::Helix:
        case CadTool::Box:
        case CadTool::Cylinder:
        case CadTool::Sphere:
        case CadTool::Cone:
        case CadTool::Torus: {
            if (cmd_stage_ == 1 && cad_size_by_click()) return;
            if (cmd_stage_ != 0) return;
            glm::dvec3 p;
            if (!cad_place_point(&p)) return;
            // On a flat face the tool stands on it; elsewhere on the XY grid.
            cad_place_ = geom::PlaneFrame{};
            const int face = emesh_.empty() ? -1 : pick(EditMode::Face);
            uint32_t b = 0, k = 0;
            cad::FaceInfo info;
            if (face >= 0 && cad_face_of((uint32_t)face, &b, &k) && cad_ev_.model.face_info(b, k, &info) &&
                info.type == cad::SurfaceType::Plane)
                cad_place_ = info.frame;
            cad_place_.origin = p;
            cmd_stage_ = 1;
            cad_vals_.clear();
            const char* first = cad_tool_ == CadTool::Box ? "LENGTH (X)"
                                : cad_tool_ == CadTool::Torus ? "RING DIAMETER"
                                : cad_tool_ == CadTool::Circle3D || cad_tool_ == CadTool::Helix ? "RADIUS"
                                                                                                 : "DIAMETER";
            cad_size_anchor_ = p;
            if (cad_tool_ == CadTool::Box) hint_ = W + ": CLICK THE OPPOSITE CORNER, OR TYPE THE LENGTH";
            else if (cad_tool_ == CadTool::Cylinder || cad_tool_ == CadTool::Sphere)
                hint_ = W + ": CLICK THE RADIUS, OR TYPE THE DIAMETER";
            else hint_ = W + ": " + first + " " + U + " + ENTER";
            return;
        }
        default:
            return;
    }
}

// Where the pointer is along the normal through the base point: the height
// a moving pointer gives a box or a cylinder.
double App::cad_height_at_cursor() const {
    glm::vec3 ro, rd;
    cursor_ray(&ro, &rd);
    // Measured on the vertical through the last clicked point (the opposite
    // corner, the rim), where the hand already is.
    const glm::dvec3 c = cad_size_anchor_, n = glm::normalize(cad_place_.z);
    const glm::dvec3 o(ro), r = glm::normalize(glm::dvec3(rd));
    const glm::dvec3 w0 = c - o;
    const double b = glm::dot(n, r), d = glm::dot(n, w0), e = glm::dot(r, w0);
    const double den = 1.0 - b * b;
    if (den < 1e-9) return 0.0;
    const double h = (b * e - d) / den;
    // The soft grid of the snap ladder, along the normal: a height lands on a
    // round value when the pointer is within a few pixels of it, and is free
    // in between (Alt: always free).
    if (glfwGetKey(window_, GLFW_KEY_LEFT_ALT) == GLFW_PRESS || glfwGetKey(window_, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS)
        return h;
    const SnapContext ctx = snap_context();
    const float pitch = SnapEngine::grid_pitch(ctx, last_vp_, last_viewport_, glm::vec3(c + n * h));
    if (!(pitch > 0.0f)) return h;
    const double round = std::round(h / pitch) * pitch;
    glm::vec2 a, q, step;
    if (project(last_vp_, last_viewport_, glm::vec3(c + n * h), &a) &&
        project(last_vp_, last_viewport_, glm::vec3(c + n * round), &q) &&
        project(last_vp_, last_viewport_, glm::vec3(c + n * (round + pitch)), &step)) {
        const float reach = std::min(ctx.grid_snap_px, 0.34f * glm::length(step - q));
        if (glm::length(a - q) <= reach) return round;
    }
    return h;
}

// After the base point, clicks size a box (the opposite corner, then the
// height), a cylinder (the radius, then the height) and a sphere (its radius),
// so a primitive can be drawn as well as typed. A typed number still wins at
// every step.
bool App::cad_size_by_click() {
    const bool box = cad_tool_ == CadTool::Box, cyl = cad_tool_ == CadTool::Cylinder,
               sph = cad_tool_ == CadTool::Sphere;
    if (!(box || cyl || sph) || !numbuf_.empty()) return false;
    const glm::dvec3 o = cad_place_.origin;
    const glm::dvec3 x = cad_place_.x, y = cad_place_.y, z = cad_place_.z;
    const double tiny = 1e-6 * std::max(1.0, (double)scene_radius_);
    const size_t have = cad_vals_.size();
    auto send = [&](double v) {
        numbuf_ = cad::format_number(v / unit_scale());
        cad_enter();
    };
    if (have == 0) {
        glm::dvec3 p;
        if (!cad_place_point(&p)) return true;
        glm::dvec3 q = p - o;
        q -= z * glm::dot(q, z); // onto the base plane
        if (box) {
            double dx = glm::dot(q, x), dy = glm::dot(q, y);
            if (std::fabs(dx) < tiny || std::fabs(dy) < tiny) return true;
            // The clicked corner may lie on any side: the base point moves to
            // the low corner, so the box covers what was drawn.
            cad_size_anchor_ = o + q;
            if (dx < 0.0) { cad_place_.origin += x * dx; dx = -dx; }
            if (dy < 0.0) { cad_place_.origin += y * dy; dy = -dy; }
            cad_vals_.push_back(dx);
            send(dy);
            return true;
        }
        const double r = glm::length(q);
        if (r < tiny) return true;
        cad_size_anchor_ = o + q;
        send(2.0 * r);
        return true;
    }
    if ((box && have == 2) || (cyl && have == 1)) {
        double h = cad_height_at_cursor();
        if (std::fabs(h) < tiny) return true;
        if (h < 0.0) { cad_place_.origin += z * h; h = -h; }
        send(h);
        return true;
    }
    return false;
}

bool App::cad_key(int key, int mods) {
    if (cmd_ != Cmd::Cad || (mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER))) return false;
    const bool axis_tool = (cad_tool_ == CadTool::Revolve && cmd_stage_ == 0) ||
                           (cad_tool_ == CadTool::RevolveSrf && cmd_stage_ == 1);
    if (axis_tool && (key == GLFW_KEY_X || key == GLFW_KEY_Y || key == GLFW_KEY_Z)) {
        cad_axis_ = key == GLFW_KEY_X ? 0 : key == GLFW_KEY_Y ? 1 : 2;
        cad_axis_entity_ = 0;
        if (cad_tool_ == CadTool::Revolve) cmd_stage_ = 1;
        else cmd_stage_ = 2;
        hint_ = std::string(tool_word(cad_tool_)) + " ABOUT " + (cad_axis_ == 0 ? "X" : cad_axis_ == 1 ? "Y" : "Z") +
                ": ANGLE DEG + ENTER (ENTER = 360)";
        return true;
    }
    const bool curve_tool =
        cad_tool_ == CadTool::Curve || cad_tool_ == CadTool::Polyline || cad_tool_ == CadTool::ControlCurve;
    if (curve_tool && key == GLFW_KEY_C && cad_pts_.size() >= 3) {
        cad_vals_ = {1.0}; // closed
        cad_enter();
        return true;
    }
    if (curve_tool && key == GLFW_KEY_BACKSPACE && numbuf_.empty() && !cad_pts_.empty()) {
        cad_pts_.pop_back();
        hint_ = std::string(tool_word(cad_tool_)) + ": " + std::to_string(cad_pts_.size()) + " POINTS";
        return true;
    }
    return false;
}

void App::cad_enter() {
    const std::string W = tool_word(cad_tool_);
    const std::string U = unit_label();
    cad::Document d = cad_doc_;
    uint32_t id = 0;
    std::string label;
    double v = 0.0;
    auto need = [&](cad::Dim dim, const char* what) -> bool {
        if (numbuf_.empty()) {
            hint_ = W + ": " + what + " + ENTER";
            return false;
        }
        return cad_value(&v, dim); // a bad expression says why in the hint
    };
    auto finish = [&](bool clear_sketch = false) {
        if (!cad_commit(std::move(d), label, id)) return;
        reset_transform_state();
        cad_tool_ = CadTool::None;
        if (clear_sketch) sketch_clear();
    };
    switch (cad_tool_) {
        case CadTool::Fillet: {
            if (!need(cad::Dim::Length, "RADIUS")) return;
            if (!(v > 0.0)) {
                hint_ = "FILLET: RADIUS MUST BE > 0";
                return;
            }
            cad::FilletF f;
            for (uint32_t e : sel_) {
                cad::EdgeRef r;
                if (!cad_edge_ref_of(e, &r)) continue;
                bool dup = false;
                for (const auto& x : f.edges)
                    if (x.body == r.body && x.name == r.name) dup = true;
                if (!dup) f.edges.push_back(r);
            }
            if (f.edges.empty()) {
                hint_ = "FILLET: PICK EDGES BETWEEN TWO FACES";
                return;
            }
            f.radius = cad::Expr(v);
            id = d.add(cad::Feature{0, "", false, f});
            label = "FILLET R" + cad_label(v) + " \xC2\xB7 " + std::to_string(f.edges.size()) + " EDGES";
            finish();
            return;
        }
        case CadTool::Shell: {
            if (!need(cad::Dim::Length, "WALL THICKNESS")) return;
            cad::ShellF s;
            s.thickness = cad::Expr(std::fabs(v));
            if (sel_kind_ == EditMode::Face) {
                for (uint32_t f : sel_) {
                    cad::FaceRef r;
                    if (f < emesh_.faces.size() && cad_face_ref_of(f, glm::dvec3(emesh_.faces[f].center), &r)) {
                        if (s.body.valid() && !(s.body == r.body)) continue;
                        s.body = r.body;
                        s.faces.push_back(r);
                    }
                }
            } else {
                const auto keys = cad_selected_bodies();
                if (!keys.empty()) s.body = keys[0];
            }
            if (!s.body.valid()) {
                hint_ = "SHELL: SELECT FACES OR A BODY";
                return;
            }
            id = d.add(cad::Feature{0, "", false, s});
            label = "SHELL " + cad_label(std::fabs(v));
            finish();
            return;
        }
        case CadTool::Draft: {
            if (cmd_stage_ == 0) { // Enter = XY as the neutral plane
                cad_plane_pick_ = cad::PlaneRef{};
                cmd_stage_ = 1;
                hint_ = "DRAFT (NEUTRAL XY): ANGLE DEG + ENTER";
                return;
            }
            if (!need(cad::Dim::Angle, "ANGLE DEG")) return;
            cad::DraftF f;
            f.neutral = cad_plane_pick_;
            f.angle = cad::Expr(v);
            for (uint32_t k : sel_) {
                cad::FaceRef r;
                if (k < emesh_.faces.size() && cad_face_ref_of(k, glm::dvec3(emesh_.faces[k].center), &r))
                    f.faces.push_back(r);
            }
            id = d.add(cad::Feature{0, "", false, f});
            char buf[64];
            std::snprintf(buf, sizeof buf, "DRAFT %.2f DEG", v);
            label = buf;
            finish();
            return;
        }
        case CadTool::Revolve: {
            if (cmd_stage_ == 0) {
                hint_ = "REVOLVE: CLICK A SKETCH LINE, OR PRESS X / Y / Z";
                return;
            }
            double ang = 360.0;
            if (!numbuf_.empty() && !cad_value(&ang, cad::Dim::Angle)) return;
            const uint32_t sid = d.add(cad::Feature{0, "", false, cad_open_sketch()});
            cad::RevolveF r;
            r.profile.sketch = sid;
            if (cad_axis_entity_) {
                r.axis.kind = cad::AxisKind::SketchLine;
                r.axis.sketch = sid;
                r.axis.entity = cad_axis_entity_;
            } else {
                r.axis.kind = cad_axis_ == 0 ? cad::AxisKind::X : cad_axis_ == 1 ? cad::AxisKind::Y : cad::AxisKind::Z;
            }
            r.angle = cad::Expr(ang);
            r.op = sketch_body_ != EditMesh::kNone ? cad::Op::Join : cad::Op::NewBody;
            if (r.op == cad::Op::Join)
                if (cad::BodyKey k = cad_body_of_solid(sketch_body_); k.valid()) r.targets = {k};
            id = d.add(cad::Feature{0, "", false, r});
            char buf[64];
            std::snprintf(buf, sizeof buf, "REVOLVED %.1f DEG", ang);
            label = buf;
            finish(true);
            return;
        }
        case CadTool::Loft: {
            if (cad_picks_.size() < 2) {
                hint_ = "LOFT: PICK TWO OR MORE SKETCHES";
                return;
            }
            cad::LoftF l;
            for (const auto& p : cad_picks_) l.sections.push_back(cad::ProfileRef{p.feature, {}});
            id = d.add(cad::Feature{0, "", false, l});
            label = "LOFT THROUGH " + std::to_string(l.sections.size()) + " SECTIONS";
            finish();
            return;
        }
        case CadTool::Curve:
        case CadTool::Polyline:
        case CadTool::ControlCurve: {
            const bool closed = !cad_vals_.empty() && cad_vals_[0] == 1.0;
            if (cad_pts_.size() < 2) {
                hint_ = W + ": CLICK AT LEAST TWO POINTS";
                return;
            }
            cad::CurveF c;
            c.kind = cad_tool_ == CadTool::Polyline ? cad::CurveKind::Polyline
                     : cad_tool_ == CadTool::ControlCurve ? cad::CurveKind::ControlPoints
                                                          : cad::CurveKind::Interpolate;
            c.points = cad_pts_;
            c.closed = closed && cad_pts_.size() >= 3;
            id = d.add(cad::Feature{0, "", false, c});
            label = W + " \xC2\xB7 " + std::to_string(c.points.size()) + " POINTS" + (c.closed ? " \xC2\xB7 CLOSED" : "");
            finish();
            return;
        }
        case CadTool::Circle3D:
        case CadTool::Helix: {
            if (cmd_stage_ == 0) return;
            if (!need(cmd_stage_ == 3 ? cad::Dim::Scalar : cad::Dim::Length,
                      cmd_stage_ == 1 ? "RADIUS" : cmd_stage_ == 2 ? "PITCH" : "TURNS"))
                return;
            cad_vals_.push_back(v);
            if (cad_tool_ == CadTool::Helix && cad_vals_.size() < 3) {
                ++cmd_stage_;
                hint_ = cad_vals_.size() == 1 ? "HELIX: PITCH " + U + " + ENTER" : "HELIX: TURNS + ENTER";
                return;
            }
            cad::CurveF c;
            c.kind = cad_tool_ == CadTool::Helix ? cad::CurveKind::Helix : cad::CurveKind::Circle;
            c.frame = cad_place_;
            c.radius = cad::Expr(cad_vals_[0]);
            if (c.kind == cad::CurveKind::Helix) {
                c.pitch = cad::Expr(cad_vals_[1]);
                c.turns = cad::Expr(cad_vals_[2]);
            }
            id = d.add(cad::Feature{0, "", false, c});
            label = W + " R" + cad_label(cad_vals_[0]);
            finish();
            return;
        }
        case CadTool::Box:
        case CadTool::Cylinder:
        case CadTool::Sphere:
        case CadTool::Cone:
        case CadTool::Torus: {
            if (cmd_stage_ == 0) return;
            if (!need(cad::Dim::Length, "SIZE")) return;
            if (!(v > 0.0) && !(cad_tool_ == CadTool::Cone && cad_vals_.size() == 2 && v >= 0.0)) {
                hint_ = W + ": SIZE MUST BE > 0";
                return;
            }
            cad_vals_.push_back(v);
            const size_t want = cad_tool_ == CadTool::Box || cad_tool_ == CadTool::Cone ? 3
                                : cad_tool_ == CadTool::Sphere ? 1
                                                                : 2;
            if (cad_vals_.size() < want) {
                static const char* box_words[] = {"LENGTH (X)", "WIDTH (Y)", "HEIGHT: MOVE UP AND CLICK, OR TYPE IT"};
                static const char* cyl_words[] = {"DIAMETER", "HEIGHT: MOVE UP AND CLICK, OR TYPE IT"};
                static const char* cone_words[] = {"BASE DIAMETER", "HEIGHT", "TOP DIAMETER (0 = POINT)"};
                static const char* tor_words[] = {"RING DIAMETER", "TUBE DIAMETER"};
                const size_t k = cad_vals_.size();
                const char* w = cad_tool_ == CadTool::Box ? box_words[k]
                                : cad_tool_ == CadTool::Cone ? cone_words[k]
                                : cad_tool_ == CadTool::Torus ? tor_words[k]
                                                              : cyl_words[k];
                hint_ = W + ": " + w + (std::strstr(w, "CLICK") ? "" : std::string(" ") + U + " + ENTER");
                return;
            }
            cad::PrimitiveF p;
            p.kind = cad_tool_ == CadTool::Box ? cad::PrimitiveKind::Box
                     : cad_tool_ == CadTool::Cylinder ? cad::PrimitiveKind::Cylinder
                     : cad_tool_ == CadTool::Sphere ? cad::PrimitiveKind::Sphere
                     : cad_tool_ == CadTool::Cone ? cad::PrimitiveKind::Cone
                                                  : cad::PrimitiveKind::Torus;
            p.frame = cad_place_;
            p.a = cad::Expr(cad_vals_[0]);
            if (want > 1) p.b = cad::Expr(cad_vals_[1]);
            if (want > 2) p.c = cad::Expr(cad_vals_[2]);
            if (p.kind == cad::PrimitiveKind::Sphere) p.frame.origin += p.frame.z * (0.5 * cad_vals_[0]);
            if (p.kind == cad::PrimitiveKind::Torus) p.frame.origin += p.frame.z * (0.5 * cad_vals_[1]);
            id = d.add(cad::Feature{0, "", false, p});
            label = std::string("ADDED ") + cad::primitive_word(p.kind);
            finish();
            if (cad_mode_) {
                edit_mode_ = sel_kind_ = EditMode::Object;
                if (int bi = cad_ev_.model.body_index({id, 0}); bi >= 0) sel_.assign(1, (uint32_t)bi);
            }
            return;
        }
        case CadTool::LoftSrf:
        case CadTool::PlanarSrf:
        case CadTool::Patch:
        case CadTool::EdgeSrf: {
            const size_t need_n = cad_tool_ == CadTool::LoftSrf || cad_tool_ == CadTool::EdgeSrf ? 2 : 1;
            if (cad_picks_.size() < need_n) {
                hint_ = W + ": PICK " + std::to_string(need_n) + " OR MORE CURVES";
                return;
            }
            cad::SurfaceF s;
            s.kind = cad_tool_ == CadTool::LoftSrf ? cad::SurfaceKind::Loft
                     : cad_tool_ == CadTool::PlanarSrf ? cad::SurfaceKind::Planar
                     : cad_tool_ == CadTool::Patch ? cad::SurfaceKind::Patch
                                                   : cad::SurfaceKind::EdgeSurface;
            s.curves = cad_picks_;
            id = d.add(cad::Feature{0, "", false, s});
            label = W;
            finish();
            return;
        }
        case CadTool::ExtrudeCrv: {
            if (cmd_stage_ != 1 || !need(cad::Dim::Length, "DISTANCE")) return;
            cad::SurfaceF s;
            s.kind = cad::SurfaceKind::Extrude;
            s.curves = cad_picks_;
            s.direction = {0.0, 0.0, 1.0};
            s.distance = cad::Expr(v);
            id = d.add(cad::Feature{0, "", false, s});
            label = "EXTRUDED CURVE " + cad_label(v);
            finish();
            return;
        }
        case CadTool::RevolveSrf: {
            if (cmd_stage_ == 1) {
                hint_ = "REVOLVE SURFACE: PRESS X / Y / Z FOR THE AXIS";
                return;
            }
            if (cmd_stage_ != 2) return;
            double ang = 360.0;
            if (!numbuf_.empty() && !cad_value(&ang, cad::Dim::Angle)) return;
            cad::SurfaceF s;
            s.kind = cad::SurfaceKind::Revolve;
            s.curves = cad_picks_;
            s.axis.kind = cad_axis_ == 0 ? cad::AxisKind::X : cad_axis_ == 1 ? cad::AxisKind::Y : cad::AxisKind::Z;
            s.angle = cad::Expr(ang);
            id = d.add(cad::Feature{0, "", false, s});
            label = "REVOLVED SURFACE";
            finish();
            return;
        }
        case CadTool::Sweep1: {
            if (cad_picks_.size() < 2) {
                hint_ = "SWEEP1: PICK THE RAIL, THEN PROFILE CURVES";
                return;
            }
            cad::SurfaceF s;
            s.kind = cad::SurfaceKind::Sweep1;
            s.rails = {cad_picks_[0]};
            s.curves.assign(cad_picks_.begin() + 1, cad_picks_.end());
            id = d.add(cad::Feature{0, "", false, s});
            label = "SWEPT SURFACE";
            finish();
            return;
        }
        case CadTool::Thicken:
        case CadTool::OffsetSrf: {
            if (!need(cad::Dim::Length, cad_tool_ == CadTool::Thicken ? "THICKNESS" : "DISTANCE")) return;
            const auto keys = cad_selected_bodies();
            if (keys.size() != 1) {
                hint_ = W + ": SELECT ONE SURFACE";
                return;
            }
            if (cad_tool_ == CadTool::Thicken) {
                cad::ThickenF t;
                t.body = keys[0];
                t.thickness = cad::Expr(v);
                id = d.add(cad::Feature{0, "", false, t});
                label = "THICKENED " + cad_label(v);
            } else {
                cad::SurfaceF s;
                s.kind = cad::SurfaceKind::Offset;
                s.body = keys[0];
                s.distance = cad::Expr(v);
                id = d.add(cad::Feature{0, "", false, s});
                label = "OFFSET " + cad_label(v);
            }
            finish();
            return;
        }
        default:
            return;
    }
}

// --- command line ------------------------------------------------------------------------

bool App::run_command(const std::string& raw) {
    std::string text = trim(raw);
    if (text.empty()) {
        if (cmd_ != Cmd::None) return false;
        if (cad_last_command_.empty()) return false;
        text = cad_last_command_;
    }
    // A value for the running command: an expression that may name parameters.
    if (cmd_ != Cmd::None) {
        double v = 0.0;
        std::string why;
        std::map<std::string, const cad::Parameter*> by;
        for (const cad::Parameter& p : cad_doc_.params) by[p.name] = &p;
        cad::Lookup look = [&](const std::string& n, double* x, cad::Dim* d) {
            auto it = by.find(n);
            if (it == by.end()) return false;
            *x = it->second->value;
            *d = it->second->dim;
            return true;
        };
        // The running command reads a plain number in document units (or
        // degrees); a named length arrives in millimetres and is converted.
        double typed = 0.0;
        if (cad::eval(text, cad::Dim::Scalar, 1.0, look, &typed, &why)) {
        } else if (cad::eval(text, cad::Dim::Length, unit_scale(), look, &v, &why)) {
            typed = v / unit_scale();
        } else if (cad::eval(text, cad::Dim::Angle, 1.0, look, &v, &why)) {
            typed = v;
        } else {
            hint_ = why;
            return false;
        }
        numbuf_ = cad::format_number(typed);
        if (cmd_ == Cmd::Cad) cad_enter();
        else if (is_sketch_cmd(cmd_)) sketch_enter();
        else if (is_geom_cmd(cmd_)) geom_enter();
        else if (is_frame_cmd(cmd_)) frame_enter();
        else apply_numeric();
        return true;
    }
    // "name = expression" defines or retypes a parameter.
    if (const size_t eq = text.find('='); eq != std::string::npos) {
        std::string name = trim(text.substr(0, eq));
        if (lower(name).rfind("param ", 0) == 0) name = trim(name.substr(6));
        const std::string expr = trim(text.substr(eq + 1));
        if (!cad::valid_name(name)) {
            hint_ = "BAD PARAMETER NAME " + upper(name);
            return false;
        }
        if (!cad_mode_ && !cad_make_exact()) return false;
        cad::Document d = cad_doc_;
        bool found = false;
        for (cad::Parameter& p : d.params)
            if (p.name == name) {
                p.expr = expr;
                found = true;
            }
        if (!found) {
            cad::Parameter p;
            p.name = name;
            p.expr = expr;
            // An angle parameter says so with its unit.
            p.dim = lower(expr).find("deg") != std::string::npos ? cad::Dim::Angle : cad::Dim::Length;
            d.params.push_back(p);
        }
        return cad_commit(std::move(d), upper(name) + " = " + expr);
    }
    std::string word = lower(text);
    std::string arg;
    if (const size_t sp = word.find(' '); sp != std::string::npos) {
        arg = trim(text.substr(sp + 1));
        word = word.substr(0, sp);
    }
    if (auto it = aliases().find(word); it != aliases().end()) word = it->second;
    // Unique prefix completes.
    bool known = false;
    for (const Verb& v : verbs())
        if (word == v.name) known = true;
    if (!known) {
        std::vector<std::string> hits;
        for (const Verb& v : verbs())
            if (std::string(v.name).rfind(word, 0) == 0) hits.push_back(v.name);
        if (hits.size() == 1) word = hits[0];
        else {
            hint_ = hits.empty() ? "UNKNOWN COMMAND " + upper(word) : "AMBIGUOUS: " + upper(word);
            return false;
        }
    }
    cad_history_.push_back(text);
    if (word != "undo" && word != "redo") cad_last_command_ = word;
    auto tool = [&](CadTool t) { start_cad_tool(t); };
    auto ensure = [&]() { return cad_mode_ || cad_make_exact(); };
    if (word == "box") tool(CadTool::Box);
    else if (word == "cylinder") tool(CadTool::Cylinder);
    else if (word == "sphere") tool(CadTool::Sphere);
    else if (word == "cone") tool(CadTool::Cone);
    else if (word == "torus") tool(CadTool::Torus);
    else if (word == "sketch") start_command(Cmd::SkPlane);
    else if (word == "line") start_command(Cmd::SkLine);
    else if (word == "rectangle") start_command(Cmd::SkRect);
    else if (word == "circle") start_command(Cmd::SkCircle);
    else if (word == "slot") start_command(Cmd::SkSlot);
    else if (word == "arc") start_command(Cmd::SkArc);
    else if (word == "spline") start_command(Cmd::SkSpline);
    else if (word == "polygon") start_command(Cmd::SkPolygon);
    else if (word == "trim") start_command(Cmd::SkTrim);
    else if (word == "project") start_command(Cmd::SkProject);
    else if (word == "finish") {
        if (cad_mode_) cad_finish_sketch();
    } else if (word == "extrude") start_command(Cmd::Extrude);
    else if (word == "revolve") tool(CadTool::Revolve);
    else if (word == "sweep") tool(CadTool::Sweep);
    else if (word == "loft") tool(CadTool::Loft);
    else if (word == "fillet" && sketch_active_) start_command(Cmd::SkFillet); // a sketch's fillet rounds a corner
    else if (word == "fillet") tool(CadTool::Fillet);
    else if (word == "chamfer") start_command(Cmd::Chamfer);
    else if (word == "shell") tool(CadTool::Shell);
    else if (word == "draft") tool(CadTool::Draft);
    else if (word == "hole") start_command(Cmd::Hole);
    else if (word == "presspull") start_command(Cmd::PushPull);
    else if (word == "deleteface") {
        if (ensure() && sel_kind_ == EditMode::Face) cad_delete_selection();
        else hint_ = "DELETEFACE: SELECT FACES (TAB TO FACE)";
    } else if (word == "union") start_command(Cmd::Union);
    else if (word == "subtract") start_command(Cmd::Subtract);
    else if (word == "intersect") start_command(Cmd::Intersect);
    else if (word == "mirror") start_command(Cmd::Mirror);
    else if (word == "array") start_command(Cmd::LinPattern);
    else if (word == "polar") start_command(Cmd::CircPattern);
    else if (word == "split") start_command(Cmd::Split);
    else if (word == "move") start_command(Cmd::Move);
    else if (word == "copy") start_command(Cmd::Copy);
    else if (word == "rotate") start_command(Cmd::Rotate);
    else if (word == "scale") start_command(Cmd::Scale);
    else if (word == "delete") delete_selection();
    else if (word == "curve") tool(CadTool::Curve);
    else if (word == "controlcurve") tool(CadTool::ControlCurve);
    else if (word == "polyline3d") tool(CadTool::Polyline);
    else if (word == "circle3d") tool(CadTool::Circle3D);
    else if (word == "helix") tool(CadTool::Helix);
    else if (word == "loftsrf") tool(CadTool::LoftSrf);
    else if (word == "planarsrf") tool(CadTool::PlanarSrf);
    else if (word == "patch") tool(CadTool::Patch);
    else if (word == "edgesrf") tool(CadTool::EdgeSrf);
    else if (word == "extrudecrv") tool(CadTool::ExtrudeCrv);
    else if (word == "revolvesrf") tool(CadTool::RevolveSrf);
    else if (word == "sweep1") tool(CadTool::Sweep1);
    else if (word == "thicken") tool(CadTool::Thicken);
    else if (word == "offsetsrf") tool(CadTool::OffsetSrf);
    else if (word == "join" || word == "cap") {
        if (!ensure()) return false;
        const auto keys = cad_selected_bodies();
        if (keys.empty() || (word == "join" && keys.size() < 2)) {
            hint_ = word == "join" ? "JOIN: SELECT TWO OR MORE SURFACES" : "CAP: SELECT A SURFACE";
            return false;
        }
        cad::Document d = cad_doc_;
        uint32_t id = 0;
        if (word == "join") id = d.add(cad::Feature{0, "", false, cad::JoinF{keys}});
        else id = d.add(cad::Feature{0, "", false, cad::CapF{keys}});
        cad_commit(std::move(d), word == "join" ? "JOINED" : "CAPPED", id);
    } else if (word == "param") {
        hint_ = "PARAM: TYPE NAME = EXPRESSION";
    } else if (word == "rollback" || word == "rollforward") {
        if (!cad_mode_) return false;
        cad::Document d = cad_doc_;
        const int at = word == "rollforward" ? (int)d.features.size() : d.index_of(cad_sel_feature_) + 1;
        if (at <= 0) {
            hint_ = "ROLLBACK: SELECT A FEATURE IN THE TIMELINE";
            return false;
        }
        d.marker = (size_t)at;
        cad_commit(std::move(d), word == "rollforward" ? "AT THE END" : "ROLLED BACK");
    } else if (word == "suppress") {
        cad::Document d = cad_doc_;
        cad::Feature* f = d.feature(cad_sel_feature_);
        if (!f) {
            hint_ = "SUPPRESS: SELECT A FEATURE IN THE TIMELINE";
            return false;
        }
        f->suppressed = !f->suppressed;
        cad_commit(std::move(d), upper(f->name) + (f->suppressed ? " SUPPRESSED" : " RESTORED"));
    } else if (word == "exact") {
        cad_make_exact();
    } else if (word == "new") {
        if (transform_active()) cancel_command(true);
        backup_ = emesh_;
        push_undo();
        sketch_clear();
        part_clear();
        alu_clear();
        cad_new();
        emesh_ = EditMesh{};
        current_path_.clear();
        file_name_.clear();
        rebuild_render_data();
        hint_ = "NEW EXACT DOCUMENT \xC2\xB7 Q SKETCHES \xC2\xB7 SPACE FOR COMMANDS";
    } else if (word == "save") {
        if (!arg.empty() && cad_mode_) cad_save(arg, std::filesystem::exists(arg) && arg == cad_path_);
        else save_document(false);
    } else if (word == "exportstep" || word == "exportiges" || word == "exportstl") {
        if (!cad_mode_) {
            hint_ = "EXACT EXPORT NEEDS AN EXACT DOCUMENT";
            return false;
        }
        const char* ext = word == "exportstep" ? ".step" : word == "exportiges" ? ".iges" : ".stl";
        if (arg.empty()) {
            std::string base = cad_path_.empty() ? current_path_ : cad_path_;
            if (base.find('/') == std::string::npos) {
                const char* home = std::getenv("HOME");
                base = std::string(home ? home : ".") + "/untitled";
            } else {
                base = (std::filesystem::path(base).parent_path() / std::filesystem::path(base).stem()).string();
            }
            save_file_dialog(base + ext, 2);
        } else {
            write_mesh_file(arg, false);
        }
    } else if (word == "volume") {
        double vol = 0.0, area = 0.0;
        glm::dvec3 c(0.0);
        int n = 0;
        std::vector<cad::BodyKey> keys = cad_selected_bodies();
        for (const cad::BodyInfo& b : cad_ev_.model.bodies()) {
            if (!keys.empty() && std::find(keys.begin(), keys.end(), b.key) == keys.end()) continue;
            vol += b.volume;
            area += b.area;
            c += b.centroid * b.volume;
            ++n;
        }
        if (!n) {
            hint_ = "VOLUME: NO BODIES";
            return false;
        }
        if (vol > 0) c /= vol;
        const double u = unit_scale();
        char buf[200];
        std::snprintf(buf, sizeof buf, "%d BODIES \xC2\xB7 VOLUME %.3f %s3 \xC2\xB7 AREA %.3f %s2 \xC2\xB7 CENTROID %.2f %.2f %.2f",
                      n, vol / (u * u * u), unit_label(), area / (u * u), unit_label(), c.x / u, c.y / u, c.z / u);
        hint_ = buf;
    } else if (word == "undo") undo();
    else if (word == "redo") redo();
    return true;
}

// --- drawing -------------------------------------------------------------------------------

void App::draw_cad_overlay(ImDrawList* dl) {
    if (!cad_mode_) return;
    using namespace theme;
    // Curves and finished sketches, Rhino-style: thin ink lines; the one
    // under the pointer of a curve-picking tool lights up, picked ones are
    // the selection.
    for (int i = 0; i < (int)cad_curves_.size(); ++i) {
        const auto& cv = cad_curves_[(size_t)i];
        const cad::Feature* f = cad_doc_.feature(cv.feature);
        const bool is_sketch = f && std::holds_alternative<cad::SketchF>(f->data);
        if (sketch_active_ && cad_sk_edit_ == cv.feature) continue; // drawn live by the sketch editor
        bool picked = false;
        for (const auto& p : cad_picks_)
            if (cmd_ == Cmd::Cad && p.feature == cv.feature) picked = true;
        ImU32 col = is_sketch ? u32a(INK, 0.38f) : u32a(INK, 0.9f);
        float w = is_sketch ? 1.0f : 1.6f;
        if (i == cad_hover_curve_) {
            col = u32(INK);
            w = 2.6f;
        }
        if (picked || (cad_sel_feature_ && cad_sel_feature_ == cv.feature)) {
            col = u32(ORANGE);
            w = 2.2f;
        }
        glm::vec2 prev;
        bool have = false;
        for (const glm::vec3& p : cv.pts) {
            glm::vec2 s;
            const bool ok = project(last_vp_, last_viewport_, p, &s);
            if (ok && have) dl->AddLine(ImVec2(prev.x, prev.y), ImVec2(s.x, s.y), col, w);
            prev = s;
            have = ok;
        }
    }
    // Points of a curve being drawn, and the rubber band to the pointer.
    if (cmd_ == Cmd::Cad && !cad_pts_.empty() &&
        (cad_tool_ == CadTool::Curve || cad_tool_ == CadTool::Polyline || cad_tool_ == CadTool::ControlCurve)) {
        glm::vec2 prev;
        bool have = false;
        for (const glm::dvec3& p : cad_pts_) {
            glm::vec2 s;
            if (!project(last_vp_, last_viewport_, glm::vec3(p), &s)) continue;
            // Ink, not orange: these points are being placed, not selected.
            dl->AddCircleFilled(ImVec2(s.x, s.y), 3.5f, u32(INK));
            if (have) dl->AddLine(ImVec2(prev.x, prev.y), ImVec2(s.x, s.y), u32a(INK, 0.8f), 1.4f);
            prev = s;
            have = true;
        }
        glm::dvec3 q;
        glm::vec2 s;
        if (have && cad_place_point(&q) && project(last_vp_, last_viewport_, glm::vec3(q), &s))
            dl->AddLine(ImVec2(prev.x, prev.y), ImVec2(s.x, s.y), u32a(INK, 0.5f), 1.0f);
    }
    // The primitive being sized by the pointer: its base, then its height.
    if (cmd_ == Cmd::Cad && cmd_stage_ == 1 && numbuf_.empty() &&
        (cad_tool_ == CadTool::Box || cad_tool_ == CadTool::Cylinder || cad_tool_ == CadTool::Sphere)) {
        const glm::dvec3 o = cad_place_.origin, x = cad_place_.x, y = cad_place_.y, z = cad_place_.z;
        const ImU32 rub = u32a(INK, 0.6f);
        auto seg = [&](const glm::dvec3& a, const glm::dvec3& b) {
            glm::vec2 pa, pb;
            if (project(last_vp_, last_viewport_, glm::vec3(a), &pa) &&
                project(last_vp_, last_viewport_, glm::vec3(b), &pb))
                dl->AddLine(ImVec2(pa.x, pa.y), ImVec2(pb.x, pb.y), rub, 1.4f);
        };
        auto ring = [&](const glm::dvec3& c, double r) {
            glm::dvec3 prev = c + x * r;
            for (int i = 1; i <= 48; ++i) {
                const double a = 2.0 * 3.14159265358979 * i / 48.0;
                const glm::dvec3 q = c + (x * std::cos(a) + y * std::sin(a)) * r;
                seg(prev, q);
                prev = q;
            }
        };
        const size_t have = cad_vals_.size();
        glm::dvec3 p;
        if (have == 0 && cad_place_point(&p)) {
            glm::dvec3 q = p - o;
            q -= z * glm::dot(q, z);
            if (cad_tool_ == CadTool::Box) {
                const glm::dvec3 a = o + x * glm::dot(q, x), b = o + q, c = o + y * glm::dot(q, y);
                seg(o, a); seg(a, b); seg(b, c); seg(c, o);
            } else {
                ring(o, glm::length(q));
            }
        } else if (cad_tool_ == CadTool::Box && have == 2) {
            const double h = cad_height_at_cursor();
            const glm::dvec3 a = o + x * cad_vals_[0], c = o + y * cad_vals_[1], b = a + y * cad_vals_[1];
            const glm::dvec3 up = z * h;
            const glm::dvec3 base[4] = {o, a, b, c};
            for (int i = 0; i < 4; ++i) {
                seg(base[i], base[(i + 1) % 4]);
                seg(base[i] + up, base[(i + 1) % 4] + up);
                seg(base[i], base[i] + up);
            }
        } else if (cad_tool_ == CadTool::Cylinder && have == 1) {
            const double h = cad_height_at_cursor(), r = 0.5 * cad_vals_[0];
            ring(o, r);
            ring(o + z * h, r);
            seg(o + x * r, o + x * r + z * h);
            seg(o - x * r, o - x * r + z * h);
        }
    }
    // A primitive's base point.
    if (cmd_ == Cmd::Cad && cmd_stage_ >= 1 &&
        (cad_tool_ == CadTool::Box || cad_tool_ == CadTool::Cylinder || cad_tool_ == CadTool::Sphere ||
         cad_tool_ == CadTool::Cone || cad_tool_ == CadTool::Torus || cad_tool_ == CadTool::Circle3D ||
         cad_tool_ == CadTool::Helix)) {
        glm::vec2 s;
        if (project(last_vp_, last_viewport_, glm::vec3(cad_place_.origin), &s))
            dl->AddCircle(ImVec2(s.x, s.y), 5.0f, u32(INK), 0, 1.6f);
    }
}

void App::draw_cad_ui() {
    using namespace theme;
    const ImGuiIO& io = ImGui::GetIO();
    ImFont* mono = ui_.mono();
    // One bar docked along the bottom of the viewport: the timeline, then the
    // command line (Space) or the prompt. Nothing of it floats over the model.
    const float x0 = ui_.sidebar_width();
    const float bar_w = std::max(1.0f, io.DisplaySize.x - x0);
    const float bar_y = io.DisplaySize.y - kBottomBar;
    ImGui::SetNextWindowPos(ImVec2(x0, bar_y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(bar_w, kBottomBar), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(3.0f, 2.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##timeline", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoFocusOnAppearing |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x0, bar_y + 0.5f), ImVec2(x0 + bar_w, bar_y + 0.5f), u32(HAIRLINE), 1.0f);
    uint32_t open_menu = 0;
    if (cad_mode_) {
        using icons::Icon;
        auto step_button = [&](Icon icon, const char* target, const char* tip) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::PushID(target);
            const bool c = ImGui::InvisibleButton("##step", ImVec2(22.0f, 22.0f));
            const bool hov = ImGui::IsItemHovered();
            ImGui::PopID();
            ImDrawList* sdl = ImGui::GetWindowDrawList();
            if (hov) sdl->AddRectFilled(p, ImVec2(p.x + 22.0f, p.y + 22.0f), u32(BG_RAISED), 4.0f);
            icons::draw(sdl, icon, ImVec2(p.x + 11.0f, p.y + 11.0f), 11.0f, u32(hov ? INK : MUTE));
            if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tip);
            ui_target(target);
            return c;
        };
        const size_t n = cad_doc_.features.size();
        const size_t marker = std::min(cad_doc_.marker, n);
        auto set_marker = [&](size_t m) {
            if (transform_active() || sketch_active_) {
                hint_ = "FINISH THE SKETCH OR COMMAND BEFORE MOVING THE MARKER";
                return;
            }
            cad::Document d = cad_doc_;
            d.marker = std::min(m, n);
            cad_commit(std::move(d), d.marker >= n ? "AT THE END" : "ROLLED BACK TO " + std::to_string(d.marker));
        };
        if (step_button(Icon::First, "cad:start", "Roll back to the start") && marker != 0) set_marker(0);
        ImGui::SameLine();
        if (step_button(Icon::Prev, "cad:back", "One step back") && marker > 0) set_marker(marker - 1);
        ImGui::SameLine();
        if (step_button(Icon::Next, "cad:fwd", "One step forward") && marker < n) set_marker(marker + 1);
        ImGui::SameLine();
        if (step_button(Icon::Last, "cad:end", "To the end") && marker < n) set_marker(n);
        ImGui::SameLine();
        ImGui::Dummy(ImVec2(8.0f, 0.0f));
        ImGui::SameLine();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float marker_x = ImGui::GetCursorScreenPos().x - 2.0f;
        const float chip_h = 22.0f, chip_w = 26.0f;
        uint32_t open_menu = 0;
        for (size_t i = 0; i < n; ++i) {
            const cad::Feature& f = cad_doc_.features[i];
            const cad::FeatureResult* r = i < cad_ev_.results.size() ? &cad_ev_.results[i] : nullptr;
            const bool failed = r && r->state == cad::FeatureState::Failed;
            const bool rolled = i >= marker;
            const bool selected = f.id == cad_sel_feature_;
            C ink = rolled || f.suppressed ? FAINT : rgb(0xb8, 0xb8, 0xb8);
            if (failed) ink = RED;
            if (selected) ink = ORANGE;
            if (i == marker) {
                marker_x = ImGui::GetCursorScreenPos().x - 2.0f;
                ImGui::Dummy(ImVec2(6.0f, chip_h));
                ImGui::SameLine();
            }
            const ImVec2 cp = ImGui::GetCursorScreenPos();
            ImGui::PushID((int)f.id);
            const bool clicked = ImGui::InvisibleButton("##chip", ImVec2(chip_w, chip_h));
            const bool hov = ImGui::IsItemHovered();
            ImGui::PopID();
            if (selected || hov)
                dl->AddRectFilled(cp, ImVec2(cp.x + chip_w, cp.y + chip_h), u32(selected ? BG_HOVER : BG_RAISED), 4.0f);
            icons::draw(dl, chip_icon(f.data), ImVec2(cp.x + chip_w * 0.5f, cp.y + chip_h * 0.5f), 15.0f,
                        u32(hov && !selected && !failed ? INK : ink));
            if (clicked) {
                cad_sel_feature_ = f.id;
                cad_edit_feature_ = std::holds_alternative<cad::SketchF>(f.data) ? 0 : f.id;
                // Light up what it made or changed.
                if (r && !r->bodies.empty()) {
                    edit_mode_ = sel_kind_ = EditMode::Object;
                    sel_.clear();
                    for (const cad::BodyKey& k : r->bodies)
                        if (int bi = cad_ev_.model.body_index(k); bi >= 0) sel_.push_back((uint32_t)bi);
                }
            }
            ui_target("cad:chip:" + f.name);
            if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                if (std::holds_alternative<cad::SketchF>(f.data)) cad_edit_sketch(f.id);
                else cad_edit_feature_ = f.id;
            }
            if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                ImGui::BeginTooltip();
                ImGui::TextColored(lin(INK), "%s", f.name.c_str());
                if (r && r->state != cad::FeatureState::Ok) {
                    const char* st = r->state == cad::FeatureState::Failed ? "failed"
                                     : r->state == cad::FeatureState::Suppressed ? "suppressed"
                                                                                  : "rolled back";
                    ImGui::SameLine();
                    ImGui::TextColored(lin(failed ? RED : MUTE), "%s", st);
                    if (!r->message.empty()) ImGui::TextColored(lin(RED), "%s", r->message.c_str());
                }
                ImGui::EndTooltip();
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) open_menu = f.id;
            if (failed)
                dl->AddLine(ImVec2(cp.x + 4, cp.y + chip_h - 2), ImVec2(cp.x + chip_w - 4, cp.y + chip_h - 2), u32(RED), 2.0f);
            if (f.suppressed)
                dl->AddLine(ImVec2(cp.x + 4, cp.y + chip_h * 0.5f), ImVec2(cp.x + chip_w - 4, cp.y + chip_h * 0.5f),
                            u32(MUTE), 1.0f);
            ImGui::SameLine();
        }
        if (marker >= n) {
            marker_x = ImGui::GetCursorScreenPos().x - 2.0f;
            ImGui::Dummy(ImVec2(6.0f, chip_h));
            ImGui::SameLine();
        }
        {
            const float y0 = ImGui::GetItemRectMin().y - 2.0f;
            dl->AddRectFilled(ImVec2(marker_x, y0), ImVec2(marker_x + 2.0f, y0 + chip_h + 4.0f), u32(INK));
        }
        ImGui::SameLine(0.0f, 18.0f);
    }

    // --- the command line (Rhino), summoned by Space, or the prompt --------------------
    {
        const float room = ImGui::GetContentRegionAvail().x;
        if (cad_line_focus_ || cad_line_open_) {
            if (cad_line_focus_) {
                ImGui::SetKeyboardFocusHere();
                cad_line_focus_ = false;
                cad_line_open_ = true;
                cad_line_open_frame_ = ImGui::GetFrameCount();
            }
            ImGui::PushFont(mono);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, lin(BG_CANVAS));
            ImGui::SetNextItemWidth(std::min(380.0f, room));
            const bool entered = ImGui::InputTextWithHint(
                "##cmd", cmd_ != Cmd::None ? "value or expression" : "command", cad_line_.data(), cad_line_.size(),
                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            ImGui::PopStyleColor();
            const bool active = ImGui::IsItemActive();
            const ImVec2 field = ImGui::GetItemRectMin();
            ui_target("cad:line");
            ImGui::PopFont();
        // Completions: what the typed letters could be, best first.
        const std::string typed = lower(trim(cad_line_.data()));
        std::vector<const Verb*> hits;
        if (active && !typed.empty() && cmd_ == Cmd::None && typed.find('=') == std::string::npos) {
            for (const Verb& v : verbs())
                if (std::string(v.name).rfind(typed, 0) == 0) hits.push_back(&v);
            for (const Verb& v : verbs())
                if (std::string(v.name).find(typed) != std::string::npos &&
                    std::string(v.name).rfind(typed, 0) != 0)
                    hits.push_back(&v);
            for (const auto& [a, target] : aliases())
                if (a.rfind(typed, 0) == 0)
                    for (const Verb& v : verbs())
                        if (target == v.name && std::find(hits.begin(), hits.end(), &v) == hits.end())
                            hits.push_back(&v);
            if (hits.size() > 8) hits.resize(8);
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) cad_line_pick_ = std::min(cad_line_pick_ + 1, (int)hits.size() - 1);
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) cad_line_pick_ = std::max(cad_line_pick_ - 1, 0);
        } else {
            cad_line_pick_ = 0;
        }
        if (cad_line_pick_ >= (int)hits.size()) cad_line_pick_ = 0;
        if (entered) {
            std::string text = cad_line_.data();
            if (!hits.empty() && cad_line_pick_ < (int)hits.size() && cmd_ == Cmd::None &&
                std::string(hits[(size_t)cad_line_pick_]->name).rfind(lower(trim(text)), 0) == 0)
                text = hits[(size_t)cad_line_pick_]->name;
            cad_line_[0] = '\0';
            run_command(text);
            cad_line_open_ = false;
            ImGui::SetWindowFocus(nullptr);
        } else if (!active && cad_line_open_ && ImGui::GetFrameCount() > cad_line_open_frame_ + 2) {
            cad_line_open_ = false; // clicked away: the line puts itself away
        }
        if (active && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            cad_line_[0] = '\0';
            cad_line_open_ = false;
            ImGui::SetWindowFocus(nullptr);
        }
            // The completions open upwards, out of the bar.
            if (!hits.empty()) {
                const float rows = (float)hits.size() * ImGui::GetTextLineHeightWithSpacing() + 12.0f;
                ImGui::SetNextWindowPos(ImVec2(field.x - 2.0f, bar_y - rows - 4.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(std::min(480.0f, room), rows), ImGuiCond_Always);
                ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 6.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
                ImGui::Begin("##cadhits", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                 ImGuiWindowFlags_NoNav);
                for (size_t i = 0; i < hits.size(); ++i) {
                    const bool pick = (int)i == cad_line_pick_;
                    ImGui::PushFont(mono);
                    ImGui::TextColored(lin(pick ? INK : MUTE), "%-13s", hits[i]->name);
                    ImGui::PopFont();
                    if (pick) {
                        ImGui::SameLine();
                        ImGui::TextColored(lin(MUTE), "%s", hits[i]->help);
                    }
                }
                ImGui::End();
                ImGui::PopStyleVar(2);
                ImGui::PopStyleColor();
            }
        } else {
            std::string text;
            float alpha = 1.0f;
            bool running = false;
            if (prompt_line(&text, &alpha, &running)) {
                ImGui::AlignTextToFramePadding();
                while (text.size() > 8 && ImGui::CalcTextSize(text.c_str()).x > room) text.pop_back();
                ImGui::TextColored(lin_a(running ? INK : MUTE, alpha), "%s", text.c_str());
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();

    if (open_menu) {
        ImGui::OpenPopup("##chipmenu");
        cad_sel_feature_ = open_menu;
    }
    ImGui::PushStyleColor(ImGuiCol_PopupBg, lin(BG_PANEL));
    if (ImGui::BeginPopup("##chipmenu")) {
        cad::Feature* f = cad_doc_.feature(cad_sel_feature_);
        if (f) {
            ImGui::TextColored(lin(MUTE), "%s", upper(f->name).c_str());
            if (std::holds_alternative<cad::SketchF>(f->data) && ImGui::MenuItem("EDIT SKETCH"))
                cad_edit_sketch(f->id);
            if (!std::holds_alternative<cad::SketchF>(f->data) && ImGui::MenuItem("EDIT FEATURE"))
                cad_edit_feature_ = f->id;
            if (ImGui::MenuItem(f->suppressed ? "RESTORE" : "SUPPRESS")) run_command("suppress");
            if (ImGui::MenuItem("ROLL BACK HERE")) run_command("rollback");
            if (ImGui::MenuItem("DELETE FEATURE")) {
                cad::Document d = cad_doc_;
                std::string why;
                const std::string name = f->name;
                if (d.remove(f->id, &why)) {
                    cad_sel_feature_ = 0;
                    cad_edit_feature_ = 0;
                    cad_commit(std::move(d), upper(name) + " DELETED");
                } else {
                    hint_ = "CANNOT DELETE: " + upper(why);
                }
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor();
}

void App::draw_cad_editor() {
    using namespace theme;
    if (!cad_mode_ || !cad_edit_feature_ || sketch_active_) return;
    const cad::Feature* fp = cad_doc_.feature(cad_edit_feature_);
    if (!fp) {
        cad_edit_feature_ = 0;
        return;
    }
    // Drawn inside the sidebar (SidebarState::feature_panel), under the tools.
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleColor(ImGuiCol_FrameBg, lin(BG_CANVAS));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 4.0f));
    ImFont* mono = ui_.mono();
    const int idx = cad_doc_.index_of(fp->id);
    const cad::FeatureResult* r = idx >= 0 && (size_t)idx < cad_ev_.results.size() ? &cad_ev_.results[(size_t)idx] : nullptr;
    ImGui::TextColored(lin(INK), "%s", upper(fp->name).c_str());
    ImGui::SameLine();
    ImGui::TextColored(lin(MUTE), "%s", cad::kind_word(fp->data));
    ImGui::SameLine(std::max(0.0f, width - 18.0f));
    if (ImGui::SmallButton("x##closeedit")) cad_edit_feature_ = 0;
    if (r && r->state == cad::FeatureState::Failed) ImGui::TextColored(lin(RED), "%s", r->message.c_str());
    else if (r) ImGui::TextColored(lin(MUTE), "%s \xC2\xB7 %.1f MS", r->state == cad::FeatureState::Ok ? "BUILT" : "NOT BUILT", r->ms);
    ImGui::Separator();

    // Typed fields: every number of the feature, as text that may name parameters.
    struct Field {
        std::string label;
        cad::Dim dim;
        std::string shown;
        double value;
        bool expr;
    };
    std::vector<Field> fields;
    cad::for_each_expr(fp->data, [&](const cad::Expr& e, cad::Dim dim, const char* label) {
        Field fl{label, dim, {}, e.value, !e.text.empty() && !e.literal()};
        const double shown = dim == cad::Dim::Length ? e.value / unit_scale() : e.value;
        fl.shown = fl.expr ? e.text : cad::format_number(shown);
        fields.push_back(fl);
    });
    // Only the fields that matter for this feature's settings.
    auto relevant = [&](const std::string& label) {
        if (const auto* x = std::get_if<cad::ExtrudeF>(&fp->data)) {
            if (label == "distance 2") return x->extent == cad::Extent::TwoSides;
            if (label == "distance") return x->extent != cad::Extent::Through;
        }
        if (const auto* h = std::get_if<cad::HoleF>(&fp->data)) {
            if (label == "depth") return !h->through;
            if (label.rfind("head", 0) == 0) return h->head != cad::HoleHead::Simple;
        }
        if (const auto* p = std::get_if<cad::PatternF>(&fp->data)) {
            if (label == "spacing") return p->kind == cad::PatternKind::Linear;
            if (label == "angle") return p->kind == cad::PatternKind::Circular;
        }
        if (label == "offset" || label == "plane offset") return false;
        return true;
    };
    for (size_t i = 0; i < fields.size(); ++i) {
        const Field& fl = fields[i];
        if (!relevant(fl.label)) continue;
        ImGui::TextColored(lin(MUTE), "%-14s", upper(fl.label).c_str());
        ImGui::SameLine(118.0f);
        const std::string key = std::to_string(fp->id) + ":" + fl.label;
        if (cad_field_key_ != key) {
            // a cell shows the current text until it is clicked
        }
        char buf[128];
        std::snprintf(buf, sizeof buf, "%s", cad_field_key_ == key ? cad_field_.data() : fl.shown.c_str());
        ImGui::PushFont(mono);
        ImGui::SetNextItemWidth(110.0f);
        const bool enter = ImGui::InputText(("##f" + key).c_str(), buf, sizeof buf,
                                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ui_target("cad:field:" + fl.label);
        if (ImGui::IsItemActive()) {
            if (cad_field_key_ != key) cad_field_key_ = key;
            std::snprintf(cad_field_.data(), cad_field_.size(), "%s", buf);
        } else if (cad_field_key_ == key && !enter) {
            cad_field_key_.clear();
        }
        ImGui::PopFont();
        ImGui::SameLine();
        if (fl.dim == cad::Dim::Length) ImGui::TextColored(lin(MUTE), "%s", unit_label());
        else if (fl.dim == cad::Dim::Angle) ImGui::TextColored(lin(MUTE), "DEG");
        if (fl.expr) {
            ImGui::SameLine();
            ImGui::TextColored(lin(MUTE), "= %s", cad::format_number(fl.dim == cad::Dim::Length ? fl.value / unit_scale() : fl.value).c_str());
        }
        if (enter) {
            cad_field_key_.clear();
            const std::string text = trim(buf);
            cad::Document d = cad_doc_;
            cad::Feature* f = d.feature(fp->id);
            bool changed = false;
            cad::for_each_expr(f->data, [&](cad::Expr& e, cad::Dim dim, const char* label) {
                if (label != fl.label) return;
                char* tail = nullptr;
                const double plain = std::strtod(text.c_str(), &tail);
                if (tail && tail != text.c_str() && *tail == 0) {
                    e.text.clear();
                    e.value = dim == cad::Dim::Length ? plain * unit_scale() : plain;
                } else {
                    e.text = text;
                }
                (void)dim;
                changed = true;
            });
            if (changed) cad_commit(std::move(d), upper(fp->name) + " " + upper(fl.label) + " " + text);
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            return;
        }
    }

    // Choices: one row of words per setting, the current one lit.
    auto choice = [&](const char* label, const std::vector<const char*>& words, int current,
                      const std::function<void(cad::Feature&, int)>& set) {
        ImGui::TextColored(lin(MUTE), "%-14s", label);
        ImGui::SameLine(118.0f);
        for (size_t k = 0; k < words.size(); ++k) {
            if (k) ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, lin((int)k == current ? BG_HOVER : BG_RAISED));
            ImGui::PushStyleColor(ImGuiCol_Text, lin((int)k == current ? INK : MUTE));
            const bool c = ImGui::SmallButton((std::string(words[k]) + "##" + label).c_str());
            ui_target(std::string("cad:choice:") + words[k]);
            ImGui::PopStyleColor(2);
            if (c && (int)k != current) {
                cad::Document d = cad_doc_;
                set(*d.feature(fp->id), (int)k);
                cad_commit(std::move(d), upper(fp->name) + " " + words[k]);
                return true;
            }
        }
        return false;
    };
    bool done = false;
    auto op_choice = [&](cad::Op op, auto setter) {
        return choice("OPERATION", {"NEW", "JOIN", "CUT", "INTER"}, (int)op,
                      [&](cad::Feature& f, int k) { setter(f, (cad::Op)k); });
    };
    if (const auto* x = std::get_if<cad::ExtrudeF>(&fp->data)) {
        done = choice("EXTENT", {"DIST", "SYM", "TWO", "THRU"}, (int)x->extent,
                      [](cad::Feature& f, int k) { std::get<cad::ExtrudeF>(f.data).extent = (cad::Extent)k; });
        if (!done) done = op_choice(x->op, [](cad::Feature& f, cad::Op o) { std::get<cad::ExtrudeF>(f.data).op = o; });
    } else if (const auto* rv = std::get_if<cad::RevolveF>(&fp->data)) {
        done = op_choice(rv->op, [](cad::Feature& f, cad::Op o) { std::get<cad::RevolveF>(f.data).op = o; });
        if (!done)
            done = choice("SYMMETRIC", {"NO", "YES"}, rv->symmetric ? 1 : 0,
                          [](cad::Feature& f, int k) { std::get<cad::RevolveF>(f.data).symmetric = k == 1; });
    } else if (const auto* lo = std::get_if<cad::LoftF>(&fp->data)) {
        done = choice("SIDES", {"SMOOTH", "RULED"}, lo->ruled ? 1 : 0,
                      [](cad::Feature& f, int k) { std::get<cad::LoftF>(f.data).ruled = k == 1; });
        if (!done) done = op_choice(lo->op, [](cad::Feature& f, cad::Op o) { std::get<cad::LoftF>(f.data).op = o; });
    } else if (const auto* sw = std::get_if<cad::SweepF>(&fp->data)) {
        done = op_choice(sw->op, [](cad::Feature& f, cad::Op o) { std::get<cad::SweepF>(f.data).op = o; });
    } else if (const auto* h = std::get_if<cad::HoleF>(&fp->data)) {
        done = choice("DEPTH", {"BLIND", "THROUGH"}, h->through ? 1 : 0,
                      [](cad::Feature& f, int k) { std::get<cad::HoleF>(f.data).through = k == 1; });
        if (!done)
            done = choice("HEAD", {"SIMPLE", "CBORE", "CSINK"}, (int)h->head,
                          [](cad::Feature& f, int k) { std::get<cad::HoleF>(f.data).head = (cad::HoleHead)k; });
    } else if (const auto* sh = std::get_if<cad::ShellF>(&fp->data)) {
        done = choice("DIRECTION", {"INSIDE", "OUTSIDE"}, sh->outward ? 1 : 0,
                      [](cad::Feature& f, int k) { std::get<cad::ShellF>(f.data).outward = k == 1; });
    } else if (const auto* pa = std::get_if<cad::PatternF>(&fp->data)) {
        done = choice("RESULT", {"BODIES", "JOINED"}, pa->join ? 1 : 0,
                      [](cad::Feature& f, int k) { std::get<cad::PatternF>(f.data).join = k == 1; });
    } else if (const auto* mi = std::get_if<cad::MirrorF>(&fp->data)) {
        done = choice("RESULT", {"BODIES", "JOINED"}, mi->join ? 1 : 0,
                      [](cad::Feature& f, int k) { std::get<cad::MirrorF>(f.data).join = k == 1; });
    } else if (const auto* cb = std::get_if<cad::CombineF>(&fp->data)) {
        done = choice("OPERATION", {"JOIN", "CUT", "INTER"}, std::max(0, (int)cb->op - 1),
                      [](cad::Feature& f, int k) { std::get<cad::CombineF>(f.data).op = (cad::Op)(k + 1); });
        if (!done)
            done = choice("TOOLS", {"CONSUME", "KEEP"}, cb->keep_tools ? 1 : 0,
                          [](cad::Feature& f, int k) { std::get<cad::CombineF>(f.data).keep_tools = k == 1; });
    } else if (const auto* pr = std::get_if<cad::PrimitiveF>(&fp->data)) {
        done = op_choice(pr->op, [](cad::Feature& f, cad::Op o) { std::get<cad::PrimitiveF>(f.data).op = o; });
    } else if (const auto* fi = std::get_if<cad::FilletF>(&fp->data)) {
        ImGui::TextColored(lin(MUTE), "%zu EDGES", fi->edges.size());
    } else if (const auto* ch = std::get_if<cad::ChamferF>(&fp->data)) {
        ImGui::TextColored(lin(MUTE), "%zu EDGES", ch->edges.size());
    }
    if (done) {
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        return;
    }
    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Button, lin(BG_RAISED));
    if (ImGui::SmallButton(fp->suppressed ? "RESTORE" : "SUPPRESS")) {
        cad_sel_feature_ = fp->id;
        run_command("suppress");
    }
    ui_target("cad:suppress");
    ImGui::SameLine();
    if (ImGui::SmallButton("ROLL BACK HERE")) {
        cad_sel_feature_ = fp->id;
        run_command("rollback");
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("DELETE")) {
        cad::Document d = cad_doc_;
        std::string why;
        const std::string name = fp->name;
        if (d.remove(fp->id, &why)) {
            cad_edit_feature_ = cad_sel_feature_ = 0;
            cad_commit(std::move(d), upper(name) + " DELETED");
        } else {
            hint_ = "CANNOT DELETE: " + upper(why);
        }
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void App::draw_cad_browser() {
    using namespace theme;
    using icons::Icon;
    ImFont* mono = ui_.mono();
    const auto& bodies = cad_ev_.model.bodies();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float row_h = ImGui::GetTextLineHeight();
    // A glyph in the gutter of the row about to be drawn.
    auto gutter = [&](Icon icon, C col) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        icons::draw(dl, icon, ImVec2(p.x + 7.0f, p.y + row_h * 0.5f + 1.0f), 12.0f, u32(col));
        ImGui::SetCursorScreenPos(ImVec2(p.x + 20.0f, p.y));
    };
    auto section = [&](const char* word) {
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::TextColored(lin(MUTE), "%s", word);
    };
    ImGui::TextColored(lin(INK), "%s", cad_doc_.name.empty() ? "Untitled" : cad_doc_.name.c_str());

    // Parameters: name = expression, value. A typed row adds or retypes one.
    if (!cad_doc_.params.empty() || cad_params_open_) {
        section("Parameters");
        for (const cad::Parameter& p : cad_doc_.params) {
            ImGui::PushFont(mono);
            gutter(Icon::Parameter, MUTE);
            ImGui::TextColored(lin(INK), "%s", p.name.c_str());
            ImGui::SameLine();
            const double shown = p.dim == cad::Dim::Length ? p.value / unit_scale() : p.value;
            ImGui::TextColored(lin(MUTE), "%s", cad::format_number(shown).c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s = %s", p.name.c_str(), p.expr.c_str());
            ImGui::PopFont();
        }
    }
    {
        ImGui::PushFont(mono);
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, lin(BG_PANEL));
        if (ImGui::InputTextWithHint("##paramrow", "+ parameter  (name = value)", cad_param_row_.data(),
                                     cad_param_row_.size(), ImGuiInputTextFlags_EnterReturnsTrue)) {
            const std::string row = cad_param_row_.data();
            if (row.find('=') != std::string::npos && run_command(row)) cad_param_row_[0] = '\0';
        }
        ImGui::PopStyleColor();
        cad_params_open_ = ImGui::IsItemActive();
        ui_target("cad:param-row");
        ImGui::PopFont();
    }
    // Bodies: the eye hides, a click selects; the volume is the tooltip.
    if (!bodies.empty()) section("Bodies");
    for (uint32_t i = 0; i < (uint32_t)bodies.size(); ++i) {
        const cad::BodyInfo& b = bodies[i];
        const bool hidden = i < solid_hidden_.size() && solid_hidden_[i];
        const bool selected = sel_kind_ == EditMode::Object && std::find(sel_.begin(), sel_.end(), i) != sel_.end();
        ImGui::PushID((int)i);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##eye", ImVec2(16.0f, row_h))) {
            cad::Document d = cad_doc_;
            d.style_for(b.key).hidden = !hidden;
            cad_doc_ = d; // display state only: no replay, no undo step
            if (i < solid_hidden_.size()) solid_hidden_[i] = hidden ? 0 : 1;
            rebuild_render_data();
            dirty_ = true;
        }
        const bool eye_hov = ImGui::IsItemHovered();
        icons::draw(dl, hidden ? Icon::EyeOff : Icon::Eye, ImVec2(p.x + 7.0f, p.y + row_h * 0.5f + 1.0f), 12.0f,
                    u32(eye_hov ? INK : hidden ? FAINT : MUTE));
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, lin(selected ? ORANGE : hidden ? MUTE : INK));
        if (ImGui::Selectable((b.name + "##body").c_str(), selected)) {
            edit_mode_ = sel_kind_ = EditMode::Object;
            if (ImGui::GetIO().KeyShift) {
                auto it = std::find(sel_.begin(), sel_.end(), i);
                if (it == sel_.end()) sel_.push_back(i);
                else sel_.erase(it);
            } else {
                sel_.assign(1, i);
            }
            ++selection_epoch_;
        }
        ui_target("cad:body:" + b.name);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            const double u = unit_scale();
            if (b.kind == cad::BodyKind::Solid)
                ImGui::SetTooltip("%s %s\xC2\xB3", cad::format_number(std::round(b.volume / (u * u * u) * 100.0) / 100.0).c_str(),
                                  unit_label());
            else
                ImGui::SetTooltip("Surface");
        }
        ImGui::PopStyleColor();
        ImGui::PopID();
    }
    // Sketches and curves: click selects in the timeline, double-click reopens.
    bool any = false;
    for (const cad::Feature& f : cad_doc_.features) {
        const bool sk = std::holds_alternative<cad::SketchF>(f.data);
        const bool cv = std::holds_alternative<cad::CurveF>(f.data);
        if (!sk && !cv) continue;
        if (!any) section("Sketches");
        any = true;
        const bool selected = cad_sel_feature_ == f.id;
        gutter(sk ? Icon::SketchRow : Icon::Curve, selected ? ORANGE : MUTE);
        ImGui::PushStyleColor(ImGuiCol_Text, lin(selected ? ORANGE : INK));
        if (ImGui::Selectable((f.name + "##sk").c_str(), selected)) cad_sel_feature_ = f.id;
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && sk) cad_edit_sketch(f.id);
        if (sk && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Double-click to edit");
        ImGui::PopStyleColor();
    }
}

alu::JValue App::cad_status_json() {
    using J = alu::JValue;
    J o = J::make_object();
    o.set("exact", J::of(cad_mode_));
    o.set("kernel", J::of(cad::kernel_available()));
    o.set("built", J::of(cad_ev_.ok)); // "ok" is the transport's
    o.set("message", J::of(cad_ev_.message));
    o.set("marker", J::of((double)std::min(cad_doc_.marker, cad_doc_.features.size())));
    o.set("path", J::of(cad_path_));
    o.set("hint", J::of(hint_));
    o.set("tool", J::of(cmd_ == Cmd::Cad ? tool_word(cad_tool_) : ""));
    {
        // What the cursor snaps to right now, for reviews and agents.
        auto snap = J::make_object();
        snap.set("type", J::of(snap_name(cur_snap_.type)));
        auto pt = J::make_array();
        for (int i = 0; i < 3; ++i) pt.push(J::of((double)cur_snap_.point[i]));
        snap.set("point", pt);
        snap.set("anchors", J::of((double)snap_acquired_.size()));
        o.set("snap", snap);
    }
    o.set("edit_mode", J::of(edit_mode_ == EditMode::Object ? "object" : edit_mode_ == EditMode::Point ? "point"
                             : edit_mode_ == EditMode::Edge ? "edge" : "face"));
    o.set("command", J::of((double)(int)cmd_));
    o.set("sketch_open", J::of(sketch_active_));
    o.set("selected_feature", J::of((double)cad_sel_feature_));
    o.set("edit_feature", J::of((double)cad_edit_feature_));
    J feats = J::make_array();
    for (size_t i = 0; i < cad_doc_.features.size(); ++i) {
        const cad::Feature& f = cad_doc_.features[i];
        J row = J::make_object();
        row.set("id", J::of((double)f.id));
        row.set("name", J::of(f.name));
        row.set("kind", J::of(cad::kind_word(f.data)));
        if (i < cad_ev_.results.size()) {
            const cad::FeatureResult& r = cad_ev_.results[i];
            row.set("state", J::of(r.state == cad::FeatureState::Ok ? "ok"
                                   : r.state == cad::FeatureState::Failed ? "failed"
                                   : r.state == cad::FeatureState::Suppressed ? "suppressed"
                                                                               : "rolled_back"));
            row.set("message", J::of(r.message));
            row.set("ms", J::of(r.ms));
        }
        feats.push(std::move(row));
    }
    o.set("features", std::move(feats));
    J bodies = J::make_array();
    for (const cad::BodyInfo& b : cad_ev_.model.bodies()) {
        J row = J::make_object();
        row.set("key", J::of(cad::body_label(b.key)));
        row.set("name", J::of(b.name));
        row.set("kind", J::of(b.kind == cad::BodyKind::Solid ? "solid" : "surface"));
        row.set("volume", J::of(b.volume));
        row.set("area", J::of(b.area));
        row.set("faces", J::of((double)b.faces));
        J c = J::make_array();
        c.push(J::of(b.centroid.x));
        c.push(J::of(b.centroid.y));
        c.push(J::of(b.centroid.z));
        row.set("centroid", std::move(c));
        row.set("feature", J::of((double)b.key.feature));
        J lo = J::make_array(), hi = J::make_array();
        for (int i = 0; i < 3; ++i) {
            lo.push(J::of(b.bmin[i]));
            hi.push(J::of(b.bmax[i]));
        }
        row.set("bounds_min", std::move(lo));
        row.set("bounds_max", std::move(hi));
        bodies.push(std::move(row));
    }
    o.set("bodies", std::move(bodies));
    J params = J::make_array();
    for (const cad::Parameter& p : cad_doc_.params) {
        J row = J::make_object();
        row.set("name", J::of(p.name));
        row.set("expr", J::of(p.expr));
        row.set("value", J::of(p.value));
        params.push(std::move(row));
    }
    o.set("parameters", std::move(params));
    J curves = J::make_array();
    for (const auto& cv : cad_curves_) {
        if (cv.pts.empty()) continue;
        J row = J::make_object();
        row.set("feature", J::of((double)cv.feature));
        const glm::vec3 mid = cv.pts[cv.pts.size() / 2];
        J p = J::make_array();
        p.push(J::of((double)mid.x));
        p.push(J::of((double)mid.y));
        p.push(J::of((double)mid.z));
        row.set("mid", std::move(p));
        curves.push(std::move(row));
    }
    o.set("curves", std::move(curves));
    J targets = J::make_object();
    for (const auto& [name, px] : ui_targets_) {
        J p = J::make_array();
        p.push(J::of((double)px.x));
        p.push(J::of((double)px.y));
        targets.set(name, std::move(p));
    }
    o.set("targets", std::move(targets));
    return o;
}

} // namespace photon
