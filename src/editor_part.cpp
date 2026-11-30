// Sketch features in the app (GEOMETRY.md "Parametric sketch features").
// The pure list and its replay live in src/sketch/part.*; this file owns
// publication (one validated revision, one undo entry, nothing on refusal),
// the detach rule, .carbon-part open/save, and the SKETCH / FEATURES panel
// whose text rows are the same objects as the viewport glyphs.
#include "app.hpp"
#include "ui_icons.hpp"
#include "materials.hpp"
#include "sketch/part_json.hpp"
#include "theme.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace photon {

namespace {

std::string upper(std::string s) {
    for (char& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

// A compact numeric cell. Returns true when the user committed a new value
// (Enter, or leaving the field after an edit).
bool value_cell(const char* id, double* value, float width, const char* format = "%.3f") {
    ImGui::SetNextItemWidth(width);
    double v = *value;
    ImGui::InputDouble(id, &v, 0.0, 0.0, format, ImGuiInputTextFlags_AutoSelectAll);
    if (ImGui::IsItemDeactivatedAfterEdit() && std::isfinite(v) && v != *value) {
        *value = v;
        return true;
    }
    return false;
}

} // namespace

std::string App::sketch_plane_name(double unit) const {
    if (!cad_mode_) return sketch::plane_label(part_, sk_plane_, unit);
    const cad::PlaneRef& p = cad_sk_plane_;
    std::string name;
    switch (p.kind) {
        case cad::PlaneKind::XY: name = "XY"; break;
        case cad::PlaneKind::XZ: name = "XZ"; break;
        case cad::PlaneKind::YZ: name = "YZ"; break;
        case cad::PlaneKind::Fixed: name = "FIXED"; break;
        case cad::PlaneKind::Face: {
            const int bi = cad_ev_.model.body_index(p.face.body);
            name = (bi >= 0 ? cad_ev_.model.bodies()[(size_t)bi].name : cad::body_label(p.face.body)) + " " + p.face.name;
            for (auto& c : name) c = (char)std::toupper((unsigned char)c);
            break;
        }
    }
    if (p.offset.value != 0.0) {
        char buf[32];
        std::snprintf(buf, sizeof buf, " %+.2f", p.offset.value / unit);
        name += buf;
    }
    return name;
}

void App::ui_target(const std::string& name) {
    const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
    ui_targets_.push_back({name, glm::vec2((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f)});
}

const EditMesh& App::part_seed_mesh() const {
    static const EditMesh empty;
    return part_seed_ ? *part_seed_ : empty;
}

void App::part_clear() {
    part_ = sketch::Part{};
    part_seed_.reset();
    part_states_.clear();
    part_detached_ = false;
    part_undo_.clear();
    part_redo_.clear();
    part_path_.clear();
    part_hot_feature_ = 0;
}

bool App::part_owns(const std::vector<uint32_t>& solids) const {
    if (!part_editable() || solids.empty()) return false;
    for (uint32_t s : solids)
        if (sketch::body_feature(part_states_, s) == 0) return false;
    return true;
}

void App::part_note_material(const std::vector<uint32_t>& solids, uint8_t material) {
    for (uint32_t s : solids)
        if (sketch::Feature* f = part_.feature(sketch::body_feature(part_states_, s)))
            f->material = material;
}

sketch::PlaneRef App::part_plane_for_face(uint32_t face) const {
    sketch::PlaneRef ref;
    ref.kind = sketch::PlaneKind::Fixed;
    if (face >= emesh_.faces.size()) return ref;
    const EditMesh::Face& F = emesh_.faces[face];
    const double tol = std::max(1e-5, 1e-6 * (double)scene_radius_);
    if (part_editable())
        return sketch::match_face(part_, part_states_, glm::dvec3(F.center),
                                  glm::dvec3(F.normal), F.solid, tol);
    ref.fixed = geom::PlaneFrame::from_normal(glm::dvec3(F.center), glm::dvec3(F.normal));
    return ref;
}

bool App::part_publish(sketch::Part candidate, const std::string& ok_hint, bool reseed) {
    if (transform_active() && cmd_ != Cmd::Extrude) {
        hint_ = "FINISH OR CANCEL THE ACTIVE COMMAND FIRST";
        return false;
    }
    std::shared_ptr<const EditMesh> seed = part_seed_;
    if (reseed) seed = emesh_.empty() ? nullptr : std::make_shared<const EditMesh>(emesh_);
    static const EditMesh empty;
    sketch::ReplayResult r = sketch::replay(seed ? *seed : empty, candidate);
    if (!r.ok) {
        hint_ = r.message + " \xE2\x80\x94 NOT APPLIED";
        return false;
    }

    const bool was_empty = emesh_.empty();
    const float old_radius = scene_radius_;
    backup_ = emesh_;
    part_publishing_ = true; // this undo entry belongs to the list, it does not detach it
    push_undo();
    part_publishing_ = false;
    part_seed_ = std::move(seed);
    part_ = std::move(candidate);
    part_states_ = std::move(r.states);
    part_detached_ = false;
    emesh_ = std::move(r.mesh);
    if (was_empty && !emesh_.empty() && current_path_.empty()) {
        current_path_ = "untitled.carbon-part";
        file_name_ = "UNTITLED";
    }

    sel_.clear();
    hover_ = -1;
    reset_transform_state();
    char timing[40];
    std::snprintf(timing, sizeof timing, " \xC2\xB7 %d MS", (int)(r.total_ms + 0.5));
    hint_ = ok_hint + timing;
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
    if (was_empty || scene_radius_ > old_radius * 3.0f) refit();
    return true;
}

bool App::part_set_depth(uint32_t feature, double distance, bool through) {
    if (!part_editable()) return false;
    sketch::Part candidate = part_;
    sketch::Feature* f = candidate.feature(feature);
    if (!f) return false;
    if (!std::isfinite(distance) || distance == 0.0) {
        hint_ = "DEPTH MUST BE NON-ZERO";
        return false;
    }
    f->distance = distance;
    f->through = through && (f->mode == sketch::FeatureMode::Cut ||
                             f->mode == sketch::FeatureMode::Intersect);
    char label[96];
    if (f->through) std::snprintf(label, sizeof label, "F%u THROUGH", feature);
    else
        std::snprintf(label, sizeof label, "F%u DEPTH %.2f %s", feature,
                      std::fabs(distance) / unit_scale(), unit_label());
    return part_publish(std::move(candidate), label);
}

bool App::part_set_mode(uint32_t feature, sketch::FeatureMode mode) {
    if (!part_editable()) return false;
    sketch::Part candidate = part_;
    sketch::Feature* f = candidate.feature(feature);
    if (!f || f->mode == mode) return false;
    // A body other features build on cannot stop being a body.
    if (f->mode == sketch::FeatureMode::NewBody)
        for (const sketch::Feature& other : part_.features)
            for (const sketch::BodyRef& b : other.targets)
                if (b.feature == feature) {
                    hint_ = "F" + std::to_string(other.id) + " ACTS ON THIS BODY \xE2\x80\x94 MODE KEPT";
                    return false;
                }
    if (mode != sketch::FeatureMode::NewBody && f->targets.empty()) {
        hint_ = "THIS FEATURE HAS NO TARGET BODY \xE2\x80\x94 REDRAW IT ON A FACE";
        return false;
    }
    f->mode = mode;
    if (mode == sketch::FeatureMode::NewBody || mode == sketch::FeatureMode::Add) f->through = false;
    return part_publish(std::move(candidate),
                        "F" + std::to_string(feature) + " " + sketch::mode_word(mode));
}

bool App::part_set_dimension(uint32_t feature, uint32_t relation, double value) {
    if (!part_editable()) return false;
    sketch::Part candidate = part_;
    sketch::Feature* f = candidate.feature(feature);
    if (!f) return false;
    std::string why;
    if (!f->sketch.set_value(relation, value, nullptr, &why)) {
        hint_ = "F" + std::to_string(feature) + ": " + why;
        return false;
    }
    const sketch::Relation* r = f->sketch.relation(relation);
    return part_publish(std::move(candidate),
                        "F" + std::to_string(feature) + " " +
                            upper(sketch::format_relation(f->sketch, *r, unit_scale())));
}

bool App::part_rename(uint32_t feature, const std::string& name) {
    sketch::Feature* f = part_.feature(feature);
    if (!f || name.size() > 64) return false;
    f->name = upper(name); // a label; geometry and undo are untouched
    dirty_ = true;
    return true;
}

bool App::part_remove_feature(uint32_t feature) {
    if (!part_editable()) return false;
    sketch::Part candidate = part_;
    std::string why;
    if (!candidate.remove(feature, &why)) {
        hint_ = "F" + std::to_string(feature) + ": " + why;
        return false;
    }
    if (candidate.empty() && part_seed_mesh().empty()) {
        hint_ = "THE LAST FEATURE IS THE DOCUMENT \xE2\x80\x94 UNDO OR DELETE THE BODY INSTEAD";
        return false;
    }
    return part_publish(std::move(candidate), "F" + std::to_string(feature) + " REMOVED");
}

bool App::part_edit_sketch(uint32_t feature) {
    if (!part_editable() || transform_active()) return false;
    const sketch::Feature* f = part_.feature(feature);
    if (!f) return false;
    if (sketch_has_content()) {
        hint_ = "A SKETCH IS OPEN \xC2\xB7 E EXTRUDES IT \xC2\xB7 ESC TWICE DISCARDS IT";
        return false;
    }
    // The plane as it resolves just before this feature.
    const sketch::FeatureState* st = nullptr;
    for (const sketch::FeatureState& s : part_states_)
        if (s.feature == feature) st = &s;
    if (!st) return false;
    uint32_t body = EditMesh::kNone;
    if (f->mode != sketch::FeatureMode::NewBody && !st->bodies.empty()) body = st->bodies[0];
    sketch_clear();
    sketch_frame_ = st->frame;
    sk_plane_ = f->plane;
    sketch_body_ = body;
    sk_ = f->sketch;
    sketch_loops_ = f->fixed_loops;
    sketch_active_ = true;
    sk_edit_feature_ = feature;
    ++sk_stamp_;
    hint_ = "EDITING F" + std::to_string(feature) +
            " \xC2\xB7 CHANGE THE SKETCH, THEN APPLY \xC2\xB7 ESC TWICE CANCELS";
    return true;
}

bool App::part_apply_sketch() {
    if (!sk_edit_feature_ || !part_editable()) return false;
    sketch::Part candidate = part_;
    sketch::Feature* f = candidate.feature(sk_edit_feature_);
    if (!f) return false;
    f->sketch = sk_;
    f->fixed_loops = sketch_loops_;
    const uint32_t id = sk_edit_feature_;
    if (!part_publish(std::move(candidate), "F" + std::to_string(id) + " SKETCH UPDATED"))
        return false;
    const std::string done = hint_;
    sketch_clear();
    hint_ = done;
    return true;
}

bool App::part_save(const std::string& path, bool replace) {
    if (part_.empty() || part_detached_) {
        hint_ = part_detached_ ? "FEATURES ARE DETACHED BY A DIRECT EDIT \xE2\x80\x94 UNDO IT TO SAVE THEM"
                               : "NO SKETCH FEATURES TO SAVE";
        return false;
    }
    if (!part_seed_mesh().empty()) {
        hint_ = "FEATURES ON AN IMPORTED BODY CANNOT BE SAVED AS .CARBON-PART YET";
        return false;
    }
    std::string why;
    std::error_code ec;
    std::string target = path;
    if (replace && std::filesystem::exists(path, ec)) {
        // Rewrite the document's own file: write beside it, then rename over it.
        target = path + ".carbon-new";
        std::filesystem::remove(target, ec);
    }
    // A part nobody named takes the name of the file it is first saved as.
    if (part_.name.empty()) part_.name = std::filesystem::path(path).stem().string();
    if (!sketch::save_part(target, part_, &why)) {
        hint_ = "SAVE FAILED: " + upper(why);
        return false;
    }
    if (target != path) {
        std::filesystem::rename(target, path, ec);
        if (ec) {
            std::filesystem::remove(target, ec);
            hint_ = "SAVE FAILED: CANNOT REPLACE THE DOCUMENT";
            return false;
        }
    }
    hint_ = "SAVED " + upper(std::filesystem::path(path).filename().string());
    return true;
}

bool App::part_open(const std::string& path) {
    sketch::Part loaded;
    std::string why;
    if (!sketch::load_part(path, &loaded, &why)) {
        hint_ = "OPEN FAILED: " + upper(why);
        std::fprintf(stderr, "[carbon] %s: %s\n", path.c_str(), why.c_str());
        return false;
    }
    static const EditMesh empty;
    sketch::ReplayResult r = sketch::replay(empty, loaded);
    if (!r.ok) {
        hint_ = "OPEN FAILED: " + r.message;
        std::fprintf(stderr, "[carbon] %s: %s\n", path.c_str(), r.message.c_str());
        return false;
    }
    // A validated document replaces the scene the way any opened file does.
    sketch_clear();
    alu_clear();
    part_clear();
    import_src_.clear();
    catalog_import_meta_.clear();
    sel_.clear();
    hover_ = -1;
    reset_transform_state();
    undo_stack_.clear();
    redo_stack_.clear();
    solid_hidden_.clear();
    solid_locked_.clear();
    dirty_ = false;
    emesh_ = std::move(r.mesh);
    part_ = std::move(loaded);
    part_states_ = std::move(r.states);
    part_path_ = path;
    current_path_ = path;
    file_name_ = upper(std::filesystem::path(path).filename().string());
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_render_data();
    rebuild_grid();
    refit();
    char buf[96];
    std::snprintf(buf, sizeof buf, "%zu FEATURES \xC2\xB7 %d MS", part_.features.size(),
                  (int)(r.total_ms + 0.5));
    hint_ = buf;
    return true;
}

// ---------------------------------------------------------------------------
// The panel: the open sketch as text, then the feature list. Every row here
// is the same object as a mark in the viewport.
// ---------------------------------------------------------------------------
// The glyph a constraint row draws: the same one as its toolbar button.
static icons::Icon relation_icon(sketch::RelationKind k) {
    using RK = sketch::RelationKind;
    using icons::Icon;
    switch (k) {
        case RK::Coincident: return Icon::Coincident;
        case RK::Horizontal: return Icon::Horizontal;
        case RK::Vertical: return Icon::Vertical;
        case RK::Parallel: return Icon::Parallel;
        case RK::Perpendicular: return Icon::Perpendicular;
        case RK::Equal: return Icon::Equal;
        case RK::Diameter:
        case RK::Radius: return Icon::Circle;
        case RK::Tangent: return Icon::Tangent;
        case RK::Concentric: return Icon::Concentric;
        case RK::Midpoint: return Icon::Midpoint;
        case RK::Symmetric: return Icon::Symmetric;
        case RK::Fix: return Icon::Fix;
        case RK::Collinear: return Icon::Collinear;
        default: return Icon::Dimension;
    }
}

// Drawn inside the sidebar (SidebarState::sketch_panel): the open sketch as a
// header, its constraints as glyph rows with their values, and a feature list
// for .carbon-part documents. The tools themselves live on the toolbar.
void App::draw_part_panel() {
    using namespace theme;
    using icons::Icon;
    const bool has_sketch = sketch_active_ && cmd_ != Cmd::SkPlane;
    if (!has_sketch && part_.empty()) return;

    const ImGuiIO& io = ImGui::GetIO();
    ImFont* mono = ui_.mono();
    const float unit = unit_scale();
    const bool over_panel = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows |
                                                   ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    uint32_t hovered_relation = 0, hovered_feature = 0;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float row_h = ImGui::GetTextLineHeight();

    auto small_button = [&](const char* label) {
        ImGui::PushStyleColor(ImGuiCol_Button, lin(BG_RAISED));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, lin(BG_HOVER));
        const bool clicked = ImGui::SmallButton(label);
        ImGui::PopStyleColor(2);
        return clicked;
    };

    // --- the open sketch ---------------------------------------------------
    if (has_sketch) {
        const sketch::SolveReport& rep = sk_report();
        {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            icons::draw(dl, Icon::SketchRow, ImVec2(p.x + 7.0f, p.y + row_h * 0.5f + 1.0f), 12.0f, u32(INK));
            ImGui::SetCursorScreenPos(ImVec2(p.x + 20.0f, p.y));
            ImGui::TextColored(lin(INK), "%s", sketch_plane_name(unit).c_str());
            if (!sk_.empty()) {
                char state[40];
                if (rep.dof == 0) std::snprintf(state, sizeof state, "Fully defined");
                else std::snprintf(state, sizeof state, "%d free", rep.dof);
                const float w = ImGui::CalcTextSize(state).x;
                ImGui::SameLine(ImGui::GetContentRegionMax().x - w);
                ImGui::TextColored(lin(rep.dof == 0 ? GREEN : MUTE), "%s", state);
                if (rep.dof != 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                    ImGui::SetTooltip("Degrees of freedom left: constrain or dimension to fix them");
            }
        }
        // Offset of the pinned plane, as a typed value.
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(lin(MUTE), "Offset");
            ImGui::SameLine();
            double shown = sk_plane_.offset / unit;
            if (mono) ImGui::PushFont(mono);
            const bool changed = value_cell("##sk_offset", &shown, 86.0f);
            if (mono) ImGui::PopFont();
            ui_target("sketch:offset");
            ImGui::SameLine();
            ImGui::TextColored(lin(MUTE), "%s", unit_label());
            if (changed) {
                sketch::PlaneRef moved = sk_plane_;
                moved.offset = shown * unit;
                geom::PlaneFrame frame;
                std::string why;
                if (sketch::resolve_plane(part_, moved, part_states_, &frame, &why)) {
                    sk_plane_ = moved;
                    sketch_frame_ = frame;
                } else hint_ = why;
            }
        }
        if (!sk_.entities.empty() && ImGui::TreeNode("Entities")) {
            if (mono) ImGui::PushFont(mono);
            for (const sketch::Entity& e : sk_.entities) {
                const sketch::Ref ref = sketch::Ref::entity(e.id);
                const bool chosen = std::find(sk_sel_.begin(), sk_sel_.end(), ref) != sk_sel_.end();
                ImGui::PushStyleColor(ImGuiCol_Text, lin(chosen ? ORANGE : sk_hot_ == ref ? INK : MUTE));
                if (ImGui::Selectable(sketch::format_entity(sk_, e, unit).c_str(), chosen)) {
                    if (chosen) sk_sel_.erase(std::find(sk_sel_.begin(), sk_sel_.end(), ref));
                    else {
                        if (sk_sel_.size() >= 3) sk_sel_.erase(sk_sel_.begin());
                        sk_sel_.push_back(ref);
                    }
                    sk_sel_relation_ = 0;
                }
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) sk_hot_ = ref; // the viewport lights the same entity
            }
            if (mono) ImGui::PopFont();
            ImGui::TreePop();
        }
        // One row per constraint: its glyph, what it binds, an editable value
        // for a dimension, and a remove mark that shows on hover.
        if (!sk_.relations.empty()) {
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            ImGui::TextColored(lin(MUTE), "Constraints");
        }
        uint32_t remove = 0;
        // A long list (a polygon brings a dozen) scrolls in its own well so
        // the browser stays in reach.
        const float list_h = std::min((float)sk_.relations.size() * ImGui::GetFrameHeightWithSpacing() + 4.0f,
                                      std::max(120.0f, io.DisplaySize.y * 0.30f));
        bool list_open = false;
        if (!sk_.relations.empty()) list_open = ImGui::BeginChild("##constraints", ImVec2(0.0f, list_h));
        (void)list_open; // EndChild runs either way
        ImDrawList* cdl = ImGui::GetWindowDrawList();
        for (const sketch::Relation& r : sk_.relations) {
            ImGui::PushID((int)r.id);
            const bool chosen = r.id == sk_sel_relation_;
            const bool lit = chosen || r.id == sk_hot_relation_;
            std::string refs = sketch::ref_label(sk_, r.a);
            if (r.b.valid()) refs += " " + sketch::ref_label(sk_, r.b);
            if (r.c.valid()) refs += " " + sketch::ref_label(sk_, r.c);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::AlignTextToFramePadding();
            const float fh = ImGui::GetFrameHeight();
            icons::draw(cdl, relation_icon(r.kind), ImVec2(p.x + 7.0f, p.y + fh * 0.5f), 12.0f,
                        u32(chosen ? ORANGE : lit ? INK : MUTE));
            ImGui::SetCursorScreenPos(ImVec2(p.x + 20.0f, p.y));
            if (mono) ImGui::PushFont(mono);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(lin(chosen ? ORANGE : lit ? INK : MUTE), "%s", refs.c_str());
            if (mono) ImGui::PopFont();
            bool row_hovered = ImGui::IsItemHovered();
            if (row_hovered && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", sketch::relation_word(r.kind));
            if (ImGui::IsItemClicked()) {
                sk_sel_relation_ = r.id;
                sk_sel_.clear();
            }
            if (sketch::is_dimension(r.kind)) {
                ImGui::SameLine();
                double shown = r.kind == sketch::RelationKind::Angle ? r.value : r.value / unit;
                if (mono) ImGui::PushFont(mono);
                const bool changed = value_cell("##v", &shown, 92.0f);
                if (mono) ImGui::PopFont();
                ui_target("relation:" + std::to_string(r.id));
                row_hovered |= ImGui::IsItemHovered();
                if (changed) {
                    sk_set_value(r.id, r.kind == sketch::RelationKind::Angle ? shown : shown * unit);
                    ImGui::PopID();
                    break; // the list changed under us; redraw next frame
                }
            }
            {
                ImGui::SameLine(ImGui::GetContentRegionMax().x - 16.0f);
                const ImVec2 xp = ImGui::GetCursorScreenPos();
                if (ImGui::InvisibleButton("##x", ImVec2(16.0f, fh))) remove = r.id;
                const bool xh = ImGui::IsItemHovered();
                row_hovered |= xh;
                if (row_hovered || xh)
                    icons::draw(cdl, Icon::Discard, ImVec2(xp.x + 8.0f, xp.y + fh * 0.5f), 9.0f,
                                u32(xh ? RED : MUTE));
                if (xh) ImGui::SetTooltip("Remove");
            }
            if (row_hovered) hovered_relation = r.id;
            ImGui::PopID();
        }
        if (!sk_.relations.empty()) ImGui::EndChild();
        if (remove) {
            sk_push_undo();
            sk_.remove_relation(remove);
            if (sk_sel_relation_ == remove) sk_sel_relation_ = 0;
            hint_ = "RELATION REMOVED";
        }
        // Type a constraint: the same grammar the rows are written in.
        {
            ImGui::SetNextItemWidth(-1.0f);
            if (mono) ImGui::PushFont(mono);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, lin(BG_PANEL));
            const bool entered = ImGui::InputTextWithHint("##sk_row", "+ constraint  (dist L1 40)", sk_row_.data(),
                                                          sk_row_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::PopStyleColor();
            if (mono) ImGui::PopFont();
            ui_target("sketch:row");
            if (entered && sk_row_[0]) {
                if (sk_apply_text(sk_row_.data())) sk_row_[0] = '\0';
                ImGui::SetKeyboardFocusHere(-1); // keep typing rows
            }
        }
        if (!part_.empty()) ImGui::Separator();
    }

    // --- committed features ------------------------------------------------
    if (!part_.empty()) {
        ImGui::TextColored(lin(MUTE), "Features");
        if (part_detached_) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(lin(ORANGE), "DETACHED BY A DIRECT EDIT \xC2\xB7 UNDO IT TO EDIT THESE");
            ImGui::PopTextWrapPos();
        }
        const bool editable = part_editable() && !transform_active();
        ImGui::BeginDisabled(!editable);
        // Tall enough for every row (two per feature plus its dimensions),
        // up to a share of the window; beyond that it scrolls.
        size_t rows = 0;
        for (const sketch::Feature& f : part_.features) {
            rows += 2;
            for (const sketch::Relation& r : f.sketch.relations) rows += sketch::is_dimension(r.kind);
        }
        const float row_h = ImGui::GetFrameHeightWithSpacing();
        const float list_h = std::min((float)rows * row_h + 6.0f,
                                      std::max(120.0f, io.DisplaySize.y * (has_sketch ? 0.20f : 0.34f)));
        ImGui::BeginChild("##features", ImVec2(0, list_h), ImGuiChildFlags_None);
        // Edits replay the list, which replaces it; collect one and apply
        // after the loop.
        enum class Edit { None, Depth, Through, Mode, Dimension, Remove, Sketch, Rename } edit = Edit::None;
        uint32_t edit_feature = 0, edit_relation = 0;
        double edit_value = 0.0;
        sketch::FeatureMode edit_mode = sketch::FeatureMode::NewBody;
        bool edit_flag = false;
        std::string edit_name;
        for (const sketch::Feature& f : part_.features) {
            ImGui::PushID((int)f.id);
            const bool open_here = sk_edit_feature_ == f.id;
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(lin(open_here ? ORANGE : INK), "F%u", f.id);
            bool row_hovered = ImGui::IsItemHovered();
            ImGui::SameLine();
            {
                char name[80];
                std::snprintf(name, sizeof name, "%s", f.name.c_str());
                ImGui::SetNextItemWidth(112.0f);
                ImGui::InputTextWithHint("##name", "NAME", name, sizeof name);
                if (ImGui::IsItemDeactivatedAfterEdit() && f.name != upper(name)) {
                    edit = Edit::Rename;
                    edit_feature = f.id;
                    edit_name = name;
                }
                ui_target("feature:" + std::to_string(f.id) + ":name");
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", sketch::plane_label(part_, f.plane, unit).c_str());
            ImGui::SameLine(ImGui::GetWindowWidth() - 96.0f);
            if (small_button("SKETCH")) {
                edit = Edit::Sketch;
                edit_feature = f.id;
            }
            ui_target("feature:" + std::to_string(f.id) + ":sketch");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("REOPEN THIS FEATURE'S SKETCH");
            ImGui::SameLine();
            if (small_button("x")) {
                edit = Edit::Remove;
                edit_feature = f.id;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("REMOVE THIS FEATURE");

            // Mode as four segments, then the depth.
            const sketch::FeatureMode modes[4] = {sketch::FeatureMode::NewBody, sketch::FeatureMode::Add,
                                                  sketch::FeatureMode::Cut,
                                                  sketch::FeatureMode::Intersect};
            const char* words[4] = {"NEW", "ADD", "CUT", "INT"};
            for (int i = 0; i < 4; ++i) {
                if (i) ImGui::SameLine(0, 2.0f);
                const bool active = f.mode == modes[i];
                ImGui::PushStyleColor(ImGuiCol_Button, active ? lin(BG_HOVER) : ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_Text, lin(active ? INK : MUTE));
                if (ImGui::SmallButton(words[i]) && !active) {
                    edit = Edit::Mode;
                    edit_feature = f.id;
                    edit_mode = modes[i];
                }
                ImGui::PopStyleColor(2);
                ui_target("feature:" + std::to_string(f.id) + ":mode:" + words[i]);
            }
            ImGui::SameLine(0, 10.0f);
            if (f.through) {
                ImGui::TextColored(lin(INK), "THROUGH");
            } else {
                double shown = f.distance / unit;
                if (mono) ImGui::PushFont(mono);
                if (value_cell("##depth", &shown, 84.0f)) {
                    edit = Edit::Depth;
                    edit_feature = f.id;
                    edit_value = shown * unit;
                }
                if (mono) ImGui::PopFont();
                ui_target("feature:" + std::to_string(f.id) + ":depth");
                ImGui::SameLine();
                ImGui::TextDisabled("%s", unit_label());
            }
            if (f.mode == sketch::FeatureMode::Cut || f.mode == sketch::FeatureMode::Intersect) {
                ImGui::SameLine();
                bool through = f.through;
                if (ImGui::Checkbox("##through", &through)) {
                    edit = Edit::Through;
                    edit_feature = f.id;
                    edit_flag = through;
                }
                ui_target("feature:" + std::to_string(f.id) + ":through");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("THROUGH THE WHOLE BODY");
            }
            // Its dimensions, retypable without reopening the sketch.
            for (const sketch::Relation& r : f.sketch.relations) {
                if (!sketch::is_dimension(r.kind)) continue;
                ImGui::PushID((int)r.id);
                std::string words2 = sketch::relation_word(r.kind);
                words2 += " " + sketch::ref_label(f.sketch, r.a);
                if (r.b.valid()) words2 += " " + sketch::ref_label(f.sketch, r.b);
                if (mono) ImGui::PushFont(mono);
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("   %s", words2.c_str());
                ImGui::SameLine();
                double shown = r.kind == sketch::RelationKind::Angle ? r.value : r.value / unit;
                if (value_cell("##dim", &shown, 92.0f)) {
                    edit = Edit::Dimension;
                    edit_feature = f.id;
                    edit_relation = r.id;
                    edit_value = r.kind == sketch::RelationKind::Angle ? shown : shown * unit;
                }
                if (mono) ImGui::PopFont();
                ui_target("feature:" + std::to_string(f.id) + ":relation:" + std::to_string(r.id));
                ImGui::PopID();
            }
            if (row_hovered) hovered_feature = f.id;
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::EndDisabled();
        switch (edit) {
            case Edit::Depth: part_set_depth(edit_feature, edit_value, false); break;
            case Edit::Through:
                if (const sketch::Feature* f = part_.feature(edit_feature))
                    part_set_depth(edit_feature, f->distance, edit_flag);
                break;
            case Edit::Mode: part_set_mode(edit_feature, edit_mode); break;
            case Edit::Dimension: part_set_dimension(edit_feature, edit_relation, edit_value); break;
            case Edit::Remove: part_remove_feature(edit_feature); break;
            case Edit::Sketch: part_edit_sketch(edit_feature); break;
            case Edit::Rename: part_rename(edit_feature, edit_name); break;
            case Edit::None: break;
        }
        if (part_editable() && part_seed_mesh().empty()) {
            if (ImGui::Button("SAVE PART")) save_document(false);
            ui_target("part:save");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("WRITE THE FEATURE LIST AS A .CARBON-PART DOCUMENT (CTRL+S)");
        }
    }
    if (over_panel) {
        // The pointer is in the text: its row decides what lights up outside.
        sk_hot_relation_ = hovered_relation;
        part_hot_feature_ = hovered_feature;
    } else if (!ui_.wants_mouse()) {
        part_hot_feature_ = 0;
    }
}

alu::JValue App::part_status_json() {
    using J = alu::JValue;
    auto vec = [](const glm::dvec3& v) {
        J a = J::make_array();
        a.push(J::of(v.x));
        a.push(J::of(v.y));
        a.push(J::of(v.z));
        return a;
    };
    J out = J::make_object();
    J sk = J::make_object();
    sk.set("active", J::of(sketch_active_));
    if (sketch_active_) {
        const sketch::SolveReport& rep = sk_report();
        sk.set("plane", J::of(sketch_plane_name(1.0)));
        sk.set("offset_mm", J::of(sk_plane_.offset));
        sk.set("origin", vec(sketch_frame_.origin));
        sk.set("normal", vec(sketch_frame_.z));
        sk.set("x_axis", vec(sketch_frame_.x));
        sk.set("dof", J::of((double)rep.dof));
        sk.set("editing_feature", J::of((double)sk_edit_feature_));
        int open_paths = 0;
        const geom::Profile prof = sketch_profile(&open_paths);
        sk.set("closed_loops", J::of((double)prof.loops.size()));
        sk.set("open_paths", J::of((double)open_paths));
        J entities = J::make_array();
        for (const sketch::Entity& e : sk_.entities) {
            J row = J::make_object();
            row.set("name", J::of(sketch::ref_label(sk_, sketch::Ref::entity(e.id))));
            row.set("text", J::of(sketch::format_entity(sk_, e, 1.0)));
            // Where a pointer has to be to rest on it (the chips' anchor).
            glm::dvec2 at = e.kind == sketch::EntityKind::Circle
                                ? sk_.at(e.a) + e.size * glm::dvec2(0.7071067811865476)
                                : 0.5 * (sk_.at(e.a) + sk_.at(e.b));
            if (e.kind == sketch::EntityKind::Arc || e.kind == sketch::EntityKind::Spline) {
                const std::vector<glm::dvec2> o = sk_.outline(e); // a point ON the curve
                if (!o.empty()) at = o[o.size() / 2];
            }
            row.set("world", vec(sketch_frame_.to_world(at)));
            entities.push(std::move(row));
        }
        sk.set("entities", std::move(entities));
        J points = J::make_array();
        for (const sketch::Point& p : sk_.points) {
            J row = J::make_object();
            row.set("name", J::of(sketch::ref_label(sk_, sketch::Ref::point(p.id))));
            row.set("world", vec(sketch_frame_.to_world(p.p)));
            J xy = J::make_array();
            xy.push(J::of(p.p.x));
            xy.push(J::of(p.p.y));
            row.set("plane", std::move(xy));
            points.push(std::move(row));
        }
        sk.set("points", std::move(points));
        J relations = J::make_array();
        for (const sketch::Relation& r : sk_.relations) {
            J row = J::make_object();
            row.set("id", J::of((double)r.id));
            row.set("text", J::of(sketch::format_relation(sk_, r, 1.0)));
            relations.push(std::move(row));
        }
        sk.set("relations", std::move(relations));
        J selection = J::make_array();
        for (const sketch::Ref& ref : sk_sel_) selection.push(J::of(sketch::ref_label(sk_, ref)));
        sk.set("selection", std::move(selection));
        sk.set("hot", J::of(sketch::ref_label(sk_, sk_hot_)));
    }
    out.set("sketch", std::move(sk));

    J features = J::make_array();
    for (const sketch::Feature& f : part_.features) {
        J row = J::make_object();
        row.set("id", J::of((double)f.id));
        row.set("name", J::of(f.name));
        row.set("mode", J::of(sketch::mode_word(f.mode)));
        row.set("distance_mm", J::of(f.distance));
        row.set("through", J::of(f.through));
        row.set("plane", J::of(sketch::plane_label(part_, f.plane, 1.0)));
        for (const sketch::FeatureState& st : part_states_)
            if (st.feature == f.id) {
                row.set("resolved_distance_mm", J::of(st.distance));
                row.set("plane_origin", vec(st.frame.origin));
                row.set("plane_normal", vec(st.frame.z));
                J bodies = J::make_array();
                for (uint32_t b : st.bodies) bodies.push(J::of((double)b));
                row.set("bodies", std::move(bodies));
            }
        J relations = J::make_array();
        for (const sketch::Relation& r : f.sketch.relations) {
            J rr = J::make_object();
            rr.set("id", J::of((double)r.id));
            rr.set("text", J::of(sketch::format_relation(f.sketch, r, 1.0)));
            relations.push(std::move(rr));
        }
        row.set("relations", std::move(relations));
        row.set("dof", J::of((double)f.sketch.analyze().dof));
        features.push(std::move(row));
    }
    out.set("features", std::move(features));
    out.set("detached", J::of(part_detached_));
    out.set("path", J::of(part_path_));
    J targets = J::make_object();
    for (const auto& [name, px] : ui_targets_) {
        J xy = J::make_array();
        xy.push(J::of((double)px.x));
        xy.push(J::of((double)px.y));
        targets.set(name, std::move(xy));
    }
    out.set("targets", std::move(targets));
    return out;
}

} // namespace photon
