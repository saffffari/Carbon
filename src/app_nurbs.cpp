#include "app.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>

#include <algorithm>

namespace photon {

void App::nurbs_capture_undo() {
    if (nurbs_geometry_revision_ != geometry_rev_) nurbs_state_.solid = EditMesh::kNone;
    // Called after the mesh undo entry exists. Document opens can clear that
    // stack; trim stale native entries so the histories stay in lockstep.
    while (!nurbs_undo_.empty() && nurbs_undo_.size() >= undo_stack_.size())
        nurbs_undo_.erase(nurbs_undo_.begin());
    nurbs_undo_.push_back(nurbs_state_);
    if (nurbs_undo_.size() > 32) nurbs_undo_.erase(nurbs_undo_.begin());
    nurbs_redo_.clear();
}

void App::nurbs_restore_undo(bool redo) {
    // Undo may be invoked with the entire UI hidden. Never capture a stale
    // pole-to-mesh binding merely because the panel has not drawn yet.
    if (nurbs_geometry_revision_ != geometry_rev_) nurbs_state_.solid = EditMesh::kNone;
    auto& from = redo ? nurbs_redo_ : nurbs_undo_;
    auto& to = redo ? nurbs_undo_ : nurbs_redo_;
    if (from.empty()) return;
    to.push_back(nurbs_state_);
    nurbs_state_ = std::move(from.back());
    from.pop_back();
    nurbs_panel_.restore_surface(nurbs_state_.surface, nurbs_state_.active);
}

void App::nurbs_finish_restore() {
    nurbs_geometry_revision_ = geometry_rev_;
}

bool App::publish_nurbs(bool new_surface, const std::string& source) {
    if (transform_active()) {
        nurbs_panel_.status = "FINISH OR CANCEL THE ACTIVE COMMAND FIRST";
        return false;
    }
    Mesh display;
    if (!nurbs::tessellate(nurbs_panel_.surface, 32, 32, &display, &nurbs_panel_.status)) return false;
    EditMesh derived = EditMesh::from_mesh(display);
    if (derived.empty() || derived.solid_count != 1) {
        nurbs_panel_.status = "SURFACE DISPLAY MUST FORM ONE CONNECTED PATCH";
        return false;
    }
    const bool replace = !new_surface && nurbs_state_.solid != EditMesh::kNone &&
                         nurbs_geometry_revision_ == geometry_rev_;
    const uint32_t solid = replace ? nurbs_state_.solid : emesh_.solid_count;
    EditMesh next = emesh_;
    if (replace) next.delete_solids({solid}); // preserves all other persistent body IDs
    std::vector<uint32_t> face_seeds = next.tri_face;
    const uint32_t base = uint32_t(next.pos.size());
    next.pos.insert(next.pos.end(), derived.pos.begin(), derived.pos.end());
    for (const auto& t : derived.tris) next.tris.push_back(t + glm::uvec3(base));
    next.tri_solid.insert(next.tri_solid.end(), derived.tris.size(), solid);
    next.tri_material.insert(next.tri_material.end(), derived.tri_material.begin(), derived.tri_material.end());
    face_seeds.insert(face_seeds.end(), derived.tris.size(), EditMesh::kNone);
    next.rebuild_topology(30.0f, &face_seeds);

    backup_ = emesh_;
    push_undo(); // captures the previous native revision as well as its display mesh
    emesh_ = std::move(next);
    if (current_path_.empty()) {
        current_path_ = "untitled.stl";
        file_name_ = "NURBS SURFACE";
    }
    nurbs_state_ = {nurbs_panel_.surface, true, solid,
                    source.empty() && replace ? nurbs_state_.source : source};
    if (!source.empty()) import_src_.push_back({solid, source});
    sel_kind_ = edit_mode_ = EditMode::Object;
    sel_.assign(1, solid); hover_ = -1;
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid(); rebuild_render_data();
    nurbs_geometry_revision_ = geometry_rev_;
    if (!replace) refit_selection();
    hint_ = "NURBS PATCH UPDATED - DISPLAY IS AN OPEN SURFACE MESH";
    nurbs_panel_.status = hint_;
    return true;
}

bool App::open_nurbs(const std::string& path) {
    if (transform_active()) { hint_ = "FINISH OR CANCEL THE ACTIVE COMMAND FIRST"; return false; }
    NurbsPanel previous = nurbs_panel_;
    if (!nurbs_panel_.open_file(path, &hint_)) return false;
    if (!publish_nurbs(true, path)) { nurbs_panel_ = std::move(previous); return false; }
    nurbs_open_ = true;
    return true;
}

void App::draw_nurbs_editor() {
    if (nurbs_state_.solid != EditMesh::kNone && nurbs_geometry_revision_ != geometry_rev_) {
        // A mesh edit, deletion or document replacement may invalidate its
        // relationship to the authored poles. Never overwrite those user edits.
        nurbs_state_.solid = EditMesh::kNone;
        nurbs_panel_.status = "DISPLAY MESH EDITED: NATIVE POLES KEPT; NEXT APPLY CREATES A NEW PATCH";
    }
    if (!nurbs_open_) return;
    const auto event = nurbs_panel_.draw(&nurbs_open_);
    if (event.changed && !publish_nurbs(event.new_surface, event.source_path)) {
        const std::string error = nurbs_panel_.status;
        nurbs_panel_.restore_surface(nurbs_state_.surface, nurbs_state_.active);
        nurbs_panel_.status = error;
    }
    if (nurbs_state_.solid != EditMesh::kNone && nurbs_geometry_revision_ == geometry_rev_)
        nurbs_panel_.draw_control_net(ImGui::GetBackgroundDrawList(), last_vp_, last_viewport_);
}

bool App::pick_nurbs_control() {
    if (!nurbs_open_ || transform_active() || nurbs_state_.solid == EditMesh::kNone ||
        nurbs_geometry_revision_ != geometry_rev_) return false;
    double mx, my;
    glfwGetCursorPos(window_, &mx, &my);
    return nurbs_panel_.pick_control(last_vp_, last_viewport_, glm::vec2(mx, my));
}

} // namespace photon
