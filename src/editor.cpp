// The editing half of App: selection, the modal Rhino-style commands
// (Move/Copy/Rotate/Rotate3D/Scale/Scale1D/PushPull), snapping glue, numeric
// entry, undo, and the ImGui glyph overlay. Rendering-side preview happens in
// the vertex shaders via moving-flags + the preview matrix (no re-uploads
// while dragging).
#include "trace.hpp"
#include "app.hpp"
#include "edge_loop.hpp"

#include "theme.hpp"

#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>

namespace photon {

namespace {

constexpr float kPickTolPx = 12.0f;
constexpr size_t kUndoCap = 32;

bool project_px(const glm::mat4& vp, const glm::vec2& viewport, const glm::vec3& p,
                glm::vec2* out) {
    glm::vec4 c = vp * glm::vec4(p, 1.0f);
    if (c.w <= 1e-6f) return false;
    glm::vec3 ndc = glm::vec3(c) / c.w;
    out->x = (ndc.x * 0.5f + 0.5f) * viewport.x;
    out->y = (0.5f - ndc.y * 0.5f) * viewport.y;
    return true;
}

// Scale about `o` along unit axis `a` by factor f: M = T(o) (I + (f-1) aa^T) T(-o).
glm::mat4 scale_axis(const glm::vec3& o, const glm::vec3& a, float f) {
    glm::mat3 outer = glm::outerProduct(a, a);
    glm::mat3 s = glm::mat3(1.0f) + (f - 1.0f) * outer;
    glm::mat4 M(s);
    M[3] = glm::vec4(o - s * o, 1.0f);
    return M;
}

glm::mat4 rotate_about(const glm::vec3& c, const glm::vec3& axis, float angle) {
    return glm::translate(glm::mat4(1.0f), c) * glm::rotate(glm::mat4(1.0f), angle, axis) *
           glm::translate(glm::mat4(1.0f), -c);
}

bool near_identity(const glm::mat4& m) {
    const glm::mat4 identity(1.0f);
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (std::fabs(m[c][r] - identity[c][r]) > 1e-7f) return false;
    return true;
}

// duplicate_solids() emits triangles in face/tris order. Mirror that order so
// the subsequent rebuild retains imported B-rep face and material boundaries
// on both the source objects and their copies.
std::vector<uint32_t> face_seeds_for_duplicate(const EditMesh& em,
                                               const std::vector<uint32_t>& solids) {
    if (em.tri_face.size() != em.tris.size()) return {};
    std::vector<uint8_t> take(em.solid_count, 0);
    for (uint32_t s : solids)
        if (s < take.size()) take[s] = 1;

    std::vector<uint32_t> seeds = em.tri_face;
    for (const EditMesh::Face& f : em.faces) {
        if (f.solid >= take.size() || !take[f.solid]) continue;
        for (uint32_t t : f.tris) seeds.push_back(em.tri_face[t]);
    }
    return seeds;
}

// Keep authored ids for untouched/whole-moved faces and mark only partially
// deformed faces for local region-growing. EditMesh::rebuild_topology treats
// kNone seeds as that reclassification neighborhood.
std::vector<uint32_t> face_seeds_for_transform(const EditMesh& em,
                                               const std::vector<uint32_t>& verts) {
    if (em.tri_face.size() != em.tris.size()) return {};
    std::vector<uint32_t> seeds = em.tri_face;
    std::vector<uint8_t> moving(em.pos.size(), 0);
    for (uint32_t v : verts)
        if (v < moving.size()) moving[v] = 1;

    for (const EditMesh::Face& face : em.faces) {
        bool any = false;
        bool all = true;
        for (uint32_t t : face.tris) {
            if (t >= em.tris.size()) continue;
            const glm::uvec3& tri = em.tris[t];
            for (uint32_t v : {tri.x, tri.y, tri.z}) {
                const bool moved = v < moving.size() && moving[v];
                any |= moved;
                all &= moved;
            }
        }
        if (any && !all)
            for (uint32_t t : face.tris)
                if (t < seeds.size()) seeds[t] = EditMesh::kNone;
    }
    return seeds;
}

// PushPull changes topology, but only around the pulled face. Preserve every
// pre-existing logical face and classify each new wall pair against the old
// face on its stationary boundary edge. Smooth continuations inherit that
// face seed; genuinely new/sharp walls receive a fresh seed.
std::vector<uint32_t> face_seeds_for_pushpull(const EditMesh& prepared,
                                              const EditMesh& before,
                                              const std::vector<uint8_t>& moving) {
    const size_t old_tri_count = before.tris.size();
    if (before.tri_face.size() != old_tri_count || old_tri_count > prepared.tris.size())
        return {};

    std::vector<uint32_t> seeds(prepared.tris.size(), EditMesh::kNone);
    std::copy(before.tri_face.begin(), before.tri_face.end(), seeds.begin());
    uint32_t next_seed = 0;
    for (uint32_t f : before.tri_face)
        if (f != EditMesh::kNone) next_seed = std::max(next_seed, f + 1);

    auto edge_key = [](uint32_t a, uint32_t b) {
        if (a > b) std::swap(a, b);
        return ((uint64_t)a << 32) | b;
    };
    std::unordered_map<uint64_t, uint32_t> old_edge_tri;
    old_edge_tri.reserve(old_tri_count * 2);
    for (uint32_t t = 0; t < old_tri_count; ++t) {
        const glm::uvec3& tr = prepared.tris[t];
        const uint32_t v[3] = {tr.x, tr.y, tr.z};
        for (int k = 0; k < 3; ++k)
            old_edge_tri.emplace(edge_key(v[k], v[(k + 1) % 3]), t);
    }

    const float cos_crease = std::cos(glm::radians(30.0f));
    for (size_t t = old_tri_count; t < prepared.tris.size(); t += 2) {
        if (t + 1 >= prepared.tris.size()) return {};
        uint32_t stationary[2] = {EditMesh::kNone, EditMesh::kNone};
        int stationary_count = 0;
        for (uint32_t tri : {(uint32_t)t, (uint32_t)t + 1})
            for (int k = 0; k < 3; ++k) {
                const uint32_t v = prepared.tris[tri][k];
                if (v < moving.size() && moving[v]) continue;
                if (stationary[0] == v || stationary[1] == v) continue;
                if (stationary_count < 2) stationary[stationary_count] = v;
                ++stationary_count;
            }

        uint32_t seed = next_seed++;
        if (stationary_count == 2) {
            auto it = old_edge_tri.find(edge_key(stationary[0], stationary[1]));
            if (it != old_edge_tri.end() && it->second < before.tri_face.size() &&
                glm::dot(prepared.tri_normal((uint32_t)t),
                         prepared.tri_normal(it->second)) >= cos_crease)
                seed = before.tri_face[it->second];
        }
        seeds[t] = seed;
        seeds[t + 1] = seed;
    }
    return seeds;
}

// Signed angle from va to vb around unit axis n (vectors get projected onto
// the plane perpendicular to n).
float signed_angle(glm::vec3 va, glm::vec3 vb, const glm::vec3& n) {
    va -= n * glm::dot(va, n);
    vb -= n * glm::dot(vb, n);
    float la = glm::length(va), lb = glm::length(vb);
    if (la < 1e-9f || lb < 1e-9f) return 0.0f;
    va /= la;
    vb /= lb;
    float a = std::atan2(glm::dot(glm::cross(va, vb), n), glm::dot(va, vb));
    return a;
}

} // namespace

void App::cursor_ray(glm::vec3* ro, glm::vec3* rd) const {
    double mx = 0, my = 0;
    cursor_pos(&mx, &my);
    int ww = 0, wh = 0;
    glfwGetWindowSize(window_, &ww, &wh);
    float nx = 2.0f * (float)mx / std::max(ww, 1) - 1.0f;
    float ny = 1.0f - 2.0f * (float)my / std::max(wh, 1);
    glm::mat4 inv = glm::inverse(last_vp_);
    glm::vec4 pn = inv * glm::vec4(nx, ny, 0.0f, 1.0f);
    glm::vec4 pf = inv * glm::vec4(nx, ny, 1.0f, 1.0f);
    glm::vec3 a = glm::vec3(pn) / pn.w;
    glm::vec3 b = glm::vec3(pf) / pf.w;
    *ro = a;
    *rd = glm::normalize(b - a);
}

int App::pick(EditMode mode) const {
    if (emesh_.empty()) return -1;
    double mx = 0, my = 0;
    cursor_pos(&mx, &my); // window coords == last_viewport_ space
    glm::vec2 cur((float)mx, (float)my);

    if (mode == EditMode::Object || mode == EditMode::Face) {
        glm::vec3 ro, rd;
        cursor_ray(&ro, &rd);
        EditMesh::RayHit rh;
        // In a bound assembly a ray passes through hidden parts and through
        // everything outside the active component: context is not in the way.
        const std::vector<uint8_t>* skip =
            workshop_bound_ && tree_skip_.size() == emesh_.solid_count ? &tree_skip_ : nullptr;
        if (!bvh().raycast(emesh_, ro, rd, &rh, skip)) return -1;
        uint32_t face = emesh_.tri_face[rh.tri];
        uint32_t solid = emesh_.faces[face].solid;
        if (solid < solid_hidden_.size() && (solid_hidden_[solid] || solid_locked_[solid]))
            return -1; // hidden/locked: untouchable
        return (mode == EditMode::Face) ? (int)face : (int)solid;
    }
    if (mode == EditMode::Edge) {
        int best = -1;
        float best_d = kPickTolPx;
        for (uint32_t e = 0; e < (uint32_t)emesh_.edges.size(); ++e) {
            const EditMesh::Edge& ed = emesh_.edges[e];
            if (!ed.feature) continue;
            glm::vec2 pa, pb;
            if (!project_px(last_vp_, last_viewport_, emesh_.pos[ed.v0], &pa)) continue;
            if (!project_px(last_vp_, last_viewport_, emesh_.pos[ed.v1], &pb)) continue;
            glm::vec2 ab = pb - pa;
            float len2 = glm::dot(ab, ab);
            if (len2 < 1e-6f) continue;
            float t = std::clamp(glm::dot(cur - pa, ab) / len2, 0.0f, 1.0f);
            float d = glm::length(pa + ab * t - cur);
            if (d < best_d) {
                best_d = d;
                best = (int)e;
            }
        }
        return best;
    }
    // Point mode: nearest feature vert.
    int best = -1;
    float best_d = kPickTolPx;
    for (uint32_t v : feature_verts_) {
        if (v < vert_solid_.size()) {
            uint32_t s = vert_solid_[v];
            if (s < solid_hidden_.size() && (solid_hidden_[s] || solid_locked_[s])) continue;
        }
        glm::vec2 px;
        if (!project_px(last_vp_, last_viewport_, emesh_.pos[v], &px)) continue;
        float d = glm::length(px - cur);
        if (d < best_d) {
            best_d = d;
            best = (int)v;
        }
    }
    return best;
}

void App::selection_verts(std::vector<uint32_t>* out) const {
    out->clear();
    auto blocked = [&](uint32_t solid) {
        return (solid < solid_hidden_.size() && solid_hidden_[solid]) ||
               (solid < solid_locked_.size() && solid_locked_[solid]);
    };
    switch (sel_kind_) {
        case EditMode::Object:
            for (uint32_t s : sel_) {
                if (blocked(s)) continue;
                auto v = emesh_.solid_verts(s);
                out->insert(out->end(), v.begin(), v.end());
            }
            break;
        case EditMode::Face:
            for (uint32_t f : sel_) {
                if (f >= emesh_.faces.size() || blocked(emesh_.faces[f].solid)) continue;
                auto v = emesh_.face_verts(f);
                out->insert(out->end(), v.begin(), v.end());
            }
            break;
        case EditMode::Edge:
            for (uint32_t e : sel_)
                if (e < emesh_.edges.size()) {
                    const EditMesh::Edge& edge = emesh_.edges[e];
                    const uint32_t t = edge.t0 != EditMesh::kNone ? edge.t0 : edge.t1;
                    if (t >= emesh_.tri_solid.size() || blocked(emesh_.tri_solid[t]))
                        continue;
                    out->push_back(emesh_.edges[e].v0);
                    out->push_back(emesh_.edges[e].v1);
                }
            break;
        case EditMode::Point:
            for (uint32_t v : sel_)
                if (v < vert_solid_.size() && !blocked(vert_solid_[v])) out->push_back(v);
            break;
    }
    std::sort(out->begin(), out->end());
    out->erase(std::unique(out->begin(), out->end()), out->end());
}

void App::push_undo() {
    dirty_ = true; // an edit is now only in RAM — autosave has work to do
    undo_stack_.push_back(backup_);
    // Frame records ride the stack in lockstep with their mesh revision
    // (callers mutate alu_ only AFTER push_undo, so this snapshot is pre-op).
    alu_undo_.push_back({alu_, alu_solids_});
    if (undo_stack_.size() > kUndoCap) {
        undo_stack_.erase(undo_stack_.begin());
        alu_undo_.erase(alu_undo_.begin());
    }
    redo_stack_.clear();
    alu_redo_.clear();
    // Sketch features ride the stack the same way. A committed edit that does
    // not come from the feature list (part_publish) detaches the list: the
    // snapshot keeps the attached state, so undoing the edit re-attaches it.
    part_undo_.push_back({part_, part_seed_, part_states_, part_detached_});
    if (part_undo_.size() > kUndoCap) part_undo_.erase(part_undo_.begin());
    part_redo_.clear();
    if (!part_publishing_ && !part_.empty() && !part_detached_) part_detached_ = true;
    // A bound assembly's records ride along too, so undoing a tree edit puts
    // parts and records back together, and undoing a direct edit that
    // detached the view re-binds it.
    ws_undo_.push_back(tree_snapshot());
    if (ws_undo_.size() > kUndoCap) ws_undo_.erase(ws_undo_.begin());
    ws_redo_.clear();
    // The exact timeline rides along too: emesh_ is its tessellation, and
    // the face tables that map picks to exact faces belong to that mesh.
    cad_undo_.push_back({cad_doc_, cad_ev_, cad_face_body_, cad_face_local_, cad_curves_, cad_mode_});
    if (cad_undo_.size() > kUndoCap) cad_undo_.erase(cad_undo_.begin());
    cad_redo_.clear();
    nurbs_capture_undo();
}

bool App::transform_active() const {
    return cmd_ != Cmd::None || preview_active_ || gum_.kind != 0 || gum_try_ ||
           gum_release_ || rh_.active;
}

void App::reset_transform_state() {
    cmd_ = Cmd::None;
    cmd_stage_ = 0;
    cmd_base_ = glm::vec3(0.0f);
    cmd_dir_ = glm::vec3(0.0f);
    cmd_axis_ = glm::vec3(0.0f, 0.0f, 1.0f);
    cmd_ref_ = glm::vec3(0.0f);
    cmd_value_ = 0.0f;
    rail_snap_host_ = 0;
    op_face_ = EditMesh::kNone;
    op_dval_[0] = op_dval_[1] = 0.0;
    op_count_ = 0;
    preview_active_ = false;
    preview_ = glm::mat4(1.0f);
    moving_flags_.clear();
    cmd_verts_.clear();
    numbuf_.clear();
    backup_ = EditMesh{};

    gum_ = GumballDrag{};
    gum_center_ = glm::vec3(0.0f);
    gum_valid_ = false;
    gum_try_ = false;
    gum_release_ = false;
    gum_value_ = 0.0f;
    rh_ = RailDrag{}; // a rail handle drag shares the preview machinery
    rh_try_ = false;
    rh_release_ = false;
    click_pending_ = false;
    lmb_down_ = false;
    marquee_ = false;
    marquee_finalize_ = false;
}

void App::undo() {
    if (transform_active() || undo_stack_.empty()) return;
    nurbs_restore_undo(false);
    redo_stack_.push_back(emesh_);
    emesh_ = std::move(undo_stack_.back());
    undo_stack_.pop_back();
    if (!alu_undo_.empty()) { // lockstep with the mesh revision
        alu_redo_.push_back({std::move(alu_), std::move(alu_solids_)});
        alu_ = std::move(alu_undo_.back().doc);
        alu_solids_ = std::move(alu_undo_.back().map);
        alu_undo_.pop_back();
    }
    if (!part_undo_.empty()) { // lockstep with the mesh revision
        part_redo_.push_back({std::move(part_), part_seed_, std::move(part_states_), part_detached_});
        PartRev& rev = part_undo_.back();
        part_ = std::move(rev.part);
        part_seed_ = rev.seed;
        part_states_ = std::move(rev.states);
        part_detached_ = rev.detached;
        part_undo_.pop_back();
        sketch_clear(); // a sketch pinned to the newer revision is meaningless
    }
    WsRev ws_rev;
    if (!ws_undo_.empty()) { // lockstep with the mesh revision
        ws_redo_.push_back(tree_snapshot());
        ws_rev = ws_undo_.back();
        ws_undo_.pop_back();
    }
    if (!cad_undo_.empty()) {
        cad_redo_.push_back({cad_doc_, cad_ev_, cad_face_body_, cad_face_local_, cad_curves_, cad_mode_});
        CadRev rev = std::move(cad_undo_.back());
        cad_undo_.pop_back();
        cad_restore(std::move(rev));
        sketch_clear();
    }
    sel_.clear();
    hover_ = -1;
    dirty_ = true;
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
    tree_restore(ws_rev); // records back with their parts, still bound
    nurbs_finish_restore();
    hint_ = "UNDO";
}

void App::redo() {
    if (transform_active() || redo_stack_.empty()) return;
    nurbs_restore_undo(true);
    undo_stack_.push_back(emesh_);
    emesh_ = std::move(redo_stack_.back());
    redo_stack_.pop_back();
    if (!alu_redo_.empty()) {
        alu_undo_.push_back({std::move(alu_), std::move(alu_solids_)});
        alu_ = std::move(alu_redo_.back().doc);
        alu_solids_ = std::move(alu_redo_.back().map);
        alu_redo_.pop_back();
    }
    if (!part_redo_.empty()) {
        part_undo_.push_back({std::move(part_), part_seed_, std::move(part_states_), part_detached_});
        PartRev& rev = part_redo_.back();
        part_ = std::move(rev.part);
        part_seed_ = rev.seed;
        part_states_ = std::move(rev.states);
        part_detached_ = rev.detached;
        part_redo_.pop_back();
        sketch_clear();
    }
    WsRev ws_rev;
    if (!ws_redo_.empty()) {
        ws_undo_.push_back(tree_snapshot());
        ws_rev = ws_redo_.back();
        ws_redo_.pop_back();
    }
    if (!cad_redo_.empty()) {
        cad_undo_.push_back({cad_doc_, cad_ev_, cad_face_body_, cad_face_local_, cad_curves_, cad_mode_});
        CadRev rev = std::move(cad_redo_.back());
        cad_redo_.pop_back();
        cad_restore(std::move(rev));
        sketch_clear();
    }
    sel_.clear();
    hover_ = -1;
    dirty_ = true;
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
    tree_restore(ws_rev);
    nurbs_finish_restore();
    hint_ = "REDO";
}

// Enumerate every selectable id for the CURRENT edit mode, skipping hidden
// and locked objects — the shared base for select-all and invert.
static void all_ids(const photon::EditMesh& em, photon::EditMode mode,
                    const std::vector<uint8_t>& hidden, const std::vector<uint8_t>& locked,
                    const std::vector<uint32_t>& feature_verts,
                    const std::vector<uint32_t>& vert_solid, std::vector<uint32_t>* out) {
    using photon::EditMode;
    auto blocked = [&](uint32_t s) {
        return (s < hidden.size() && hidden[s]) || (s < locked.size() && locked[s]);
    };
    out->clear();
    if (mode == EditMode::Object) {
        std::vector<uint8_t> live(em.solid_count, 0);
        for (uint32_t s : em.tri_solid)
            if (s < live.size()) live[s] = 1;
        for (uint32_t s = 0; s < em.solid_count; ++s)
            if (live[s] && !blocked(s)) out->push_back(s);
    } else if (mode == EditMode::Face) {
        for (uint32_t f = 0; f < (uint32_t)em.faces.size(); ++f)
            if (!blocked(em.faces[f].solid)) out->push_back(f);
    } else if (mode == EditMode::Edge) {
        for (uint32_t e = 0; e < (uint32_t)em.edges.size(); ++e) {
            if (!em.edges[e].feature) continue;
            uint32_t t = (em.edges[e].t0 != photon::EditMesh::kNone) ? em.edges[e].t0
                                                                     : em.edges[e].t1;
            if (t < em.tri_solid.size() && !blocked(em.tri_solid[t])) out->push_back(e);
        }
    } else {
        for (uint32_t v : feature_verts)
            if (v < vert_solid.size() && !blocked(vert_solid[v])) out->push_back(v);
    }
}

void App::select_all() {
    if (transform_active() || emesh_.empty()) return;
    all_ids(emesh_, edit_mode_, solid_hidden_, solid_locked_, feature_verts_, vert_solid_,
            &sel_);
    sel_kind_ = edit_mode_;
    hint_ = "SELECTED " + std::to_string(sel_.size());
}

void App::invert_selection() {
    if (transform_active() || emesh_.empty()) return;
    std::vector<uint32_t> all;
    all_ids(emesh_, edit_mode_, solid_hidden_, solid_locked_, feature_verts_, vert_solid_,
            &all);
    std::vector<uint32_t> cur = (sel_kind_ == edit_mode_) ? sel_ : std::vector<uint32_t>{};
    std::sort(cur.begin(), cur.end());
    sel_.clear();
    for (uint32_t id : all)
        if (!std::binary_search(cur.begin(), cur.end(), id)) sel_.push_back(id);
    sel_kind_ = edit_mode_;
    hint_ = "SELECTED " + std::to_string(sel_.size());
}

void App::copy_selection() {
    if (transform_active()) return;
    if (sel_kind_ != EditMode::Object || sel_.empty()) {
        hint_ = "CTRL+C: SELECT OBJECTS FIRST";
        return;
    }
    std::vector<uint8_t> take(emesh_.solid_count, 0);
    size_t selected_count = 0;
    for (uint32_t s : sel_)
        if (s < emesh_.solid_count &&
            !(s < solid_hidden_.size() && solid_hidden_[s]) &&
            !(s < solid_locked_.size() && solid_locked_[s]) && !take[s]) {
            take[s] = 1;
            ++selected_count;
        }
    if (selected_count == 0) {
        hint_ = "COPY: SELECTION IS HIDDEN OR LOCKED";
        return;
    }

    // Own a geometry snapshot, not live solid ids. Later deletion, material
    // edits, id reuse, or opening another file cannot change what Paste means.
    clip_mesh_ = emesh_;
    std::vector<uint32_t> remove;
    for (uint32_t s = 0; s < emesh_.solid_count; ++s)
        if (!take[s]) remove.push_back(s);
    clip_mesh_.delete_solids(remove);

    std::vector<uint32_t> dense(emesh_.solid_count, EditMesh::kNone);
    uint32_t next = 0;
    for (uint32_t& s : clip_mesh_.tri_solid) {
        if (s >= dense.size()) continue;
        if (dense[s] == EditMesh::kNone) dense[s] = next++;
        s = dense[s];
    }
    clip_mesh_.solid_count = next;
    const std::vector<uint32_t> face_seeds = clip_mesh_.tri_face;
    clip_mesh_.rebuild_topology(
        30.0f, face_seeds.size() == clip_mesh_.tris.size() ? &face_seeds : nullptr);

    hint_ = "COPIED " + std::to_string(clip_mesh_.solid_count) +
            (clip_mesh_.solid_count == 1 ? " OBJECT" : " OBJECTS");
}

void App::paste_clipboard() {
    if (transform_active() || clip_mesh_.empty()) return;

    backup_ = emesh_;
    push_undo();
    uint32_t before = emesh_.solid_count;
    const bool first = emesh_.empty();
    emesh_.append(clip_mesh_);
    if (first) {
        current_path_ = "untitled.stl";
        file_name_ = "UNTITLED";
    }
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
    // Pasted copies land in place, selected, gumball-ready to move away.
    edit_mode_ = EditMode::Object;
    sel_kind_ = EditMode::Object;
    sel_.clear();
    for (uint32_t s = before; s < emesh_.solid_count; ++s) sel_.push_back(s);
    hover_ = -1;
    hint_ = "PASTED " + std::to_string(sel_.size()) +
            (sel_.size() == 1 ? " OBJECT" : " OBJECTS");
}

void App::delete_selection() {
    if (transform_active() || sel_.empty()) return;
    if (cad_mode_) {
        cad_delete_selection();
        return;
    }
    if (sel_kind_ == EditMode::Object || sel_kind_ == EditMode::Face) {
        std::vector<uint32_t> targets;
        for (uint32_t id : sel_) {
            uint32_t solid = EditMesh::kNone;
            if (sel_kind_ == EditMode::Object) {
                if (id < emesh_.solid_count) solid = id;
            } else if (id < emesh_.faces.size()) {
                solid = emesh_.faces[id].solid;
            }
            if (solid == EditMesh::kNone ||
                (solid < solid_hidden_.size() && solid_hidden_[solid]) ||
                (solid < solid_locked_.size() && solid_locked_[solid]))
                continue;
            targets.push_back(id);
        }
        if (targets.empty()) {
            hint_ = "DELETE: SELECTION IS HIDDEN OR LOCKED";
            return;
        }
        backup_ = emesh_;
        push_undo();
        if (sel_kind_ == EditMode::Object) {
            emesh_.delete_solids(targets);
            alu_on_delete(targets); // records of deleted rails/brackets/mounts
        } else {
            emesh_.delete_faces(targets);
        }
        const std::vector<uint32_t> face_seeds = emesh_.tri_face;
        emesh_.rebuild_topology(
            30.0f, face_seeds.size() == emesh_.tris.size() ? &face_seeds : nullptr);
        sel_.clear();
        hover_ = -1;
        scene_radius_ = std::max(emesh_.radius(), 1e-4f);
        camera_.set_scene_scale(scene_radius_);
        rebuild_grid();
        rebuild_render_data();
        hint_ = "DELETED";
    } else {
        hint_ = "DELETE NEEDS OBJECT OR FACE MODE";
    }
}

void App::begin_drag_flags() {
    moving_flags_.assign(emesh_.pos.size(), 0);
    for (uint32_t v : cmd_verts_)
        if (v < moving_flags_.size()) moving_flags_[v] = 1;
    preview_active_ = true;
    preview_ = glm::mat4(1.0f);
    rebuild_render_data(); // re-upload once with flags baked into vert alpha
}

void App::start_command(Cmd c) {
    if (transform_active()) {
        // One sketch drawing tool hands over to the next (L, B, K, A ... while
        // drawing): what the line has drawn is kept, and A turns its next
        // segment into a tangent arc.
        const auto drawing = [](Cmd k) { return is_sketch_cmd(k) && k != Cmd::Extrude && k != Cmd::SkPlane; };
        if (!drawing(c) || !drawing(cmd_) || preview_active_ || gum_.kind != 0) return;
        if (c == Cmd::SkArc && cmd_ == Cmd::SkLine && sketch_pts_.size() >= 2 && sk_arc_from_line()) return;
        sk_commit_open_line();
        sketch_pts_.clear();
        sk_spline_pts_.clear();
        sk_spline_snap_.clear();
        sk_arc_tangent_ = false;
        cancel_command(false);
    }
    if (c == Cmd::Cad) return; // exact tools start through start_cad_tool
    // Rails build a frame document. An exact document that is still empty
    // gives way to one; one with features keeps its timeline.
    if (is_frame_cmd(c) && cad_mode_) {
        if (!cad_doc_.empty()) {
            hint_ = "RAILS LIVE IN A FRAME DOCUMENT \xC2\xB7 NEW FRAME: SPACE, NEW, THEN W";
            return;
        }
        cad_mode_ = false;
    }
    if (is_sketch_cmd(c)) {
        start_sketch_command(c); // sketching works in an empty document too
        return;
    }
    if (is_frame_cmd(c)) {
        start_frame_command(c); // a frame starts from nothing too (W on grid)
        return;
    }
    if (emesh_.empty()) return;

    if (is_geom_cmd(c)) {
        start_geom_command(c);
        return;
    }

    if (c == Cmd::PushPull) {
        // Face from the face-mode selection, else whatever face is hovered.
        int face = -1;
        if (sel_kind_ == EditMode::Face && !sel_.empty())
            face = (int)sel_[0];
        else
            face = pick(EditMode::Face);
        if (face >= 0 && (uint32_t)face < emesh_.faces.size()) {
            const uint32_t solid = emesh_.faces[face].solid;
            if ((solid < solid_hidden_.size() && solid_hidden_[solid]) ||
                (solid < solid_locked_.size() && solid_locked_[solid]))
                face = -1;
        }
        if (face < 0) {
            hint_ = "PUSHPULL: HOVER OR SELECT A FACE";
            return;
        }
        backup_ = emesh_;
        op_face_ = (uint32_t)face; // exact-commit lowering needs the face id
        cmd_verts_ = emesh_.pushpull_prepare((uint32_t)face);
        cmd_base_ = emesh_.faces[face].center;
        cmd_dir_ = emesh_.faces[face].normal;
        cmd_ = c;
        cmd_stage_ = 1;
        cmd_value_ = 0.0f;
        numbuf_.clear();
        begin_drag_flags();
        return;
    }

    if (sel_.empty()) {
        hint_ = "SELECT SOMETHING FIRST";
        return;
    }
    if (c == Cmd::Copy && sel_kind_ != EditMode::Object) {
        hint_ = "COPY NEEDS OBJECT MODE (TAB)";
        return;
    }

    backup_ = emesh_;
    if (c == Cmd::Copy) {
        std::vector<uint32_t> eligible;
        for (uint32_t s : sel_)
            if (s < emesh_.solid_count &&
                !(s < solid_hidden_.size() && solid_hidden_[s]) &&
                !(s < solid_locked_.size() && solid_locked_[s]))
                eligible.push_back(s);
        const std::vector<uint32_t> face_seeds =
            face_seeds_for_duplicate(emesh_, eligible);
        cmd_verts_ = emesh_.duplicate_solids(eligible);
        if (cmd_verts_.empty()) {
            emesh_ = backup_;
            backup_ = EditMesh{};
            hint_ = "NOTHING TO TRANSFORM";
            return;
        }
        // duplicate_solids appends triangles, so tri_face/faces are stale until
        // topology is rebuilt. Rendering that intermediate state can index past
        // tri_face and is especially visible when Copy is started from a gizmo.
        emesh_.rebuild_topology(
            30.0f, face_seeds.size() == emesh_.tris.size() ? &face_seeds : nullptr);
        rebuild_render_data(); // the duplicate exists now; flags come at drag start
    } else {
        selection_verts(&cmd_verts_);
    }
    if (cmd_verts_.empty()) {
        hint_ = "NOTHING TO TRANSFORM";
        emesh_ = backup_;
        backup_ = EditMesh{};
        return;
    }
    cmd_ = c;
    cmd_stage_ = 0;
    cmd_value_ = 0.0f;
    numbuf_.clear();
}

void App::cancel_command(bool restore) {
    // Gumball drags share the preview machinery but intentionally do not claim
    // cmd_. They still need their backup restored and moving flags cleared on
    // Escape or a click-release with no motion.
    if (!transform_active()) return;
    if (cmd_ == Cmd::Cad) {
        cad_tool_ = CadTool::None;
        cad_pts_.clear();
        cad_picks_.clear();
    }
    // Sketch paths are disposable; finishing/canceling them changes no mesh.
    if (is_sketch_cmd(cmd_)) {
        reset_transform_state();
        if (restore) hint_.clear();
        return;
    }
    // A queued gum_try_ has not captured a backup yet. Escape should simply
    // discard that pending grab, never replace the scene with an older backup.
    const bool has_geometry_backup = cmd_ != Cmd::None || preview_active_ || gum_.kind != 0;
    if (restore && has_geometry_backup) emesh_ = backup_;
    reset_transform_state();
    hint_.clear();
    rebuild_render_data();
}

void App::commit_edit(const glm::mat4& M, bool keep_selection) {
    // Preparing PushPull mutates topology before preview, so a zero-distance
    // confirmation must restore the backup. Other no-op transforms likewise
    // should not create a dirty undo entry. Copy is the exception: an in-place
    // duplicate is still an intentional result.
    if (cmd_ != Cmd::Copy && near_identity(M)) {
        cancel_command(true);
        return;
    }
    // An exact document records the move (or press-pull) as a feature.
    if (cad_mode_) {
        cad_commit_edit(M);
        return;
    }
    // Ordinary transforms do not change triangle identity. Preserve logical
    // face membership so moving an imported STEP part cannot merge adjacent
    // coplanar B-rep faces or overwrite one face's material with another.
    const bool pushpull = cmd_ == Cmd::PushPull;

    // A PushPull commit lowers to the exact solid OffsetFace operation when
    // the face is planar and its body is a closed solid. It evaluates against
    // the pre-prepare backup (prepare already split the cap topologically);
    // the robust path resolves self-intersections and true cuts. When the
    // operation refuses (mesh not closed, face not planar), fall through to
    // the legacy cap-and-sidewall mesh commit.
    if (pushpull && op_face_ != EditMesh::kNone && !backup_.empty()) {
        const double dist =
            glm::dot(glm::dvec3(glm::vec3(preview_[3])), glm::dvec3(cmd_dir_));
        char label[64];
        std::snprintf(label, sizeof label, "%s %.2f %s", dist > 0 ? "PULL" : "PUSH",
                      std::fabs(dist) / unit_scale(), unit_label());
        if (std::fabs(dist) > 1e-9 &&
            commit_geom_op(geom::OffsetFace{op_face_, dist}, label, &backup_))
            return;
    }
    std::vector<uint32_t> face_seeds = pushpull
                                           ? std::vector<uint32_t>{}
                                           : face_seeds_for_transform(emesh_, cmd_verts_);

    struct EdgeHandle { uint32_t tri; int corner; };
    struct PointHandle { uint32_t tri; int corner; };
    std::vector<std::vector<uint32_t>> face_handles;
    std::vector<EdgeHandle> edge_handles;
    std::vector<PointHandle> point_handles;
    if (keep_selection) {
        if (sel_kind_ == EditMode::Face) {
            for (uint32_t f : sel_)
                if (f < emesh_.faces.size()) face_handles.push_back(emesh_.faces[f].tris);
        } else if (sel_kind_ == EditMode::Edge) {
            for (uint32_t e : sel_) {
                if (e >= emesh_.edges.size()) continue;
                const EditMesh::Edge& edge = emesh_.edges[e];
                const uint32_t t = edge.t0 != EditMesh::kNone ? edge.t0 : edge.t1;
                if (t >= emesh_.tris.size()) continue;
                const glm::uvec3& tr = emesh_.tris[t];
                const uint32_t v[3] = {tr.x, tr.y, tr.z};
                for (int k = 0; k < 3; ++k) {
                    const uint32_t a = v[k], b = v[(k + 1) % 3];
                    if ((a == edge.v0 && b == edge.v1) ||
                        (a == edge.v1 && b == edge.v0)) {
                        edge_handles.push_back({t, k});
                        break;
                    }
                }
            }
        } else if (sel_kind_ == EditMode::Point) {
            // One topology scan, even for Select All on a large assembly.
            std::vector<uint8_t> wanted(emesh_.pos.size(), 0);
            size_t remaining = 0;
            for (uint32_t selected : sel_)
                if (selected < wanted.size() && !wanted[selected]) {
                    wanted[selected] = 1;
                    ++remaining;
                }
            for (uint32_t t = 0; t < emesh_.tris.size() && remaining; ++t)
                for (int k = 0; k < 3; ++k) {
                    const uint32_t v = emesh_.tris[t][k];
                    if (v < wanted.size() && wanted[v]) {
                        point_handles.push_back({t, k});
                        wanted[v] = 0;
                        --remaining;
                    }
                }
        }
    }

    push_undo(); // backup_ = pre-command mesh
    // Frame records follow their solids: whole-body rigid transforms carry
    // the placement; sub-object surgery or scaling drops the record (the
    // solid stops being what the record claims). Solids touched = owners of
    // the moving verts.
    if (!alu_.empty()) {
        std::vector<uint32_t> touched;
        for (uint32_t v : cmd_verts_)
            if (v < vert_solid_.size()) {
                const uint32_t s = vert_solid_[v];
                if (std::find(touched.begin(), touched.end(), s) == touched.end())
                    touched.push_back(s);
            }
        if (sel_kind_ == EditMode::Object || is_frame_cmd(cmd_))
            alu_on_matrix(touched, M);
        else
            alu_on_delete(touched); // partial edit: record no longer true
    }
    emesh_.transform_verts(cmd_verts_, M);
    if (pushpull) face_seeds = face_seeds_for_pushpull(emesh_, backup_, moving_flags_);
    emesh_.rebuild_topology(
        30.0f, face_seeds.size() == emesh_.tris.size() ? &face_seeds : nullptr);

    hover_ = -1;
    if (keep_selection) {
        std::vector<uint32_t> remapped;
        if (sel_kind_ == EditMode::Object) {
            std::vector<uint8_t> live(emesh_.solid_count, 0);
            for (uint32_t s : emesh_.tri_solid)
                if (s < live.size()) live[s] = 1;
            for (uint32_t s : sel_)
                if (s < live.size() && live[s]) remapped.push_back(s);
        } else if (sel_kind_ == EditMode::Face) {
            for (const std::vector<uint32_t>& tris : face_handles)
                for (uint32_t t : tris)
                    if (t < emesh_.tri_face.size()) remapped.push_back(emesh_.tri_face[t]);
        } else if (sel_kind_ == EditMode::Edge) {
            std::unordered_map<uint64_t, uint32_t> feature_edge;
            feature_edge.reserve(emesh_.edges.size());
            for (uint32_t e = 0; e < emesh_.edges.size(); ++e) {
                const EditMesh::Edge& edge = emesh_.edges[e];
                if (!edge.feature) continue;
                const uint32_t lo = std::min(edge.v0, edge.v1);
                const uint32_t hi = std::max(edge.v0, edge.v1);
                feature_edge[((uint64_t)lo << 32) | hi] = e;
            }
            for (const EdgeHandle& h : edge_handles) {
                if (h.tri >= emesh_.tris.size()) continue;
                const glm::uvec3& tr = emesh_.tris[h.tri];
                const uint32_t a = tr[h.corner], b = tr[(h.corner + 1) % 3];
                const uint32_t lo = std::min(a, b), hi = std::max(a, b);
                auto it = feature_edge.find(((uint64_t)lo << 32) | hi);
                if (it != feature_edge.end()) remapped.push_back(it->second);
            }
        } else {
            const std::vector<uint32_t> feature = emesh_.feature_verts();
            for (const PointHandle& h : point_handles) {
                if (h.tri >= emesh_.tris.size()) continue;
                const uint32_t v = emesh_.tris[h.tri][h.corner];
                if (std::binary_search(feature.begin(), feature.end(), v))
                    remapped.push_back(v);
            }
        }
        std::sort(remapped.begin(), remapped.end());
        remapped.erase(std::unique(remapped.begin(), remapped.end()), remapped.end());
        sel_ = std::move(remapped);
    } else {
        sel_.clear();
    }
    reset_transform_state();
    hint_.clear();
    if (pushpull) hint_ = "MESH PUSHPULL (NOT A SOLID EDIT)";
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
}

void App::apply_numeric() {
    if (cmd_ == Cmd::None || numbuf_.empty()) return;
    float v = (float)std::atof(numbuf_.c_str());
    // Typed LENGTHS arrive in the user's unit; angles and factors are unitless.
    if (cmd_ == Cmd::Move || cmd_ == Cmd::Copy || cmd_ == Cmd::PushPull)
        v *= unit_scale();
    switch (cmd_) {
        case Cmd::Move:
        case Cmd::Copy: {
            glm::vec3 d = cmd_dir_;
            if (glm::length(d) < 1e-9f) {
                hint_ = "DRAG TO SET A DIRECTION FIRST";
                numbuf_.clear();
                return;
            }
            commit_edit(glm::translate(glm::mat4(1.0f), glm::normalize(d) * v));
            break;
        }
        case Cmd::PushPull:
            commit_edit(glm::translate(glm::mat4(1.0f), cmd_dir_ * v));
            break;
        case Cmd::Rotate:
        case Cmd::Rotate3D:
            commit_edit(rotate_about(cmd_base_, cmd_axis_, glm::radians(v)));
            break;
        case Cmd::Scale:
            if (std::fabs(v) > 1e-6f)
                commit_edit(glm::translate(glm::mat4(1.0f), cmd_base_) *
                            glm::scale(glm::mat4(1.0f), glm::vec3(v)) *
                            glm::translate(glm::mat4(1.0f), -cmd_base_));
            break;
        case Cmd::Scale1D:
            if (std::fabs(v) > 1e-6f) commit_edit(scale_axis(cmd_base_, cmd_axis_, v));
            break;
        default:
            break;
    }
}

void App::advance_command() {
    if (cmd_ == Cmd::Cad) {
        cad_click();
        return;
    }
    if (is_sketch_cmd(cmd_)) {
        sketch_click();
        return;
    }
    if (is_geom_cmd(cmd_)) {
        geom_click(); // face/point pick stages; snap not always required
        return;
    }
    if (is_frame_cmd(cmd_)) {
        frame_click();
        return;
    }
    if (!cur_snap_.valid() && cmd_stage_ == 0) return;
    const glm::vec3 p = cur_snap_.point;
    switch (cmd_) {
        case Cmd::Move:
        case Cmd::Copy:
            if (cmd_stage_ == 0) {
                cmd_base_ = p;
                cmd_stage_ = 1;
                begin_drag_flags();
            } else {
                commit_edit(preview_);
            }
            break;
        case Cmd::PushPull:
            commit_edit(preview_);
            break;
        case Cmd::Rotate:
            if (cmd_stage_ == 0) {
                cmd_base_ = p;
                cmd_axis_ = glm::vec3(0, 0, 1);
                cmd_stage_ = 1;
            } else if (cmd_stage_ == 1) {
                cmd_ref_ = p;
                cmd_stage_ = 2;
                begin_drag_flags();
            } else {
                commit_edit(preview_);
            }
            break;
        case Cmd::Rotate3D:
            if (cmd_stage_ == 0) {
                cmd_base_ = p;
                cmd_stage_ = 1;
            } else if (cmd_stage_ == 1) {
                glm::vec3 ax = p - cmd_base_;
                if (glm::length(ax) < 1e-9f) return;
                cmd_axis_ = glm::normalize(ax);
                cmd_stage_ = 2;
            } else if (cmd_stage_ == 2) {
                cmd_ref_ = p;
                cmd_stage_ = 3;
                begin_drag_flags();
            } else {
                commit_edit(preview_);
            }
            break;
        case Cmd::Scale:
        case Cmd::Scale1D:
            if (cmd_stage_ == 0) {
                cmd_base_ = p;
                cmd_stage_ = 1;
            } else if (cmd_stage_ == 1) {
                cmd_ref_ = p;
                if (cmd_ == Cmd::Scale1D) {
                    glm::vec3 ax = p - cmd_base_;
                    if (glm::length(ax) < 1e-9f) return;
                    cmd_axis_ = glm::normalize(ax);
                }
                cmd_stage_ = 2;
                begin_drag_flags();
            } else {
                commit_edit(preview_);
            }
            break;
        default:
            break;
    }
}


// ============================ GUMBALL =======================================
// Always-on transform gizmo at the selection centroid: move arrows, rotate
// circles, scale squares, world-aligned, screen-constant size. Drags are
// SNAPPY by default — move quantizes to a tenth of the grid pitch, rotation
// to 5 degrees, scale to 0.05 — hold Shift for free motion. Rides the same
// preview machinery as the modal commands.
namespace {
constexpr float kGumR = 88.0f;      // gizmo radius in px
constexpr float kGumHitPx = 8.0f;
const theme::C kAxisCol[3] = {theme::RED, theme::GREEN, theme::BLUE};

glm::vec3 axis_dir(int a) {
    return glm::vec3(a == 0 ? 1.0f : 0.0f, a == 1 ? 1.0f : 0.0f, a == 2 ? 1.0f : 0.0f);
}
} // namespace

void App::update_gumball() {
    // Centroid of the selection (preview-space while dragging).
    gum_valid_ = false;
    // Parts of a bound assembly are placed by how they are held, not dragged:
    // the gumball would turn a stray drag into a direct edit that detaches it.
    // Rails carry their own handles (they follow the rail grid and take their
    // connectors along); a selection of rails only shows those instead.
    if (!show_gumball_ || workshop_bound_ || emesh_.empty() || sel_.empty() || cmd_ != Cmd::None ||
        rail_handles_own_selection()) {
        if (gum_.kind == 0) {
            gum_try_ = false;
            return;
        }
    }
    if (gum_.kind == 0) {
        uint64_t selection_hash = uint64_t(sel_kind_);
        for (auto id : sel_) selection_hash = (selection_hash ^ id) * 1099511628211ull;
        if (gum_basis_revision_ != geometry_rev_ || gum_basis_selection_ != selection_hash || gum_basis_space_ != gizmo_space_) {
            gum_axes_ = {glm::vec3(1,0,0), glm::vec3(0,1,0), glm::vec3(0,0,1)};
            uint32_t face = EditMesh::kNone;
            if (gizmo_space_ == 0 && sel_kind_ == EditMode::Face && !sel_.empty()) face = sel_.back();
            else if (gizmo_space_ == 2 && !sel_.empty()) {
                uint32_t body = sel_kind_ == EditMode::Object ? sel_.back() :
                    sel_kind_ == EditMode::Face && sel_.back() < emesh_.faces.size() ? emesh_.faces[sel_.back()].solid : EditMesh::kNone;
                size_t largest = 0;
                for (uint32_t i=0; i<emesh_.faces.size(); ++i) {
                    const auto& candidate = emesh_.faces[i];
                    if (candidate.solid == body && candidate.planar && candidate.tris.size() > largest) { face=i; largest=candidate.tris.size(); }
                }
            }
            if (face != EditMesh::kNone) gum_axes_ = face_axes(emesh_, face);
            std::vector<uint32_t> verts;
            selection_verts(&verts);
            gum_cached_selection_valid_ = !verts.empty();
            if (!verts.empty()) {
                glm::dvec3 center(0.0);
                for (uint32_t v : verts) center += glm::dvec3(emesh_.pos[v]);
                gum_cached_center_ = glm::vec3(center / double(verts.size()));
            }
            gum_basis_revision_ = geometry_rev_; gum_basis_selection_ = selection_hash; gum_basis_space_ = gizmo_space_;
        }
        if (!gum_cached_selection_valid_) {
            gum_try_ = false;
            return;
        }
        gum_center_ = gum_cached_center_;
        gum_valid_ = true;
    } else {
        gum_valid_ = true; // dragging: keep the gizmo alive on the grab center
    }

    const bool shift = glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                       glfwGetKey(window_, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;

    // --- grab attempt (LMB pressed this frame) --------------------------------
    if (gum_try_) {
        gum_try_ = false;
        if (gum_valid_ && gum_.kind == 0 && !ui_.wants_mouse()) {
            double mx = 0, my = 0;
            cursor_pos(&mx, &my);
            int hit = gumball_hit(glm::vec2((float)mx, (float)my));
            if (hit >= 0) {
                lmb_down_ = false; // no marquee / click-select from this press
                selection_verts(&cmd_verts_);
                backup_ = emesh_;
                begin_drag_flags();
                gum_.kind = hit / 4;
                gum_.axis = hit % 4;
                gum_value_ = 0.0f;
                glm::vec3 d = gum_axes_[gum_.axis];
                glm::vec2 cpx;
                project_px(last_vp_, last_viewport_, gum_center_, &cpx);
                if (gum_.kind == 1) {
                    float s = 0.0f;
                    glm::vec3 ro, rd;
                    cursor_ray(&ro, &rd);
                    glm::vec3 w0 = ro - gum_center_;
                    float b = glm::dot(d, rd), c = glm::dot(rd, rd);
                    float dd = glm::dot(d, w0), ee = glm::dot(rd, w0);
                    float den = c - b * b;
                    s = (std::fabs(den) > 1e-9f) ? (b * ee - dd) / den : 0.0f;
                    gum_.grab_s = s;
                } else if (gum_.kind == 2) {
                    gum_.grab_ang = std::atan2((float)my - cpx.y, (float)mx - cpx.x);
                    gum_.accum = 0.0f;
                    glm::vec3 to_eye = glm::normalize(camera_.position() - gum_center_);
                    gum_.sign = (glm::dot(d, to_eye) >= 0.0f) ? 1.0f : -1.0f;
                } else {
                    gum_.grab_px = std::max(1.0f, glm::length(glm::vec2((float)mx, (float)my) - cpx));
                }
            }
        }
    }

    // --- live drag --------------------------------------------------------------
    if (gum_.kind != 0) {
        double mx = 0, my = 0;
        cursor_pos(&mx, &my);
        glm::vec3 d = gum_axes_[gum_.axis];
        glm::vec2 cpx;
        project_px(last_vp_, last_viewport_, gum_center_, &cpx);
        if (gum_.kind == 1) {
            glm::vec3 ro, rd;
            cursor_ray(&ro, &rd);
            glm::vec3 w0 = ro - gum_center_;
            float b = glm::dot(d, rd), c = glm::dot(rd, rd);
            float dd = glm::dot(d, w0), ee = glm::dot(rd, w0);
            float den = c - b * b;
            float s = (std::fabs(den) > 1e-9f) ? (b * ee - dd) / den : gum_.grab_s;
            float delta = gum_.grab_s - s; // reversed: matches expected hand feel
            if (!shift) { // snappy: tenth of the grid pitch
                float q = grid_step_ * 0.1f;
                delta = std::round(delta / q) * q;
            }
            gum_value_ = delta;
            preview_ = glm::translate(glm::mat4(1.0f), d * delta);
        } else if (gum_.kind == 2) {
            float a1 = std::atan2((float)my - cpx.y, (float)mx - cpx.x);
            float da = a1 - gum_.grab_ang;
            while (da > 3.14159265f) da -= 6.2831853f;
            while (da < -3.14159265f) da += 6.2831853f;
            gum_.grab_ang = a1;
            gum_.accum -= da * gum_.sign; // reversed with translation
            float ang = gum_.accum;
            if (!shift) { // snappy: 5-degree detents
                const float q = glm::radians(5.0f);
                ang = std::round(ang / q) * q;
            }
            gum_value_ = glm::degrees(ang);
            preview_ = glm::translate(glm::mat4(1.0f), gum_center_) *
                       glm::rotate(glm::mat4(1.0f), ang, d) *
                       glm::translate(glm::mat4(1.0f), -gum_center_);
        } else {
            float now = std::max(1.0f, glm::length(glm::vec2((float)mx, (float)my) - cpx));
            float f = now / gum_.grab_px;
            if (!shift) f = std::round(f * 20.0f) / 20.0f; // 0.05 detents
            gum_value_ = f;
            glm::mat3 outer = glm::outerProduct(d, d);
            glm::mat3 sm = glm::mat3(1.0f) + (f - 1.0f) * outer;
            glm::mat4 M(sm);
            M[3] = glm::vec4(gum_center_ - sm * gum_center_, 1.0f);
            preview_ = M;
        }
    }

    // --- release ------------------------------------------------------------------
    if (gum_release_) {
        gum_release_ = false;
        if (gum_.kind != 0) {
            bool moved = (gum_.kind == 1 && std::fabs(gum_value_) > 1e-6f) ||
                         (gum_.kind == 2 && std::fabs(gum_value_) > 1e-4f) ||
                         (gum_.kind == 3 && std::fabs(gum_value_ - 1.0f) > 1e-6f);
            glm::mat4 M = preview_;
            gum_ = GumballDrag{};
            if (moved) commit_edit(M, /*keep_selection=*/true);
            else cancel_command(true); // nothing happened: quietly restore
        }
    }
}

int App::gumball_hit(const glm::vec2& px) const {
    if (!gum_valid_) return -1;
    glm::vec2 cpx;
    if (!project_px(last_vp_, last_viewport_, gum_center_, &cpx)) return -1;

    auto proj = [&](const glm::vec3& p, glm::vec2* out) {
        return project_px(last_vp_, last_viewport_, p, out);
    };
    // World size per pixel at the gizmo center.
    glm::vec2 rpx;
    glm::vec3 cam_right = glm::vec3(glm::inverse(camera_.view())[0]);
    if (!proj(gum_center_ + cam_right, &rpx)) return -1;
    float per_px = 1.0f / std::max(1e-4f, glm::length(rpx - cpx));
    float R = kGumR * per_px;

    int best = -1;
    float best_d = kGumHitPx;
    for (int a = 0; a < 3; ++a) {
        glm::vec3 d = gum_axes_[a];
        glm::vec2 a0, a1, sq;
        if (proj(gum_center_ + d * (0.30f * R), &a0) && proj(gum_center_ + d * R, &a1)) {
            glm::vec2 ab = a1 - a0;
            float len2 = glm::dot(ab, ab);
            float t = (len2 > 1e-6f) ? std::clamp(glm::dot(px - a0, ab) / len2, 0.0f, 1.0f) : 0.0f;
            float dist = glm::length(a0 + ab * t - px);
            if (dist < best_d) { best_d = dist; best = 1 * 4 + a; }
        }
        if (proj(gum_center_ + d * (1.30f * R), &sq)) {
            float dist = glm::length(sq - px);
            if (dist < best_d) { best_d = dist; best = 3 * 4 + a; }
        }
        // Rotation circle: sample the polyline.
        glm::vec3 u = gum_axes_[(a + 1) % 3], v = gum_axes_[(a + 2) % 3];
        for (int i = 0; i < 48; ++i) {
            float t0 = (float)i / 48.0f * 6.2831853f;
            glm::vec2 pp;
            if (!proj(gum_center_ + (u * std::cos(t0) + v * std::sin(t0)) * (0.72f * R), &pp))
                continue;
            float dist = glm::length(pp - px);
            if (dist < best_d) { best_d = dist; best = 2 * 4 + a; }
        }
    }
    return best;
}

void App::draw_gumball(ImDrawList* dl) {
    using namespace theme;
    if (!gum_valid_ || !show_gumball_) return;
    glm::vec3 C = gum_center_;
    if (gum_.kind != 0) C = glm::vec3(preview_ * glm::vec4(gum_center_, 1.0f));

    glm::vec2 cpx, rpx;
    if (!project_px(last_vp_, last_viewport_, C, &cpx)) return;
    glm::vec3 cam_right = glm::vec3(glm::inverse(camera_.view())[0]);
    if (!project_px(last_vp_, last_viewport_, C + cam_right, &rpx)) return;
    float per_px = 1.0f / std::max(1e-4f, glm::length(rpx - cpx));
    float R = kGumR * per_px;

    for (int a = 0; a < 3; ++a) {
        glm::vec3 d = gum_axes_[a];
        bool held = (gum_.kind != 0 && gum_.axis == a);
        ImU32 col = u32(held ? ORANGE : kAxisCol[a]);
        glm::vec2 a0, a1, sq;
        bool ok0 = project_px(last_vp_, last_viewport_, C + d * (0.30f * R), &a0);
        bool ok1 = project_px(last_vp_, last_viewport_, C + d * R, &a1);
        if (ok0 && ok1) {
            dl->AddLine(ImVec2(a0.x, a0.y), ImVec2(a1.x, a1.y), col, 2.0f);
            // Arrowhead: two short strokes angled back from the tip.
            glm::vec2 dir = glm::normalize(a1 - a0);
            glm::vec2 n(-dir.y, dir.x);
            ImVec2 tip(a1.x, a1.y);
            dl->AddLine(tip, ImVec2(a1.x - dir.x * 9 + n.x * 5, a1.y - dir.y * 9 + n.y * 5), col, 2.0f);
            dl->AddLine(tip, ImVec2(a1.x - dir.x * 9 - n.x * 5, a1.y - dir.y * 9 - n.y * 5), col, 2.0f);
        }
        if (project_px(last_vp_, last_viewport_, C + d * (1.30f * R), &sq))
            dl->AddRectFilled(ImVec2(sq.x - 4, sq.y - 4), ImVec2(sq.x + 4, sq.y + 4), col);
        // Rotation circle (thin, translucent unless held).
        glm::vec3 u = gum_axes_[(a + 1) % 3], v = gum_axes_[(a + 2) % 3];
        ImU32 ccol = held ? col
                          : ImGui::ColorConvertFloat4ToU32(ImVec4(
                                lin(kAxisCol[a]).x, lin(kAxisCol[a]).y, lin(kAxisCol[a]).z, 0.45f));
        glm::vec2 prev;
        bool have_prev = false;
        for (int i = 0; i <= 48; ++i) {
            float t0 = (float)i / 48.0f * 6.2831853f;
            glm::vec2 pp;
            if (project_px(last_vp_, last_viewport_,
                           C + (u * std::cos(t0) + v * std::sin(t0)) * (0.72f * R), &pp)) {
                if (have_prev) dl->AddLine(ImVec2(prev.x, prev.y), ImVec2(pp.x, pp.y), ccol, 1.3f);
                prev = pp;
                have_prev = true;
            } else {
                have_prev = false;
            }
        }
    }
}

void App::update_occlusion() {
    // Feature-vert visibility via CPU ray casts toward the eye. Small models
    // refresh every frame; big ones only when the camera settles (stale flags
    // while orbiting are invisible in practice).
    if (emesh_.empty()) return;
    bool view_changed = false;
    for (int ci = 0; ci < 4 && !view_changed; ++ci)
        for (int ri = 0; ri < 4; ++ri)
            if (std::fabs(last_vp_[ci][ri] - occl_vp_[ci][ri]) > 1e-6f) {
                view_changed = true;
                break;
            }
    bool geo_changed = occl_rev_ != geometry_rev_;
    if (!view_changed && !geo_changed && vert_occluded_.size() == emesh_.pos.size()) return;
    // While the view is being dragged, a model of any size keeps last frame's
    // flags (stale dimming is invisible in motion); it refreshes when it stops.
    if (view_changed && !geo_changed && (orbiting_ || panning_) && feature_verts_.size() > 2000 &&
        vert_occluded_.size() == emesh_.pos.size())
        return;
    // Occlusion dimming is COSMETIC. The brute-force cast is O(verts x tris);
    // past this budget it would stall the main thread for minutes on real
    // assemblies (the 396-solid rig froze here) — so heavy scenes simply skip
    // it and draw everything solid. Reliability over nicety, always.
    // With the BVH a cast costs ~log(tris); the budget is now about rays.
    if (feature_verts_.size() > 60000) {
        if (vert_occluded_.size() != emesh_.pos.size())
            vert_occluded_.assign(emesh_.pos.size(), 0);
        occl_vp_ = last_vp_;
        occl_rev_ = geometry_rev_;
        return;
    }

    vert_occluded_.assign(emesh_.pos.size(), 0);
    glm::vec3 eye = camera_.position();
    for (uint32_t v : feature_verts_) {
        glm::vec3 p = emesh_.pos[v];
        if (preview_active_ && v < moving_flags_.size() && moving_flags_[v])
            p = glm::vec3(preview_ * glm::vec4(p, 1.0f));
        glm::vec3 d = p - eye;
        float dist = glm::length(d);
        if (dist < 1e-9f) continue;
        d /= dist;
        EditMesh::RayHit rh;
        if (bvh().raycast(emesh_, eye, d, &rh) && rh.t < dist - 1e-3f * scene_radius_)
            vert_occluded_[v] = 1;
    }
    occl_vp_ = last_vp_;
    occl_rev_ = geometry_rev_;
}

const RayBvh& App::bvh() const {
    if (ray_bvh_rev_ != geometry_rev_ || !ray_bvh_.built_for(emesh_)) {
        Trace t("bvh build", 1.0);
        ray_bvh_.build(emesh_);
        ray_bvh_rev_ = geometry_rev_;
    }
    return ray_bvh_;
}

SnapContext App::snap_context() const {
    SnapContext sc;
    sc.bvh = &bvh();
    // Alt held: a free point, nothing snaps (Rhino's habit).
    const bool alt = glfwGetKey(window_, GLFW_KEY_LEFT_ALT) == GLFW_PRESS ||
                     glfwGetKey(window_, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS;
    sc.objects = snap_on_ && !alt;
    sc.grid = snap_on_ && !alt;
    sc.grid_base = grid_step_;
    // The plane the grid is drawn on (see the grid pass in app.cpp).
    if (sketch_active_) {
        sc.origin = glm::vec3(sketch_frame_.origin);
        sc.x = glm::vec3(sketch_frame_.x);
        sc.y = glm::vec3(sketch_frame_.y);
        sc.n = glm::vec3(sketch_frame_.z);
    } else if (camera_.ortho()) {
        const glm::vec3 back = glm::abs(glm::vec3(glm::inverse(camera_.view())[2]));
        if (back.x > back.y && back.x > back.z) { // side: YZ
            sc.x = {0, 1, 0};
            sc.y = {0, 0, 1};
            sc.n = {1, 0, 0};
        } else if (back.y > back.z) { // front: XZ
            sc.x = {1, 0, 0};
            sc.y = {0, 0, 1};
            sc.n = {0, -1, 0};
        }
    }
    // Later points of a command stay on the plane of its first one: a box's
    // far corner at its base corner's height, a move at its base point's.
    glm::vec3 base(0.0f);
    bool has_base = false;
    if (cmd_ == Cmd::Cad && !cad_pts_.empty()) {
        base = glm::vec3(cad_pts_.front());
        has_base = true;
    } else if (cmd_ != Cmd::Cad && cmd_stage_ >= 1) {
        base = cmd_base_;
        has_base = true;
    }
    if (has_base && !sketch_active_) sc.origin += sc.n * glm::dot(base - sc.origin, sc.n);
    // Tracking anchors: the command's own points (latest first), then the
    // points the cursor rested on.
    if (cmd_ == Cmd::Cad)
        for (auto it = cad_pts_.rbegin(); it != cad_pts_.rend(); ++it) sc.anchors.push_back(glm::vec3(*it));
    else if (is_sketch_cmd(cmd_) && sketch_active_)
        for (auto it = sketch_pts_.rbegin(); it != sketch_pts_.rend(); ++it)
            sc.anchors.push_back(glm::vec3(sketch_frame_.to_world(*it)));
    else if (has_base)
        sc.anchors.push_back(base);
    for (const glm::vec3& a : snap_acquired_) sc.anchors.push_back(a);
    return sc;
}

void App::snap_dwell(const SnapHit& h) {
    if (cmd_ != snap_anchor_cmd_) { // a new command starts with no acquired points
        snap_acquired_.clear();
        snap_anchor_cmd_ = cmd_;
        snap_dwell_t0_ = -1.0;
    }
    const bool point = h.type == SnapType::End || h.type == SnapType::Mid || h.type == SnapType::Cen ||
                       h.type == SnapType::Quad || h.type == SnapType::Intersection;
    if (!point) {
        snap_dwell_t0_ = -1.0;
        return;
    }
    const float same = 1e-6f * std::max(1.0f, scene_radius_);
    const double now = glfwGetTime();
    if (snap_dwell_t0_ < 0.0 || glm::length(h.point - snap_dwell_p_) > same) {
        snap_dwell_p_ = h.point;
        snap_dwell_t0_ = now;
        return;
    }
    if (now - snap_dwell_t0_ < 0.3) return; // rest a moment to acquire it
    for (const glm::vec3& a : snap_acquired_)
        if (glm::length(a - h.point) <= same) return;
    snap_acquired_.insert(snap_acquired_.begin(), h.point);
    if (snap_acquired_.size() > 3) snap_acquired_.pop_back();
}

void App::update_editor(int fb_w, int fb_h) {
    // An open sketch with no tool running: the pointer names entities and a
    // click selects them. A click that lands on nothing of the sketch falls
    // through to ordinary selection below.
    sketch_update_hover();
    {
        Trace t("    cad hover", 2.0);
        cad_update_hover();
    }
    sketch_drag_update(); // a press on sketch geometry that moves drags it (and is not a click)
    if (sketch_idle() && click_pending_ && !click_ctrl_ && sketch_idle_click())
        click_pending_ = false;
    if (emesh_.empty()) {
        // Sketching (and its clicks) must work before any body exists — a
        // grid sketch plus Extrude is how a part starts from nothing. Frame
        // rails likewise (W on the empty grid starts a frame), and the exact
        // tools that place points (a box, a curve). They snap to the grid and
        // track their own points here too: the first body starts on the grid.
        if (cmd_ != Cmd::None) {
            glm::vec3 ro, rd;
            cursor_ray(&ro, &rd);
            double mx = 0, my = 0;
            cursor_pos(&mx, &my);
            cur_snap_ = snap_.query(emesh_, glm::vec2((float)mx, (float)my), last_vp_, last_viewport_, ro, rd,
                                    snap_context(), kPickTolPx);
            snap_dwell(cur_snap_);
        } else {
            cur_snap_ = {};
        }
        if (cmd_ == Cmd::Cad) {
            if (const size_t cut = hint_.find("  > "); cut != std::string::npos) hint_.erase(cut);
            if (!numbuf_.empty()) hint_ += "  > " + numbuf_;
        }
        if (click_pending_) {
            click_pending_ = false;
            if (is_sketch_cmd(cmd_)) sketch_click();
            else if (is_frame_cmd(cmd_)) frame_click();
            else if (cmd_ == Cmd::Cad) cad_click();
        }
        return;
    }
    (void)fb_w;
    (void)fb_h;

    const bool shift = glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                       glfwGetKey(window_, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;

    if (cmd_ != Cmd::None) {
        // Snap query at the cursor (dragged verts excluded so a face can't snap
        // to itself).
        glm::vec3 ro, rd;
        cursor_ray(&ro, &rd);
        double mx = 0, my = 0;
        cursor_pos(&mx, &my);
        glm::vec2 cur((float)mx, (float)my);
        {
            Trace t("snap query", 1.0);
            cur_snap_ = snap_.query(emesh_, cur, last_vp_, last_viewport_, ro, rd, snap_context(),
                                    kPickTolPx, preview_active_ ? &moving_flags_ : nullptr);
        }
        snap_dwell(cur_snap_);

        // Live preview per command/stage.
        char buf[96];
        switch (cmd_) {
            case Cmd::Move:
            case Cmd::Copy:
                if (cmd_stage_ == 0) {
                    hint_ = (cmd_ == Cmd::Move) ? "MOVE: PICK BASE POINT"
                                                : "COPY: PICK BASE POINT";
                } else if (cur_snap_.valid()) {
                    glm::vec3 d = cur_snap_.point - cmd_base_;
                    cmd_dir_ = d;
                    cmd_value_ = glm::length(d);
                    preview_ = glm::translate(glm::mat4(1.0f), d);
                    std::snprintf(buf, sizeof(buf), "%s %.3f %s  (TYPE DIST + ENTER)",
                                  cmd_ == Cmd::Move ? "MOVE" : "COPY",
                                  cmd_value_ / unit_scale(), unit_label());
                    hint_ = buf;
                }
                break;
            case Cmd::PushPull:
                if (cur_snap_.valid() || true) {
                    // Offset = cursor ray's closest-approach parameter along the
                    // face normal line through the base point.
                    glm::vec3 w0 = ro - cmd_base_;
                    float a = 1.0f; // dot(n,n)
                    float b = glm::dot(cmd_dir_, rd);
                    float c = glm::dot(rd, rd);
                    float d = glm::dot(cmd_dir_, w0);
                    float e = glm::dot(rd, w0);
                    float denom = a * c - b * b;
                    float s = (std::fabs(denom) > 1e-9f) ? (b * e - c * d) / denom : 0.0f;
                    if (shift) s = std::round(s * 10.0f) / 10.0f; // coarse detent
                    cmd_value_ = s;
                    preview_ = glm::translate(glm::mat4(1.0f), cmd_dir_ * s);
                    std::snprintf(buf, sizeof(buf), "PUSHPULL %+.3f %s  (TYPE DIST + ENTER)",
                                  s / unit_scale(), unit_label());
                    hint_ = buf;
                }
                break;
            case Cmd::Rotate:
            case Cmd::Rotate3D: {
                int drag_stage = (cmd_ == Cmd::Rotate) ? 2 : 3;
                if (cmd_stage_ == 0)
                    hint_ = (cmd_ == Cmd::Rotate) ? "ROTATE: PICK CENTER"
                                                  : "ROTATE3D: PICK AXIS START";
                else if (cmd_ == Cmd::Rotate3D && cmd_stage_ == 1)
                    hint_ = "ROTATE3D: PICK AXIS END";
                else if (cmd_stage_ < drag_stage)
                    hint_ = "PICK REFERENCE POINT";
                else if (cur_snap_.valid()) {
                    float ang = signed_angle(cmd_ref_ - cmd_base_, cur_snap_.point - cmd_base_,
                                             cmd_axis_);
                    if (shift) ang = glm::radians(std::round(glm::degrees(ang) / 15.0f) * 15.0f);
                    cmd_value_ = glm::degrees(ang);
                    preview_ = rotate_about(cmd_base_, cmd_axis_, ang);
                    std::snprintf(buf, sizeof(buf), "ROTATE %+.1f DEG  (TYPE DEG + ENTER)",
                                  cmd_value_);
                    hint_ = buf;
                }
                break;
            }
            case Cmd::Scale:
            case Cmd::Scale1D:
                if (cmd_stage_ == 0)
                    hint_ = "SCALE: PICK ORIGIN";
                else if (cmd_stage_ == 1)
                    hint_ = "PICK REFERENCE POINT";
                else if (cur_snap_.valid()) {
                    float l0 = (cmd_ == Cmd::Scale1D)
                                   ? std::fabs(glm::dot(cmd_ref_ - cmd_base_, cmd_axis_))
                                   : glm::length(cmd_ref_ - cmd_base_);
                    float l1 = (cmd_ == Cmd::Scale1D)
                                   ? std::fabs(glm::dot(cur_snap_.point - cmd_base_, cmd_axis_))
                                   : glm::length(cur_snap_.point - cmd_base_);
                    float f = (l0 > 1e-9f) ? l1 / l0 : 1.0f;
                    if (shift) f = std::round(f * 20.0f) / 20.0f; // 0.05 detents
                    cmd_value_ = f;
                    preview_ = (cmd_ == Cmd::Scale1D)
                                   ? scale_axis(cmd_base_, cmd_axis_, f)
                                   : glm::translate(glm::mat4(1.0f), cmd_base_) *
                                         glm::scale(glm::mat4(1.0f), glm::vec3(f)) *
                                         glm::translate(glm::mat4(1.0f), -cmd_base_);
                    std::snprintf(buf, sizeof(buf), "%s x%.3f  (TYPE FACTOR + ENTER)",
                                  cmd_ == Cmd::Scale ? "SCALE" : "SCALE1D", f);
                    hint_ = buf;
                }
                break;
            default:
                break;
        }
        // Numeric entry rides on the command hint. Commands that do not
        // rewrite their hint every frame (a rail waiting for its start click)
        // must not accumulate one copy per frame.
        if (const size_t cut = hint_.find("  > "); cut != std::string::npos) hint_.erase(cut);
        if (!numbuf_.empty()) hint_ += "  > " + numbuf_;
    } else {
        cur_snap_ = SnapHit{};
        if (!orbiting_ && !panning_ && !ui_.wants_mouse() && !marquee_ && !rh_.active)
            hover_ = pick(edit_mode_); // (a held rail handle owns the pointer)
        else
            hover_ = -1;
        if (edit_mode_ == EditMode::Point || edit_mode_ == EditMode::Edge ||
            (sel_kind_ == EditMode::Object && !sel_.empty()))
            update_occlusion();

        // Marquee tracking: a held LMB that travels arms the rectangle.
        if (lmb_down_) {
            double mx = 0, my = 0;
            cursor_pos(&mx, &my);
            marquee_b_ = glm::vec2((float)mx, (float)my);
            if (!marquee_ && !sk_dragging_ && !sk_drag_ref_.valid() && glm::length(marquee_b_ - marquee_a_) > 5.0f)
                marquee_ = true;
        }
    }

    update_rail_handles(); // frame rails: grab an end or the body (before the gumball)
    update_gumball();

    if (marquee_finalize_) {
        marquee_finalize_ = false;
        marquee_ = false;
        // Left-to-right drag = WINDOW (element fully inside); right-to-left =
        // CROSSING (any part touches). Rhino semantics.
        const bool crossing = marquee_b_.x < marquee_a_.x;
        glm::vec2 lo = glm::min(marquee_a_, marquee_b_);
        glm::vec2 hi = glm::max(marquee_a_, marquee_b_);

        std::vector<uint8_t> inside(emesh_.pos.size(), 0);
        for (size_t v = 0; v < emesh_.pos.size(); ++v) {
            glm::vec2 px;
            if (project_px(last_vp_, last_viewport_, emesh_.pos[v], &px))
                inside[v] = px.x >= lo.x && px.x <= hi.x && px.y >= lo.y && px.y <= hi.y;
        }
        auto verts_pass = [&](const std::vector<uint32_t>& vs) {
            if (vs.empty()) return false;
            if (crossing) {
                for (uint32_t v : vs)
                    if (inside[v]) return true;
                return false;
            }
            for (uint32_t v : vs)
                if (!inside[v]) return false;
            return true;
        };

        std::vector<uint32_t> hits;
        switch (edit_mode_) {
            case EditMode::Object:
                for (uint32_t s = 0; s < emesh_.solid_count; ++s)
                    if (verts_pass(emesh_.solid_verts(s))) hits.push_back(s);
                break;
            case EditMode::Face:
                for (uint32_t f = 0; f < (uint32_t)emesh_.faces.size(); ++f)
                    if (!emesh_.faces[f].tris.empty() && verts_pass(emesh_.face_verts(f)))
                        hits.push_back(f);
                break;
            case EditMode::Edge:
                for (uint32_t ei = 0; ei < (uint32_t)emesh_.edges.size(); ++ei) {
                    const EditMesh::Edge& ed = emesh_.edges[ei];
                    if (!ed.feature) continue;
                    bool a_in = inside[ed.v0], b_in = inside[ed.v1];
                    if (crossing ? (a_in || b_in) : (a_in && b_in)) hits.push_back(ei);
                }
                break;
            case EditMode::Point:
                for (uint32_t v : feature_verts_)
                    if (inside[v]) hits.push_back(v);
                break;
        }

        if (sel_kind_ != edit_mode_) sel_.clear();
        sel_kind_ = edit_mode_;
        if (!click_shift_) sel_.clear();
        for (uint32_t id : hits)
            if (std::find(sel_.begin(), sel_.end(), id) == sel_.end()) sel_.push_back(id);
    }

    if (click_pending_) {
        click_pending_ = false;
        if (cmd_ != Cmd::None) {
            advance_command();
        } else {
            if (edit_mode_ == EditMode::Point && pick_nurbs_control()) return;
            // A bound assembly is clicked as components, not as loose bodies.
            if (workshop_bound_ && (edit_mode_ == EditMode::Object || tree_tool_ != TreeTool::None) &&
                tree_click(click_shift_))
                return;
            int id = pick(edit_mode_);
            if (click_ctrl_ && edit_mode_ == EditMode::Edge && sel_kind_ == EditMode::Edge && !sel_.empty() && id >= 0) {
                auto loop = edge_loop_between(emesh_, sel_.back(), uint32_t(id));
                if (!loop.empty()) {
                    if (!click_shift_) sel_.clear();
                    for (auto edge : loop) if (std::find(sel_.begin(), sel_.end(), edge) == sel_.end()) sel_.push_back(edge);
                    ++selection_epoch_; hint_ = "EDGE LOOP SELECTED";
                } else hint_ = "PICK TWO EDGES ON THE SAME UNAMBIGUOUS CLOSED FACE LOOP";
                click_ctrl_ = false;
                return;
            }
            if (id >= 0) ++selection_epoch_;
            if (sel_kind_ != edit_mode_) sel_.clear();
            sel_kind_ = edit_mode_;
            // An exact edge is picked whole: every segment it was tessellated into.
            if (cad_mode_ && edit_mode_ == EditMode::Edge && id >= 0 && !cad_edge_group((uint32_t)id).empty()) {
                const std::vector<uint32_t>& group = cad_edge_group((uint32_t)id);
                const bool had = std::find(sel_.begin(), sel_.end(), (uint32_t)id) != sel_.end();
                if (!click_shift_) sel_.clear();
                for (uint32_t g : group) {
                    auto it = std::find(sel_.begin(), sel_.end(), g);
                    if (click_shift_ && had) {
                        if (it != sel_.end()) sel_.erase(it);
                    } else if (it == sel_.end()) {
                        sel_.push_back(g);
                    }
                }
                return;
            }
            if (id < 0) {
                if (!click_shift_) sel_.clear();
            } else if (click_shift_) {
                auto it = std::find(sel_.begin(), sel_.end(), (uint32_t)id);
                if (it != sel_.end())
                    sel_.erase(it);
                else
                    sel_.push_back((uint32_t)id);
            } else {
                sel_.assign(1, (uint32_t)id);
            }
        }
    }
}

void App::draw_editor_overlay() {
    using namespace theme;
    // Geometry annotations belong above the scene and below windows, so a
    // shortcut/editor panel can cover the viewport without gizmos on its text.
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    draw_sketch_overlay(dl); // sketches exist independently of bodies
    draw_frame_overlay(dl);  // rails/joints/slot guides likewise
    draw_cad_overlay(dl);    // curves, finished sketches, picks of exact tools
    if (emesh_.empty()) return;

    auto world_px = [&](glm::vec3 p, glm::vec2* out) {
        // Overlay tracks the live preview for moving verts (caller pre-applies).
        return project_px(last_vp_, last_viewport_, p, out);
    };
    auto vert_pos = [&](uint32_t v) {
        glm::vec3 p = emesh_.pos[v];
        if (preview_active_ && v < moving_flags_.size() && moving_flags_[v])
            p = glm::vec3(preview_ * glm::vec4(p, 1.0f));
        return p;
    };

    // --- face/solid fills ------------------------------------------------------
    auto fill_face = [&](uint32_t f, ImU32 col) {
        if (f >= emesh_.faces.size()) return;
        // Adjacent tris must tile EXACTLY: AA fill overlaps shared edges and
        // draws the triangulation as seams over what is ONE logical face.
        ImDrawListFlags keep = dl->Flags;
        dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
        struct Restore { ImDrawList* d; ImDrawListFlags f; ~Restore() { d->Flags = f; } }
            restore{dl, keep};
        for (uint32_t t : emesh_.faces[f].tris) {
            const glm::uvec3& tr = emesh_.tris[t];
            glm::vec2 a, b, c;
            if (world_px(vert_pos(tr.x), &a) && world_px(vert_pos(tr.y), &b) &&
                world_px(vert_pos(tr.z), &c))
                dl->AddTriangleFilled(ImVec2(a.x, a.y), ImVec2(b.x, b.y), ImVec2(c.x, c.y),
                                      col);
        }
    };

    const ImU32 sel_fill = ImGui::ColorConvertFloat4ToU32(
        ImVec4(lin(ORANGE).x, lin(ORANGE).y, lin(ORANGE).z, 0.28f));
    const ImU32 sel_line = u32(ORANGE);

    // Object mode: the picked thing's OUTER CONTOUR in orange. Not every
    // feature edge: a T-slot rail has dozens and would read as a solid orange
    // bar. The light orange wash is drawn on the GPU (app.cpp, mesh.frag mode
    // 4) over the visible surface only — as 2D triangles here it stacked once
    // per inner wall and turned a rail solid orange.
    const bool ortho_view = camera_.ortho();
    const glm::vec3 eye = camera_.position();
    const glm::vec3 back = glm::vec3(glm::inverse(camera_.view())[2]);
    auto tri_normal = [&](uint32_t t) {
        const glm::uvec3& tr = emesh_.tris[t];
        return glm::cross(vert_pos(tr.y) - vert_pos(tr.x), vert_pos(tr.z) - vert_pos(tr.x));
    };
    auto silhouette = [&](const EditMesh::Edge& e) {
        if (e.t0 == EditMesh::kNone || e.t1 == EditMesh::kNone) return true; // an open rim
        const glm::vec3 view = ortho_view ? back : eye - 0.5f * (vert_pos(e.v0) + vert_pos(e.v1));
        return glm::dot(tri_normal(e.t0), view) * glm::dot(tri_normal(e.t1), view) <= 0.0f;
    };
    if (sel_kind_ == EditMode::Object && !sel_.empty()) {
        std::vector<uint8_t> chosen(emesh_.solid_count, 0);
        for (uint32_t s : sel_)
            if (s < chosen.size()) chosen[s] = 1;
        // Only the OUTER contour is orange: a silhouette edge with the
        // selection on one side only (a ray a few pixels out to either side
        // misses it). The contours inside a T-slot have the part on both.
        int ww = 0, wh = 0;
        glfwGetWindowSize(window_, &ww, &wh);
        const glm::mat4 inv_vp = glm::inverse(last_vp_);
        auto px_ray = [&](glm::vec2 px, glm::vec3* ro, glm::vec3* rd) {
            const float nx = 2.0f * px.x / (float)std::max(ww, 1) - 1.0f;
            const float ny = 1.0f - 2.0f * px.y / (float)std::max(wh, 1);
            const glm::vec4 pn = inv_vp * glm::vec4(nx, ny, 0.0f, 1.0f);
            const glm::vec4 pf = inv_vp * glm::vec4(nx, ny, 1.0f, 1.0f);
            *ro = glm::vec3(pn) / pn.w;
            *rd = glm::normalize(glm::vec3(pf) / pf.w - *ro);
        };
        std::vector<uint8_t> others(emesh_.solid_count, 1); // the ray sees only the selection
        for (uint32_t s : sel_)
            if (s < others.size()) others[s] = 0;
        const RayBvh& tree = bvh();
        auto on_selection = [&](glm::vec2 px) {
            glm::vec3 ro, rd;
            px_ray(px, &ro, &rd);
            EditMesh::RayHit h;
            return tree.raycast(emesh_, ro, rd, &h, &others);
        };
        int budget = 4000; // ray tests per frame
        const ImU32 dim = (sel_line & 0x00FFFFFFu) | 0x38000000u; // occluded: ~22% alpha
        for (const auto& e : emesh_.edges) {
            const uint32_t t = (e.t0 != EditMesh::kNone) ? e.t0 : e.t1;
            if (t == EditMesh::kNone || t >= emesh_.tri_solid.size()) continue;
            const uint32_t s = emesh_.tri_solid[t];
            if (s >= chosen.size() || !chosen[s] || !silhouette(e)) continue;
            glm::vec2 a, b;
            if (!world_px(vert_pos(e.v0), &a) || !world_px(vert_pos(e.v1), &b)) continue;
            const bool hidden = e.v0 < vert_occluded_.size() && e.v1 < vert_occluded_.size() &&
                                vert_occluded_[e.v0] && vert_occluded_[e.v1];
            // Occluded contour stays (dim): it finds a selected part behind others.
            if (budget <= 0) break;
            budget -= 2;
            const glm::vec2 mid = 0.5f * (a + b);
            glm::vec2 d = b - a;
            const float len = glm::length(d);
            const glm::vec2 n = len > 1e-3f ? glm::vec2(-d.y, d.x) / len : glm::vec2(0.0f, 1.0f);
            if (on_selection(mid + n * 3.0f) && on_selection(mid - n * 3.0f)) continue; // inside
            dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), hidden ? dim : sel_line, 2.5f);
        }
    }
    if (sel_kind_ == EditMode::Face)
        for (uint32_t f : sel_) fill_face(f, sel_fill);
    else if (sel_kind_ == EditMode::Edge)
        for (uint32_t e : sel_)
            if (e < emesh_.edges.size()) {
                glm::vec2 a, b;
                if (world_px(vert_pos(emesh_.edges[e].v0), &a) &&
                    world_px(vert_pos(emesh_.edges[e].v1), &b))
                    dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), sel_line, 5.0f);
            }
    if (sel_kind_ == EditMode::Point)
        for (uint32_t v : sel_) {
            glm::vec2 px;
            if (world_px(vert_pos(v), &px)) {
                dl->AddCircleFilled(ImVec2(px.x, px.y), 5.5f, sel_line);
                dl->AddCircle(ImVec2(px.x, px.y), 9.0f, sel_line, 0, 2.0f);
            }
        }

    // --- hover pre-highlight (mode color, DESIGN.md four-color rule) ------------
    if (cmd_ == Cmd::None && hover_ >= 0) {
        switch (edit_mode_) {
            case EditMode::Object:
                break; // the hover wash is drawn on the GPU (app.cpp): visible surface only
            case EditMode::Face: {
                const ImU32 c = ImGui::ColorConvertFloat4ToU32(
                    ImVec4(lin(ORANGE).x, lin(ORANGE).y, lin(ORANGE).z, 0.14f));
                fill_face((uint32_t)hover_, c);
                break;
            }
            case EditMode::Edge:
                if ((size_t)hover_ < emesh_.edges.size()) {
                    std::vector<uint32_t> one = {(uint32_t)hover_};
                    const std::vector<uint32_t>& group =
                        cad_mode_ && !cad_edge_group((uint32_t)hover_).empty() ? cad_edge_group((uint32_t)hover_) : one;
                    for (uint32_t e : group) {
                        glm::vec2 a, b;
                        if (world_px(vert_pos(emesh_.edges[e].v0), &a) && world_px(vert_pos(emesh_.edges[e].v1), &b))
                            dl->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), u32(GREEN), 4.0f);
                    }
                }
                break;
            case EditMode::Point: {
                glm::vec2 px;
                if (world_px(vert_pos((uint32_t)hover_), &px)) {
                    dl->AddCircleFilled(ImVec2(px.x, px.y), 5.0f, u32(ORANGE));
                    dl->AddCircle(ImVec2(px.x, px.y), 9.0f, u32(ORANGE), 0, 2.0f);
                }
                break;
            }
        }
    }

    // Point mode: show every grabbable corner (like control points) — visible
    // ones solid, occluded ones a whisper so they never read as misaligned.
    if (edit_mode_ == EditMode::Point && feature_verts_.size() < 20000) {
        const ImU32 c_vis = ImGui::ColorConvertFloat4ToU32(
            ImVec4(lin(ORANGE).x, lin(ORANGE).y, lin(ORANGE).z, 0.90f));
        const ImU32 c_hid = ImGui::ColorConvertFloat4ToU32(
            ImVec4(lin(ORANGE).x, lin(ORANGE).y, lin(ORANGE).z, 0.18f));
        for (uint32_t v : feature_verts_) {
            if (v < vert_solid_.size()) {
                uint32_t sld = vert_solid_[v];
                if (sld < solid_hidden_.size() && solid_hidden_[sld]) continue;
            }
            glm::vec2 px;
            if (world_px(vert_pos(v), &px)) {
                bool hid = v < vert_occluded_.size() && vert_occluded_[v];
                dl->AddCircleFilled(ImVec2(px.x, px.y), 3.8f, hid ? c_hid : c_vis, 12);
            }
        }
    }

    if (cmd_ == Cmd::None) draw_gumball(dl);
    draw_rail_handles(dl); // over the selection outline, like the gumball
    if (gum_.kind != 0) {
        double mx = 0, my = 0;
        cursor_pos(&mx, &my);
        const char* cap = (gum_.kind == 1) ? "MOVE" : (gum_.kind == 2) ? "DEG" : "FACTOR";
        char buf[32];
        if (gum_.kind == 3) std::snprintf(buf, sizeof(buf), "%.2f", gum_value_);
        else if (gum_.kind == 1)
            std::snprintf(buf, sizeof(buf), "%+.2f", gum_value_ / unit_scale());
        else std::snprintf(buf, sizeof(buf), "%+.2f", gum_value_);
        dl->AddText(ImVec2((float)mx + 20, (float)my + 12), u32(MUTE), cap);
        dl->AddText(ui_.mono_big(), 42.0f, ImVec2((float)mx + 18, (float)my + 26), u32(ORANGE), buf);
    }

    // --- marquee rectangle --------------------------------------------------------
    if (marquee_) {
        const bool crossing = marquee_b_.x < marquee_a_.x;
        ImVec2 lo(std::min(marquee_a_.x, marquee_b_.x), std::min(marquee_a_.y, marquee_b_.y));
        ImVec2 hi(std::max(marquee_a_.x, marquee_b_.x), std::max(marquee_a_.y, marquee_b_.y));
        ImU32 fill = ImGui::ColorConvertFloat4ToU32(
            ImVec4(lin(INK).x, lin(INK).y, lin(INK).z, crossing ? 0.04f : 0.07f));
        dl->AddRectFilled(lo, hi, fill);
        ImU32 line = u32(crossing ? GREEN : INK);
        if (!crossing) {
            dl->AddRect(lo, hi, line, 0.0f, 0, 1.0f);
        } else {
            auto dash = [&](ImVec2 a, ImVec2 b) {
                float len = std::hypot(b.x - a.x, b.y - a.y);
                if (len < 1.0f) return;
                float ux = (b.x - a.x) / len, uy = (b.y - a.y) / len;
                for (float s0 = 0; s0 < len; s0 += 8.0f) {
                    float s1 = std::min(s0 + 4.0f, len);
                    dl->AddLine(ImVec2(a.x + ux * s0, a.y + uy * s0),
                                ImVec2(a.x + ux * s1, a.y + uy * s1), line, 1.0f);
                }
            };
            dash(lo, ImVec2(hi.x, lo.y));
            dash(ImVec2(hi.x, lo.y), hi);
            dash(hi, ImVec2(lo.x, hi.y));
            dash(ImVec2(lo.x, hi.y), lo);
        }
    }

    // --- snap glyph + live readout ----------------------------------------------
    if (cmd_ != Cmd::None && !is_sketch_cmd(cmd_) && cur_snap_.valid()) {
        const ImU32 c = u32(BLUE);
        ImVec2 p(cur_snap_.px.x, cur_snap_.px.y);
        switch (cur_snap_.type) {
            case SnapType::End:
                dl->AddRect(ImVec2(p.x - 5, p.y - 5), ImVec2(p.x + 5, p.y + 5), c, 0.0f, 0, 2.0f);
                break;
            case SnapType::Mid:
                dl->AddTriangle(ImVec2(p.x, p.y - 6), ImVec2(p.x - 6, p.y + 5),
                                ImVec2(p.x + 6, p.y + 5), c, 2.0f);
                break;
            case SnapType::Cen:
                dl->AddCircle(p, 6.0f, c, 0, 2.0f);
                dl->AddCircleFilled(p, 1.5f, c);
                break;
            case SnapType::OnEdge:
                dl->AddLine(ImVec2(p.x - 6, p.y - 6), ImVec2(p.x + 6, p.y + 6), c, 2.0f);
                dl->AddLine(ImVec2(p.x - 6, p.y + 6), ImVec2(p.x + 6, p.y - 6), c, 2.0f);
                break;
            case SnapType::Quad:
                dl->AddQuad(ImVec2(p.x, p.y - 6), ImVec2(p.x + 6, p.y), ImVec2(p.x, p.y + 6),
                            ImVec2(p.x - 6, p.y), c, 2.0f);
                break;
            case SnapType::Intersection:
                dl->AddCircle(p, 7.0f, c, 0, 1.5f);
                dl->AddLine(ImVec2(p.x - 4, p.y - 4), ImVec2(p.x + 4, p.y + 4), c, 2.0f);
                dl->AddLine(ImVec2(p.x - 4, p.y + 4), ImVec2(p.x + 4, p.y - 4), c, 2.0f);
                break;
            case SnapType::Grid:
                dl->AddLine(ImVec2(p.x - 5, p.y), ImVec2(p.x + 6, p.y), c, 1.5f);
                dl->AddLine(ImVec2(p.x, p.y - 5), ImVec2(p.x, p.y + 6), c, 1.5f);
                break;
            default:
                dl->AddCircleFilled(p, 2.5f, c);
                break;
        }
        // Tracking: a dashed line back to each anchor the point is in line with.
        auto track_line = [&](const glm::vec3& from) {
            glm::vec2 a;
            if (!project_px(last_vp_, last_viewport_, from, &a)) return;
            const ImVec2 A(a.x, a.y);
            const float len = std::hypot(p.x - A.x, p.y - A.y);
            const ImU32 faint = (c & 0x00ffffffu) | 0xb0000000u;
            for (float s = 0.0f; s < len; s += 9.0f) {
                const float e = std::min(s + 5.0f, len);
                dl->AddLine(ImVec2(A.x + (p.x - A.x) * s / len, A.y + (p.y - A.y) * s / len),
                            ImVec2(A.x + (p.x - A.x) * e / len, A.y + (p.y - A.y) * e / len), faint, 1.0f);
            }
            dl->AddCircleFilled(A, 2.5f, c);
        };
        if (cur_snap_.type == SnapType::Track || cur_snap_.type == SnapType::Intersection)
            track_line(cur_snap_.from);
        if (cur_snap_.type == SnapType::Intersection) track_line(cur_snap_.from2);
        char track_label[48] = "";
        if (cur_snap_.type == SnapType::Track) {
            static const char* kAxis[3] = {"X", "Y", "Z"};
            std::snprintf(track_label, sizeof track_label, "%s %.3f", kAxis[std::clamp(cur_snap_.axis, 0, 2)],
                          glm::length(cur_snap_.point - cur_snap_.from) / unit_scale());
        }
        const char* nm = track_label[0] ? track_label : snap_name(cur_snap_.type);
        if (nm[0]) {
            ImVec2 ts = ImGui::CalcTextSize(nm);
            ImVec2 t0(p.x + 12, p.y - 9);
            dl->AddRect(ImVec2(t0.x - 4, t0.y - 2), ImVec2(t0.x + ts.x + 4, t0.y + ts.y + 2),
                        c, 0.0f, 0, 1.0f);
            dl->AddText(t0, c, nm);
        }

        // Readout near the cursor while dragging — OP-1 style: a small muted
        // caption over a huge thin numeral (the "FDB 45 / SPEED 45" language).
        if (preview_active_ && cmd_ != Cmd::None) {
            const char* cap = "";
            char buf[32];
            switch (cmd_) {
                case Cmd::Rotate:
                case Cmd::Rotate3D:
                    cap = "DEG";
                    std::snprintf(buf, sizeof(buf), "%+.1f", cmd_value_);
                    break;
                case Cmd::Scale:
                case Cmd::Scale1D:
                    cap = "FACTOR";
                    std::snprintf(buf, sizeof(buf), "%.3f", cmd_value_);
                    break;
                case Cmd::PushPull:
                    cap = unit_label(); // dimension readouts speak the unit
                    std::snprintf(buf, sizeof(buf), "%+.2f", cmd_value_ / unit_scale());
                    break;
                default:
                    cap = unit_label();
                    std::snprintf(buf, sizeof(buf), "%.2f", cmd_value_ / unit_scale());
                    break;
            }
            ImVec2 rp(p.x + 18, p.y + 12);
            dl->AddText(ImVec2(rp.x + 2, rp.y), u32(MUTE), cap);
            dl->AddText(ui_.mono_big(), 42.0f, ImVec2(rp.x, rp.y + 14), u32(ORANGE), buf);
        }
    }
}

void App::on_char(GLFWwindow* w, unsigned int codepoint) {
    auto* app = static_cast<App*>(glfwGetWindowUserPointer(w));
    if (app->ui_.wants_keyboard()) return;
    // A number goes to the running command, or, in an open sketch, to the
    // entity or relation the pointer rests on / the user clicked.
    const bool sketch_target = app->sketch_idle() &&
                               (app->sk_hot_.valid() || !app->sk_sel_.empty() ||
                                app->sk_sel_relation_ != 0 || app->sk_hot_relation_ != 0);
    if (app->cmd_ == Cmd::None && !sketch_target && !app->tree_value_target() && !app->rh_.active)
        return;
    char ch = (char)codepoint;
    if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '-') app->numbuf_.push_back(ch);
}

} // namespace photon
