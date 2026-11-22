// The component tree over a bound Workshop assembly (DESIGN.md "One tree").
//
// The records live in workshop_ and the rules in rechner/tree.*. This file is
// the bridge: which component is active, what is selected, the rows in the
// sidebar, the HOLD tool, and keeping the world-baked viewport mesh in step
// when a pose changes so that the assembly stays bound to its records.
#include "app.hpp"
#include "sketch/part_json.hpp"
#include "theme.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>

namespace photon {

namespace {

using rechner::HoldKind;
using rechner::Id;

std::string upper_text(std::string s) {
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    return s;
}

std::string plain(double value) {
    char text[48];
    std::snprintf(text, sizeof text, "%.6g", std::abs(value) < 5e-10 ? 0.0 : value);
    return text;
}

bool project(const glm::mat4& vp, const glm::vec2& viewport, const glm::vec3& p, glm::vec2* out) {
    const glm::vec4 c = vp * glm::vec4(p, 1.0f);
    if (c.w <= 1e-6f) return false;
    const glm::vec3 ndc = glm::vec3(c) / c.w;
    out->x = (ndc.x * 0.5f + 0.5f) * viewport.x;
    out->y = (0.5f - ndc.y * 0.5f) * viewport.y;
    return true;
}

glm::dmat4 matrix(const rechner::Pose& pose) {
    glm::dmat4 m = glm::mat4_cast(pose.orientation);
    m[3] = glm::dvec4(pose.origin, 1.0);
    return m;
}

const HoldKind kHoldKinds[3] = {HoldKind::Rigid, HoldKind::Revolute, HoldKind::Slider};

} // namespace

// --- binding -------------------------------------------------------------------

App::WsRev App::tree_snapshot() {
    if (!workshop_bound_) return {};
    if (!ws_snapshot_ || ws_snapshot_rev_ != workshop_.record_revision()) {
        ws_snapshot_ = std::make_shared<const Workshop::Binding>(workshop_.binding());
        ws_snapshot_rev_ = workshop_.record_revision();
    }
    return {ws_snapshot_, tree_active_};
}

void App::tree_bind() {
    tree_solids_.clear();
    for (uint32_t solid = 0; solid < emesh_.solid_count; ++solid)
        if (const Id id = workshop_.solid_instance(solid)) tree_solids_[id].push_back(solid);
    tree_active_ = 0;
    tree_sel_.clear();
    tree_view_ = rechner::TreeView{};
    tree_outside_.clear();
    tree_skip_.clear();
    tree_focus_ = false;
    tree_tool_ = TreeTool::None;
    tree_cell_for_ = 0;
    ws_snapshot_.reset();
}

void App::tree_unbind() {
    const bool was_focused = tree_focus_;
    tree_solids_.clear();
    tree_active_ = 0;
    tree_sel_.clear();
    tree_view_ = rechner::TreeView{};
    tree_outside_.clear();
    tree_skip_.clear();
    tree_focus_ = false;
    tree_tool_ = TreeTool::None;
    ws_snapshot_.reset();
    if (was_focused) rebuild_render_data(); // drop the ghost flags from the vertices
}

void App::tree_restore(const WsRev& rev) {
    if (!rev.binding) return; // the frame loop notices the mismatch and unbinds
    workshop_.restore_binding(*rev.binding);
    workshop_bound_ = true;
    tree_solids_.clear();
    for (uint32_t solid = 0; solid < emesh_.solid_count; ++solid)
        if (const Id id = workshop_.solid_instance(solid)) tree_solids_[id].push_back(solid);
    tree_active_ = rev.active && workshop_.document().instance(rev.active) ? rev.active : 0;
    tree_sel_.clear();
    sel_.clear();
    tree_tool_ = TreeTool::None;
    ws_snapshot_.reset();
    tree_apply_outside();
}

void App::tree_rebuild() {
    tree_skip_.assign(emesh_.solid_count, 0);
    for (uint32_t s = 0; s < emesh_.solid_count; ++s)
        tree_skip_[s] = (s < solid_hidden_.size() && solid_hidden_[s]) ||
                        (s < tree_outside_.size() && tree_outside_[s]);
    rebuild_render_data();
    workshop_geometry_revision_ = geometry_rev_; // same parts, same records: still bound
}

void App::tree_apply_outside() {
    const rechner::AssemblyDocument& doc = workshop_.document();
    tree_outside_.assign(emesh_.solid_count, 0);
    tree_focus_ = false;
    if (tree_active_ != 0) {
        // Wires and anything without a component are context too.
        std::fill(tree_outside_.begin(), tree_outside_.end(), (uint8_t)1);
        for (const Id id : rechner::tree_subtree(doc, tree_active_)) {
            const auto found = tree_solids_.find(id);
            if (found == tree_solids_.end()) continue;
            for (const uint32_t s : found->second)
                if (s < tree_outside_.size()) tree_outside_[s] = 0;
        }
        tree_focus_ = std::find(tree_outside_.begin(), tree_outside_.end(), (uint8_t)1) !=
                      tree_outside_.end();
    }
    tree_rebuild();
}

std::vector<uint32_t> App::tree_component_solids(Id id) const {
    std::vector<uint32_t> out;
    for (const Id member : rechner::tree_subtree(workshop_.document(), id)) {
        const auto found = tree_solids_.find(member);
        if (found != tree_solids_.end())
            out.insert(out.end(), found->second.begin(), found->second.end());
    }
    return out;
}

// A component whose geometry is "part.carbon-part#F<id>" was made here: its
// feature list is the other half of the same model. Null when it was not, or
// when the file cannot be read.
const sketch::Part* App::tree_made_from(Id id, uint32_t* body_feature) {
    const rechner::AssemblyDocument& doc = workshop_.document();
    const rechner::ComponentInstance* item = doc.instance(id);
    const rechner::ComponentDefinition* definition = item ? doc.definition(item->definition_key) : nullptr;
    if (!definition) return nullptr;
    const std::string& uri = definition->geometry.uri;
    const size_t hash = uri.rfind("#F");
    if (hash == std::string::npos || uri.find(".carbon-part") == std::string::npos) return nullptr;
    char* tail = nullptr;
    const unsigned long feature = std::strtoul(uri.c_str() + hash + 2, &tail, 10);
    if (!feature || !tail || *tail) return nullptr;
    std::filesystem::path path(uri.substr(0, hash));
    if (path.is_relative())
        path = std::filesystem::path(workshop_.source_path()).parent_path() / path;
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(path, ec);
    if (ec) return nullptr;
    const long long stamp = (long long)written.time_since_epoch().count();
    if (tree_part_file_ != path.string() || tree_part_stamp_ != stamp) {
        sketch::Part part;
        std::string why;
        if (!sketch::load_part(path.string(), &part, &why)) return nullptr;
        tree_part_ = std::move(part);
        tree_part_file_ = path.string();
        tree_part_stamp_ = stamp;
    }
    if (body_feature) *body_feature = (uint32_t)feature;
    return &tree_part_;
}

// --- selection and activation -----------------------------------------------------

void App::tree_sync_selection() {
    const rechner::AssemblyDocument& doc = workshop_.document();
    tree_sel_.erase(std::remove_if(tree_sel_.begin(), tree_sel_.end(),
                                   [&](Id id) { return !doc.instance(id); }),
                    tree_sel_.end());
    sel_kind_ = EditMode::Object;
    sel_.clear();
    for (const Id id : tree_sel_) {
        // What it carries first, the component's own bodies last: the
        // selection panel reads its facts from the newest entry.
        std::vector<uint32_t> solids = tree_component_solids(id);
        std::reverse(solids.begin(), solids.end());
        for (const uint32_t s : solids)
            if (!(s < solid_hidden_.size() && solid_hidden_[s])) sel_.push_back(s);
    }
    ++selection_epoch_;
}

void App::tree_select(Id id, bool add) {
    const rechner::AssemblyDocument& doc = workshop_.document();
    const rechner::ComponentInstance* item = doc.instance(id);
    if (!item) return;
    // A row anywhere in the tree can be selected; one outside the active
    // component takes the focus back out to the assembly first.
    if (!rechner::tree_inside(doc, id, tree_active_) || id == tree_active_) {
        tree_active_ = 0;
        tree_apply_outside();
    }
    if (!add) tree_sel_.clear();
    const auto found = std::find(tree_sel_.begin(), tree_sel_.end(), id);
    if (found != tree_sel_.end()) {
        if (add) tree_sel_.erase(found);
    } else {
        tree_sel_.push_back(id);
    }
    for (const Id above : rechner::tree_path(doc, id))
        if (above != id) tree_view_.open.insert(above);
    tree_sync_selection();

    if (tree_sel_.size() != 1) {
        hint_ = tree_sel_.empty() ? std::string() : std::to_string(tree_sel_.size()) + " COMPONENTS";
        return;
    }
    const std::string holder = item->parent_instance
                                   ? upper_text(rechner::tree_label(doc, item->parent_instance))
                                   : upper_text(doc.name);
    hint_ = upper_text(rechner::tree_label(doc, id)) + " \xC2\xB7 ";
    if (item->hold.kind == HoldKind::Rigid) {
        hint_ += "RIGID IN " + holder + " \xC2\xB7 ENTER GOES IN \xC2\xB7 J HOLDS IT DIFFERENTLY";
    } else {
        hint_ += std::string(rechner::hold_word(item->hold.kind)) + " IN " + holder + " AT " +
                 plain(item->hold.position) + " " + rechner::hold_unit(item->hold.kind) +
                 " \xC2\xB7 TYPE A VALUE, ENTER";
    }
}

void App::tree_activate(Id id) {
    const rechner::AssemblyDocument& doc = workshop_.document();
    if (id != 0 && !doc.instance(id)) return;
    tree_active_ = id;
    tree_sel_.clear();
    sel_.clear();
    tree_tool_ = TreeTool::None;
    numbuf_.clear();
    for (const Id above : rechner::tree_path(doc, id)) tree_view_.open.insert(above);
    tree_apply_outside();
    hint_ = id ? "ACTIVE: " + upper_text(rechner::tree_label(doc, id)) +
                     " \xC2\xB7 THE REST IS CONTEXT \xC2\xB7 ESC GOES BACK OUT"
               : "ACTIVE: " + upper_text(doc.name);
}

Id App::tree_value_target() const {
    if (!workshop_bound_ || tree_tool_ != TreeTool::None || tree_sel_.size() != 1) return 0;
    const rechner::ComponentInstance* item = workshop_.document().instance(tree_sel_[0]);
    return item && item->hold.kind != HoldKind::Rigid ? item->id : 0;
}

// --- edits ---------------------------------------------------------------------

bool App::tree_edit(const std::function<bool(rechner::AssemblyDocument&, std::string*)>& edit,
                    const std::string& ok_hint) {
    if (!workshop_bound_) return false;
    if (transform_active()) {
        hint_ = "FINISH OR CANCEL THE ACTIVE COMMAND FIRST";
        return false;
    }
    rechner::AssemblyDocument candidate = workshop_.document();
    std::string why;
    if (!edit(candidate, &why)) {
        hint_ = upper_text(why) + " \xE2\x80\x94 NOT APPLIED";
        return false;
    }
    const rechner::ValidationResult check = candidate.validate();
    if (!check.ok()) {
        hint_ = upper_text(check.summary()) + " \xE2\x80\x94 NOT APPLIED";
        return false;
    }

    // Where every drawn component was, and where the records now put it.
    const rechner::AssemblyDocument& before = workshop_.document();
    std::vector<glm::dmat4> deltas;
    std::vector<int> solid_delta(emesh_.solid_count, -1);
    for (const auto& [id, solids] : tree_solids_) {
        rechner::Pose was, now;
        if (!before.world_pose(id, &was) || !candidate.world_pose(id, &now)) continue;
        const glm::dmat4 delta = matrix(now) * glm::inverse(matrix(was));
        double off = 0.0;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) off = std::max(off, std::abs(delta[c][r] - (c == r ? 1.0 : 0.0)));
        if (off < 1e-9) continue;
        deltas.push_back(delta);
        for (const uint32_t s : solids)
            if (s < solid_delta.size()) solid_delta[s] = (int)deltas.size() - 1;
    }

    backup_ = emesh_;
    push_undo(); // the mesh and the still-unedited records: one step back
    workshop_.commit_tree(std::move(candidate));

    if (!deltas.empty()) {
        std::vector<uint8_t> done(emesh_.pos.size(), 0);
        for (size_t t = 0; t < emesh_.tris.size(); ++t) {
            const uint32_t s = t < emesh_.tri_solid.size() ? emesh_.tri_solid[t] : 0;
            const int d = s < solid_delta.size() ? solid_delta[s] : -1;
            if (d < 0) continue;
            for (int k = 0; k < 3; ++k) {
                const uint32_t v = emesh_.tris[t][k];
                if (v >= done.size() || done[v]) continue;
                done[v] = 1;
                emesh_.pos[v] = glm::vec3(deltas[d] * glm::dvec4(glm::dvec3(emesh_.pos[v]), 1.0));
            }
        }
        for (EditMesh::Face& face : emesh_.faces) {
            const int d = face.solid < solid_delta.size() ? solid_delta[face.solid] : -1;
            if (d < 0) continue;
            face.center = glm::vec3(deltas[d] * glm::dvec4(glm::dvec3(face.center), 1.0));
            face.normal = glm::normalize(glm::vec3(glm::dmat3(deltas[d]) * glm::dvec3(face.normal)));
        }
        emesh_.recompute_bounds();
    }

    if (tree_active_ && !workshop_.document().instance(tree_active_)) tree_active_ = 0;
    tree_apply_outside(); // rebuilds the render data and stays bound
    tree_sync_selection();
    hint_ = ok_hint;
    return true;
}

bool App::tree_visible(Id id) const {
    const std::vector<uint32_t> solids = tree_component_solids(id);
    if (solids.empty()) return true;
    for (const uint32_t s : solids)
        if (!(s < solid_hidden_.size() && solid_hidden_[s])) return true;
    return false;
}

void App::tree_set_visible(const std::vector<Id>& ids, bool visible) {
    if (!workshop_bound_) return;
    solid_hidden_.resize(emesh_.solid_count, 0);
    solid_locked_.resize(emesh_.solid_count, 0);
    for (const Id id : ids)
        for (const uint32_t s : tree_component_solids(id))
            if (s < solid_hidden_.size()) solid_hidden_[s] = visible ? 0 : 1;
    tree_rebuild();
    tree_sync_selection();
}

// --- the HOLD tool -----------------------------------------------------------------

void App::tree_start_hold() {
    if (!workshop_bound_ || transform_active()) return;
    tree_tool_ = TreeTool::HoldPart;
    tree_hold_part_ = tree_hold_holder_ = 0;
    tree_hold_kind_ = HoldKind::Rigid;
    numbuf_.clear();
    hint_ = "HOLD: CLICK A FLAT FACE ON THE PART THAT MOVES \xC2\xB7 ITS CENTRE AND NORMAL BECOME THE AXIS";
}

bool App::tree_commit_hold() {
    if (tree_tool_ != TreeTool::HoldKind) return false;
    const rechner::AssemblyDocument& doc = workshop_.document();
    const Id part = tree_hold_part_, holder = tree_hold_holder_;
    const HoldKind kind = tree_hold_kind_;
    const glm::dvec3 origin = tree_hold_origin_, axis = tree_hold_axis_;
    const std::string name = upper_text(rechner::tree_label(doc, part));
    const std::string in = holder ? upper_text(rechner::tree_label(doc, holder)) : upper_text(doc.name);
    tree_tool_ = TreeTool::None;
    const bool ok = tree_edit(
        [=](rechner::AssemblyDocument& candidate, std::string* error) {
            return rechner::tree_reparent(&candidate, part, holder, error) &&
                   rechner::tree_hold(&candidate, part, kind, origin, axis, error);
        },
        name + " \xC2\xB7 " + rechner::hold_word(kind) + " IN " + in +
            (kind == HoldKind::Rigid ? "" : " \xC2\xB7 TYPE A VALUE, ENTER"));
    if (ok) {
        const std::string keep = hint_;
        tree_select(part, false);
        hint_ = keep;
    }
    return ok;
}

bool App::tree_click(bool shift) {
    if (!workshop_bound_) return false;
    const rechner::AssemblyDocument& doc = workshop_.document();

    if (tree_tool_ == TreeTool::HoldPart) {
        const int face = pick(EditMode::Face);
        if (face < 0 || (uint32_t)face >= emesh_.faces.size()) {
            hint_ = "HOLD: CLICK A FLAT FACE ON THE PART THAT MOVES";
            return true;
        }
        const EditMesh::Face& f = emesh_.faces[face];
        if (!f.planar) {
            hint_ = "THAT FACE IS NOT FLAT \xC2\xB7 PICK A FLAT ONE: ITS NORMAL IS THE AXIS";
            return true;
        }
        const Id part = rechner::tree_step_toward(doc, tree_active_, workshop_.solid_instance(f.solid));
        if (!part) return true;
        tree_hold_part_ = part;
        tree_hold_origin_ = glm::dvec3(f.center);
        tree_hold_axis_ = glm::normalize(glm::dvec3(f.normal));
        tree_tool_ = TreeTool::HoldHolder;
        tree_sel_.assign(1, part);
        tree_sync_selection();
        hint_ = "HOLD " + upper_text(rechner::tree_label(doc, part)) +
                ": CLICK WHAT HOLDS IT \xC2\xB7 EMPTY SPACE = " +
                (tree_active_ ? upper_text(rechner::tree_label(doc, tree_active_)) : upper_text(doc.name));
        return true;
    }
    if (tree_tool_ == TreeTool::HoldHolder) {
        const int solid = pick(EditMode::Object);
        Id holder = tree_active_;
        if (solid >= 0) {
            const Id hit = rechner::tree_step_toward(doc, tree_active_, workshop_.solid_instance((uint32_t)solid));
            if (hit == tree_hold_part_) {
                hint_ = "A PART CANNOT HOLD ITSELF \xC2\xB7 CLICK ANOTHER PART OR EMPTY SPACE";
                return true;
            }
            if (hit) holder = hit;
        }
        tree_hold_holder_ = holder;
        tree_tool_ = TreeTool::HoldKind;
        const rechner::ComponentInstance* item = doc.instance(tree_hold_part_);
        tree_hold_kind_ = item ? item->hold.kind : HoldKind::Rigid;
        hint_ = "HOW IS IT HELD: RIGID / REVOLUTE / SLIDER \xC2\xB7 TAB CYCLES \xC2\xB7 ENTER";
        return true;
    }
    if (tree_tool_ == TreeTool::HoldKind) return true; // the chips decide

    const int solid = pick(EditMode::Object);
    if (solid < 0) {
        if (!shift && !tree_sel_.empty()) {
            tree_sel_.clear();
            sel_.clear();
            hint_.clear();
        }
        return true;
    }
    const Id hit = rechner::tree_step_toward(doc, tree_active_, workshop_.solid_instance((uint32_t)solid));
    if (!hit) return true;
    const double now = glfwGetTime();
    const bool twice = !shift && hit == tree_click_id_ && now - tree_click_time_ < 0.4;
    tree_click_id_ = hit;
    tree_click_time_ = now;
    if (twice) tree_activate(hit);
    else tree_select(hit, shift);
    return true;
}

bool App::tree_key(int key, int mods) {
    if (!workshop_bound_ || cmd_ != Cmd::None) return false;
    if (key == GLFW_KEY_J && mods == 0) {
        tree_start_hold();
        return true;
    }
    if (key == GLFW_KEY_TAB && tree_tool_ == TreeTool::HoldKind) {
        int at = 0;
        for (int i = 0; i < 3; ++i)
            if (kHoldKinds[i] == tree_hold_kind_) at = i;
        tree_hold_kind_ = kHoldKinds[(at + ((mods & GLFW_MOD_SHIFT) ? 2 : 1)) % 3];
        return true;
    }
    return false;
}

bool App::tree_enter() {
    if (!workshop_bound_ || cmd_ != Cmd::None) return false;
    if (tree_tool_ == TreeTool::HoldKind) {
        tree_commit_hold();
        return true;
    }
    if (tree_tool_ != TreeTool::None) return true; // still picking
    if (const Id target = tree_value_target(); target && !numbuf_.empty()) {
        char* end = nullptr;
        const double value = std::strtod(numbuf_.c_str(), &end);
        const bool parsed = end && *end == '\0';
        numbuf_.clear();
        if (!parsed) {
            hint_ = "NOT A NUMBER";
            return true;
        }
        const rechner::AssemblyDocument& doc = workshop_.document();
        const rechner::ComponentInstance* item = doc.instance(target);
        const std::string name = upper_text(rechner::tree_label(doc, target));
        const std::string word = rechner::hold_word(item->hold.kind);
        const std::string unit = rechner::hold_unit(item->hold.kind);
        tree_edit(
            [=](rechner::AssemblyDocument& candidate, std::string* error) {
                return rechner::tree_set_position(&candidate, target, value, error);
            },
            name + " \xC2\xB7 " + word + " " + plain(value) + " " + unit);
        return true;
    }
    if (tree_sel_.size() == 1) {
        tree_activate(tree_sel_[0]);
        return true;
    }
    return false;
}

bool App::tree_escape() {
    if (!workshop_bound_) return false;
    if (!numbuf_.empty()) {
        numbuf_.clear();
        return true;
    }
    if (tree_tool_ != TreeTool::None) {
        tree_tool_ = TreeTool::None;
        hint_ = "HOLD CANCELLED";
        return true;
    }
    if (!tree_sel_.empty()) {
        tree_sel_.clear();
        sel_.clear();
        hint_.clear();
        return true;
    }
    if (tree_active_ != 0) {
        // Back out one level, and leave what we were in selected.
        const Id was = tree_active_;
        const rechner::ComponentInstance* item = workshop_.document().instance(was);
        tree_activate(item ? item->parent_instance : 0);
        tree_sel_.assign(1, was);
        tree_sync_selection();
        return true;
    }
    return false;
}

// --- drawing ---------------------------------------------------------------------

void App::draw_tree_panel() {
    using namespace theme;
    const rechner::AssemblyDocument& doc = workshop_.document();
    const float width = ImGui::GetContentRegionAvail().x;
    const float line = ImGui::GetTextLineHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto dot = [&](bool filled) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImVec2 centre(at.x + 5.0f, at.y + line * 0.5f + 1.0f);
        if (filled) dl->AddCircleFilled(centre, 3.0f, u32(INK), 12);
        else dl->AddCircle(centre, 3.0f, u32(MUTE), 12, 1.0f);
        ImGui::Dummy(ImVec2(12.0f, line));
        ImGui::SameLine(0.0f, 2.0f);
    };

    // The assembly itself: the row everything hangs from.
    {
        dot(tree_active_ == 0);
        ImGui::PushStyleColor(ImGuiCol_Text, lin(tree_active_ == 0 ? INK : MUTE));
        if (ImGui::Selectable((upper_text(doc.name) + "##root").c_str(), false,
                              ImGuiSelectableFlags_None, ImVec2(width - 16.0f, 0.0f)))
            tree_activate(0);
        ui_target("tree:root");
        ImGui::PopStyleColor();
    }

    const std::vector<rechner::TreeRow> rows = rechner::tree_rows(doc, tree_view_);
    for (const rechner::TreeRow& row : rows) {
        const bool stack = !row.stack_key.empty();
        ImGui::PushID((int)(row.instance * 2 + (stack ? 1 : 0)));
        const bool inside = rechner::tree_inside(doc, row.instance, tree_active_);
        const bool is_active = !stack && row.instance == tree_active_;
        bool selected = false, visible = false;
        for (const Id member : row.members) {
            selected = selected ||
                       std::find(tree_sel_.begin(), tree_sel_.end(), member) != tree_sel_.end();
            visible = visible || tree_visible(member);
        }

        ImGui::Dummy(ImVec2(6.0f + 12.0f * (float)(row.depth + 1), line));
        ImGui::SameLine(0.0f, 0.0f);
        if (row.has_children) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
            if (ImGui::ArrowButton("##open", row.open ? ImGuiDir_Down : ImGuiDir_Right)) {
                if (stack) {
                    if (row.open) tree_view_.open_stacks.erase(row.stack_key);
                    else tree_view_.open_stacks.insert(row.stack_key);
                } else if (row.open) {
                    tree_view_.open.erase(row.instance);
                } else {
                    tree_view_.open.insert(row.instance);
                }
            }
            ui_target("tree:open:" + std::to_string(row.instance) + (stack ? ":stack" : ""));
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
        } else {
            ImGui::Dummy(ImVec2(line, line));
        }
        ImGui::SameLine(0.0f, 3.0f);
        if (is_active) dot(true);

        const bool moves = !stack && row.hold != HoldKind::Rigid;
        const float right = moves ? 96.0f : 20.0f;
        const float label_width = std::max(40.0f, width - (ImGui::GetCursorPosX() - ImGui::GetWindowContentRegionMin().x) - right);
        ImGui::PushStyleColor(ImGuiCol_Text, lin(!visible || !inside ? MUTE : INK));
        if (ImGui::Selectable(upper_text(row.label).c_str(), selected,
                              ImGuiSelectableFlags_AllowOverlap, ImVec2(label_width, 0.0f))) {
            const bool shift = ImGui::GetIO().KeyShift;
            // Same rule as in the viewport: a second click on the same thing
            // within 0.4 s goes in.
            const Id key = row.instance * 2 + (stack ? 1 : 0);
            const double now = glfwGetTime();
            const bool twice = !shift && key == tree_row_click_ && now - tree_row_click_time_ < 0.4;
            tree_row_click_ = key;
            tree_row_click_time_ = now;
            if (twice) {
                if (stack) tree_view_.open_stacks.insert(row.stack_key);
                else tree_activate(row.instance);
            } else if (stack) {
                // A stack selects all of its members at once.
                const bool all = std::all_of(row.members.begin(), row.members.end(), [&](Id m) {
                    return std::find(tree_sel_.begin(), tree_sel_.end(), m) != tree_sel_.end();
                });
                if (!shift) tree_sel_.clear();
                for (const Id member : row.members) {
                    const auto found = std::find(tree_sel_.begin(), tree_sel_.end(), member);
                    if (all && shift) {
                        if (found != tree_sel_.end()) tree_sel_.erase(found);
                    } else if (found == tree_sel_.end()) {
                        tree_sel_.push_back(member);
                    }
                }
                if (!rechner::tree_inside(doc, row.instance, tree_active_)) {
                    tree_active_ = 0;
                    tree_apply_outside();
                }
                tree_sync_selection();
                hint_ = upper_text(row.label);
            } else {
                tree_select(row.instance, shift);
            }
        }
        ui_target("tree:" + std::to_string(row.instance) + (stack ? ":stack" : ""));
        ImGui::PopStyleColor();

        if (moves) {
            ImGui::SameLine(width - 110.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, lin(VIOLET));
            ImGui::Text("%s %s", row.hold == HoldKind::Slider ? "SLIDE" : "TURN", plain(row.position).c_str());
            ImGui::PopStyleColor();
        }
        ImGui::SameLine(width - 14.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, lin(visible ? MUTE : BG_HOVER));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(1.0f, 0.0f));
        if (ImGui::SmallButton(visible ? "O" : "-")) tree_set_visible(row.members, !visible);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(visible ? "hide" : "show");
        ui_target("tree:eye:" + std::to_string(row.instance) + (stack ? ":stack" : ""));
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        ImGui::PopID();

        // A made part that is active lists how it was made: the features of
        // its body in the .carbon-part, in order.
        uint32_t body = 0;
        const sketch::Part* part = is_active ? tree_made_from(row.instance, &body) : nullptr;
        if (!part) continue;
        for (const sketch::Feature& feature : part->features) {
            const uint32_t owner = feature.mode == sketch::FeatureMode::NewBody
                                       ? feature.id
                                       : feature.targets.empty() ? 0 : feature.targets.front().feature;
            if (owner != body) continue;
            int holes = 0;
            for (const sketch::Entity& entity : feature.sketch.entities)
                if (!entity.construction && entity.kind != sketch::EntityKind::Line) ++holes;
            ImGui::Dummy(ImVec2(6.0f + 12.0f * (float)(row.depth + 2) + line, line));
            ImGui::SameLine(0.0f, 3.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, lin(MUTE));
            std::string text = "F" + std::to_string(feature.id) + " " + upper_text(feature.name);
            if (holes > 1) text += " x " + std::to_string(holes);
            {
                // The name gives way to the depth column instead of running under it.
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const float right_edge = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMin().x + width - 102.0f;
                ImGui::PushClipRect(at, ImVec2(right_edge, at.y + line + 2.0f), true);
                ImGui::TextUnformatted(text.c_str());
                ImGui::PopClipRect();
            }
            ImGui::SameLine(width - 96.0f);
            const char* word = feature.mode == sketch::FeatureMode::NewBody ? "NEW"
                               : feature.mode == sketch::FeatureMode::Cut ? "CUT"
                               : feature.mode == sketch::FeatureMode::Add ? "ADD" : "INT";
            if (feature.through) ImGui::Text("%s THROUGH", word);
            else ImGui::Text("%s %s", word, plain(std::abs(feature.distance)).c_str());
            ImGui::PopStyleColor();
        }
    }
}

void App::draw_tree_overlay() {
    using namespace theme;
    if (!workshop_bound_) return;
    const rechner::AssemblyDocument& doc = workshop_.document();
    ImDrawList* fg = ImGui::GetForegroundDrawList();

    // A link is drawn where it is: a dot at its origin and its axis.
    const auto link_glyph = [&](const glm::dvec3& origin, const glm::dvec3& axis, HoldKind kind) {
        const float reach = std::max(scene_radius_ * 0.18f, 1e-3f);
        glm::vec2 o, a, b;
        if (!project(last_vp_, last_viewport_, glm::vec3(origin), &o) ||
            !project(last_vp_, last_viewport_, glm::vec3(origin - axis * (double)reach), &a) ||
            !project(last_vp_, last_viewport_, glm::vec3(origin + axis * (double)reach), &b))
            return;
        const ImU32 ink = u32(VIOLET);
        if (kind != HoldKind::Rigid) {
            fg->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), u32(BG_CANVAS), 3.5f);
            fg->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), ink, 1.5f);
        }
        if (kind == HoldKind::Revolute) fg->AddCircle(ImVec2(o.x, o.y), 9.0f, ink, 24, 1.5f);
        if (kind == HoldKind::Slider) {
            // arrowheads at both ends: it runs along this line
            const glm::vec2 d = glm::normalize(b - a + glm::vec2(1e-4f));
            const glm::vec2 n(-d.y, d.x);
            for (const glm::vec2& tip : {a, b}) {
                const glm::vec2 back = tip == a ? d : -d;
                fg->AddTriangleFilled(ImVec2(tip.x, tip.y),
                                      ImVec2(tip.x + back.x * 9.0f + n.x * 4.0f, tip.y + back.y * 9.0f + n.y * 4.0f),
                                      ImVec2(tip.x + back.x * 9.0f - n.x * 4.0f, tip.y + back.y * 9.0f - n.y * 4.0f), ink);
            }
        }
        fg->AddCircleFilled(ImVec2(o.x, o.y), 4.5f, u32(BG_CANVAS), 16);
        fg->AddCircleFilled(ImVec2(o.x, o.y), 3.0f, ink, 16);
    };
    if (tree_tool_ == TreeTool::HoldHolder || tree_tool_ == TreeTool::HoldKind) {
        link_glyph(tree_hold_origin_, tree_hold_axis_,
                   tree_tool_ == TreeTool::HoldKind ? tree_hold_kind_ : HoldKind::Slider);
    } else {
        for (const Id id : tree_sel_) {
            glm::dvec3 origin, axis;
            const rechner::ComponentInstance* item = doc.instance(id);
            if (item && rechner::tree_hold_world(doc, id, &origin, &axis))
                link_glyph(origin, axis, item->hold.kind);
        }
    }

    // One strip states where you are and how the selected part is held.
    const Id one = tree_sel_.size() == 1 ? tree_sel_[0] : 0;
    if (tree_active_ == 0 && !one && tree_tool_ == TreeTool::None) return;

    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;
    const auto chip = [&](const char* label, bool active) {
        ImGui::PushStyleColor(ImGuiCol_Button, lin(active ? BG_HOVER : BG_RAISED));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, lin(BG_HOVER));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, lin(BG_HOVER));
        ImGui::PushStyleColor(ImGuiCol_Text, lin(active ? INK : MUTE));
        const bool clicked = ImGui::Button(label);
        ImGui::PopStyleColor(4);
        return clicked;
    };
    ImGui::SetNextWindowPos(ImVec2(ui_.sidebar_width() + 12.0f, ui_.menu_height() + 44.0f),
                            ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 3.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 3.0f));
    ImGui::Begin("##tree_strip", nullptr, flags);

    // The path: every word is a way back.
    {
        Id go = rechner::kInvalidId;
        bool went = false;
        if (chip((upper_text(doc.name) + "##crumb0").c_str(), tree_active_ == 0)) went = true;
        ui_target("crumb:0");
        for (const Id step : rechner::tree_path(doc, tree_active_)) {
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled(">");
            ImGui::SameLine(0.0f, 4.0f);
            if (chip((upper_text(rechner::tree_label(doc, step)) + "##crumb" + std::to_string(step)).c_str(),
                     step == tree_active_)) {
                go = step;
                went = true;
            }
            ui_target("crumb:" + std::to_string(step));
        }
        if (went && go != tree_active_) {
            ImGui::End();
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor();
            tree_activate(go);
            return;
        }
    }

    if (tree_tool_ == TreeTool::HoldKind) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("HOLD %s IN %s AS", upper_text(rechner::tree_label(doc, tree_hold_part_)).c_str(),
                            tree_hold_holder_ ? upper_text(rechner::tree_label(doc, tree_hold_holder_)).c_str()
                                              : upper_text(doc.name).c_str());
        bool commit = false;
        for (int i = 0; i < 3; ++i) {
            ImGui::SameLine(0.0f, i == 0 ? 8.0f : 2.0f);
            if (chip(rechner::hold_word(kHoldKinds[i]), tree_hold_kind_ == kHoldKinds[i])) {
                // A second click on the chosen word commits, like Enter.
                commit = tree_hold_kind_ == kHoldKinds[i];
                tree_hold_kind_ = kHoldKinds[i];
            }
            ui_target(std::string("hold:") + rechner::to_string(kHoldKinds[i]));
        }
        ImGui::SameLine(0.0f, 10.0f);
        if (chip("ENTER", false)) commit = true;
        ui_target("hold:commit");
        if (commit) {
            ImGui::End();
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor();
            tree_commit_hold();
            return;
        }
    } else if (tree_tool_ != TreeTool::None) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled(tree_tool_ == TreeTool::HoldPart ? "HOLD: THE PART THAT MOVES" : "HOLD: WHAT HOLDS IT");
    } else if (one) {
        const rechner::ComponentInstance* item = doc.instance(one);
        if (item) {
            const std::string holder = item->parent_instance
                                           ? upper_text(rechner::tree_label(doc, item->parent_instance))
                                           : upper_text(doc.name);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(upper_text(rechner::tree_label(doc, one)).c_str());
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, lin(item->hold.kind == HoldKind::Rigid ? MUTE : VIOLET));
            ImGui::TextUnformatted(rechner::hold_word(item->hold.kind));
            ImGui::PopStyleColor();
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::TextDisabled("IN %s", holder.c_str());

            if (item->hold.kind != HoldKind::Rigid) {
                // The cells follow the record, except while one is being typed in.
                if (tree_cell_for_ != one || tree_cell_rev_ != workshop_.record_revision()) {
                    std::snprintf(tree_cell_[0], sizeof tree_cell_[0], "%s", plain(item->hold.position).c_str());
                    std::snprintf(tree_cell_[1], sizeof tree_cell_[1], "%s",
                                  item->hold.limited ? plain(item->hold.lower).c_str() : "");
                    std::snprintf(tree_cell_[2], sizeof tree_cell_[2], "%s",
                                  item->hold.limited ? plain(item->hold.upper).c_str() : "");
                    tree_cell_for_ = one;
                    tree_cell_rev_ = workshop_.record_revision();
                }
                const std::string name = upper_text(rechner::tree_label(doc, one));
                const std::string word = rechner::hold_word(item->hold.kind);
                const char* unit = rechner::hold_unit(item->hold.kind);
                bool set_value = false, set_limit = false;
                ImGui::SameLine(0.0f, 12.0f);
                if (!numbuf_.empty()) {
                    ImGui::PushStyleColor(ImGuiCol_Text, lin(ORANGE));
                    ImGui::Text("%s_", numbuf_.c_str());
                    ImGui::PopStyleColor();
                } else {
                    ImGui::SetNextItemWidth(70.0f);
                    set_value = ImGui::InputText("##tree_value", tree_cell_[0], sizeof tree_cell_[0],
                                                 ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsDecimal);
                    ui_target("link:value");
                }
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::TextDisabled("%s", unit);
                ImGui::SameLine(0.0f, 12.0f);
                ImGui::TextDisabled("FROM");
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::SetNextItemWidth(58.0f);
                set_limit |= ImGui::InputText("##tree_lower", tree_cell_[1], sizeof tree_cell_[1],
                                              ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsDecimal);
                ui_target("link:lower");
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::TextDisabled("TO");
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::SetNextItemWidth(58.0f);
                set_limit |= ImGui::InputText("##tree_upper", tree_cell_[2], sizeof tree_cell_[2],
                                              ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsDecimal);
                ui_target("link:upper");
                if (set_value || set_limit) {
                    const std::string value_text = tree_cell_[0], lower_text = tree_cell_[1], upper_cell = tree_cell_[2];
                    ImGui::End();
                    ImGui::PopStyleVar(3);
                    ImGui::PopStyleColor();
                    if (!set_value && lower_text.empty() != upper_cell.empty()) {
                        hint_ = "A RANGE NEEDS BOTH ENDS: FROM AND TO";
                        return;
                    }
                    tree_cell_for_ = 0; // re-read the record after the edit, accepted or refused
                    if (set_value) {
                        const double value = std::atof(value_text.c_str());
                        tree_edit([=](rechner::AssemblyDocument& candidate, std::string* error) {
                                      return rechner::tree_set_position(&candidate, one, value, error);
                                  },
                                  name + " \xC2\xB7 " + word + " " + plain(value) + " " + unit);
                    } else {
                        const bool limited = !lower_text.empty() || !upper_cell.empty();
                        const double lower = std::atof(lower_text.c_str()), upper = std::atof(upper_cell.c_str());
                        tree_edit([=](rechner::AssemblyDocument& candidate, std::string* error) {
                                      return rechner::tree_set_limit(&candidate, one, limited, lower, upper, error);
                                  },
                                  limited ? name + " \xC2\xB7 FROM " + plain(lower) + " TO " + plain(upper) + " " + unit
                                          : name + " \xC2\xB7 NO LIMITS");
                    }
                    return;
                }
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
}

// --- automation -----------------------------------------------------------------

alu::JValue App::tree_status_json() {
    using J = alu::JValue;
    J out = J::make_object();
    out.set("bound", J::of(workshop_bound_));
    if (!workshop_bound_) return out;
    const rechner::AssemblyDocument& doc = workshop_.document();
    out.set("name", J::of(doc.name));
    out.set("active", J::of((double)tree_active_));
    J path = J::make_array();
    for (const Id step : rechner::tree_path(doc, tree_active_)) path.push(J::of(rechner::tree_label(doc, step)));
    out.set("path", std::move(path));
    J selected = J::make_array();
    for (const Id id : tree_sel_) selected.push(J::of((double)id));
    out.set("selected", std::move(selected));
    const char* tools[] = {"none", "hold_part", "hold_holder", "hold_kind"};
    out.set("tool", J::of(tools[(int)tree_tool_]));
    out.set("focus", J::of(tree_focus_));
    J rows = J::make_array();
    for (const rechner::TreeRow& row : rechner::tree_rows(doc, tree_view_)) {
        J r = J::make_object();
        r.set("instance", J::of((double)row.instance));
        J members = J::make_array();
        bool visible = false;
        for (const Id member : row.members) {
            members.push(J::of((double)member));
            visible = visible || tree_visible(member);
        }
        r.set("members", std::move(members));
        r.set("label", J::of(row.label));
        r.set("depth", J::of((double)row.depth));
        r.set("stack", J::of(!row.stack_key.empty()));
        r.set("stack_key", J::of(row.stack_key));
        r.set("group", J::of(row.group));
        r.set("has_children", J::of(row.has_children));
        r.set("open", J::of(row.open));
        r.set("visible", J::of(visible));
        r.set("inside_active", J::of(rechner::tree_inside(doc, row.instance, tree_active_)));
        r.set("hold", J::of(rechner::to_string(row.hold)));
        r.set("position", J::of(row.position));
        r.set("limited", J::of(row.limited));
        r.set("lower", J::of(row.lower));
        r.set("upper", J::of(row.upper));
        rows.push(std::move(r));
    }
    out.set("rows", std::move(rows));
    // The active component, if it was made here: the features of its body.
    uint32_t body = 0;
    if (const sketch::Part* part = tree_made_from(tree_active_, &body)) {
        J made = J::make_object();
        made.set("part", J::of(std::filesystem::path(tree_part_file_).filename().string()));
        made.set("body_feature", J::of((double)body));
        J features = J::make_array();
        for (const sketch::Feature& feature : part->features) {
            const uint32_t owner = feature.mode == sketch::FeatureMode::NewBody
                                       ? feature.id
                                       : feature.targets.empty() ? 0 : feature.targets.front().feature;
            if (owner != body) continue;
            J f = J::make_object();
            f.set("id", J::of((double)feature.id));
            f.set("name", J::of(feature.name));
            f.set("mode", J::of(sketch::mode_word(feature.mode)));
            f.set("through", J::of(feature.through));
            f.set("distance", J::of(feature.distance));
            features.push(std::move(f));
        }
        made.set("features", std::move(features));
        out.set("made", std::move(made));
    }
    J targets = J::make_object();
    std::set<std::string> named;
    for (const auto& [name, where] : ui_targets_) {
        if (!named.insert(name).second) continue;
        J at = J::make_array();
        at.push(J::of((double)where.x));
        at.push(J::of((double)where.y));
        targets.set(name, std::move(at));
    }
    out.set("targets", std::move(targets));
    return out;
}

} // namespace photon
