// Drag and drop. A file dropped on Carbon comes in where it was dropped: on
// the body under the pointer, or on the grid. A .carbon document, or anything
// dropped on an empty window, opens instead, exactly like double-clicking it.
//
// Into an exact document, STEP / IGES / BREP become an exact Import feature
// (read on a worker thread, so the window never stalls on a big vendor file)
// followed by a Move that sets the part's footprint on the drop point: one undo
// step, and the Move is an ordinary timeline feature to retype later. Meshes go
// in as mesh bodies. Into a mesh document everything is appended as new bodies.
#include "app.hpp"

#include "cad/document_json.hpp"
#include "mesh_loader.hpp"
#include "rich_loader.hpp"
#include "step_loader.hpp"
#include "trace.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <map>

namespace photon {

namespace {

std::string lower_ext(const std::string& path) {
    std::string e = std::filesystem::path(path).extension().string();
    for (char& c : e) c = (char)std::tolower((unsigned char)c);
    return e;
}

bool exact_format(const std::string& ext) {
    return ext == ".step" || ext == ".stp" || ext == ".iges" || ext == ".igs" || ext == ".brep" ||
           ext == ".brp";
}

// "Contact Block (rev 2).STEP" -> "ContactBlockrev2": a feature name.
std::string feature_name(const std::string& path) {
    std::string n;
    for (char c : std::filesystem::path(path).stem().string())
        if (std::isalnum((unsigned char)c)) n.push_back(c);
    if (n.empty() || std::isdigit((unsigned char)n[0])) n = "Part" + n;
    return n.substr(0, 32);
}

std::string shout(std::string s) {
    for (char& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

} // namespace

bool App::drop_point(glm::vec3* out) const {
    // Where the pointer is. Some compositors send no pointer motion during a
    // drag, so a pointer outside the window means the middle of the view.
    double mx = 0, my = 0;
    cursor_pos(&mx, &my);
    int ww = 0, wh = 0;
    glfwGetWindowSize(window_, &ww, &wh);
    if (mx < 0 || my < 0 || mx > ww || my > wh) {
        mx = 0.5 * ww;
        my = 0.5 * wh;
    }
    const float nx = 2.0f * (float)mx / std::max(ww, 1) - 1.0f;
    const float ny = 1.0f - 2.0f * (float)my / std::max(wh, 1);
    const glm::mat4 inv = glm::inverse(last_vp_);
    const glm::vec4 pn = inv * glm::vec4(nx, ny, 0.0f, 1.0f);
    const glm::vec4 pf = inv * glm::vec4(nx, ny, 1.0f, 1.0f);
    const glm::vec3 ro = glm::vec3(pn) / pn.w;
    const glm::vec3 rd = glm::normalize(glm::vec3(pf) / pf.w - ro);
    // A point of a body near the pointer (a face's centre), else the face
    // under it, else the grid; never slid along an edge.
    SnapContext sc = snap_context();
    sc.anchors.clear();
    sc.edges = false;
    const SnapHit h = snap_.query(emesh_, glm::vec2((float)mx, (float)my), last_vp_, last_viewport_, ro, rd, sc,
                                  12.0f); // editor.cpp kPickTolPx
    if (!h.valid()) return false;
    *out = h.point;
    return true;
}

void App::drop_files(const std::vector<std::string>& files) {
    if (files.empty()) return;
    for (const std::string& f : files)
        if (lower_ext(f) == ".carbon") { // a document opens; it never merges
            load_file(f);
            return;
        }
    const bool empty = emesh_.empty() && (!cad_mode_ || cad_doc_.features.empty());
    if (empty || transform_active()) {
        if (!transform_active()) load_file(files.front());
        return;
    }
    if (pending_step_.active() || !drop_jobs_.empty()) {
        hint_ = "STILL IMPORTING \xC2\xB7 DROP AGAIN WHEN IT LANDS";
        return;
    }
    if (cmd_ != Cmd::None) cancel_command(true);
    glm::vec3 at(0.0f);
    if (!drop_point(&at)) at = glm::vec3(0.0f);
    // Several files at once land side by side along x.
    float x = 0.0f;
    for (const std::string& f : files) {
        float width = 0.0f;
        if (insert_dropped(f, at + glm::vec3(x, 0.0f, 0.0f), &width)) x += width * 1.15f + 1e-3f;
    }
}

bool App::insert_dropped(const std::string& path, const glm::vec3& at, float* width) {
    const std::string ext = lower_ext(path);
    const std::string name = feature_name(path);
    if (cad_mode_) {
        if (exact_format(ext)) {
            // Read off the main thread; poll_drops() places it when it lands.
            DropJob job;
            job.path = path;
            job.name = name;
            job.at = at;
            job.t0 = glfwGetTime();
            job.result = std::async(std::launch::async, [path] {
                DropResult r;
                r.ok = cad::import_file(path, &r.im, &r.err);
                return r;
            });
            drop_jobs_.push_back(std::move(job));
            hint_ = "IMPORTING " + shout(name) + " \xC2\xB7 EXACT";
            return false; // its width is known when it lands
        }
        return cad_insert_mesh(path, at, width);
    }
    // A mesh document: STEP goes through the cached worker, placed on landing.
    if (file_is_step(path)) {
        PendingStepLoad request;
        request.kind = PendingStepLoad::Kind::InsertItem;
        request.path = path;
        request.item_name = name;
        request.place = true;
        request.place_at = at;
        begin_step_load(std::move(request));
        return false;
    }
    std::string err, note;
    EditMesh loaded;
    if (file_is_rich(path)) {
        if (!load_rich(path, &loaded, &err, &note)) {
            hint_ = "DROP: " + err;
            return false;
        }
    } else {
        Mesh m = load_mesh(path, &err, &note);
        if (m.empty()) {
            hint_ = "DROP: " + (err.empty() ? std::string("NOTHING TO IMPORT") : err);
            return false;
        }
        loaded = EditMesh::from_mesh(m);
    }
    if (loaded.empty()) {
        hint_ = "DROP: EMPTY GEOMETRY";
        return false;
    }
    place_on(&loaded, at);
    if (width) *width = loaded.bmax.x - loaded.bmin.x;
    backup_ = emesh_;
    push_undo();
    const uint32_t first = emesh_.solid_count;
    emesh_.append(loaded);
    for (uint32_t s = first; s < emesh_.solid_count; ++s) import_src_.push_back({s, path});
    sel_.clear();
    for (uint32_t s = first; s < emesh_.solid_count; ++s) sel_.push_back(s);
    sel_kind_ = edit_mode_ = EditMode::Object;
    hover_ = -1;
    dirty_ = true;
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
    hint_ = "DROPPED " + shout(name) + (note.empty() ? std::string() : " \xC2\xB7 " + note);
    return true;
}

void App::place_on(EditMesh* m, const glm::vec3& at) const {
    // The footprint's centre on the drop point, resting on it.
    m->recompute_bounds();
    const glm::vec3 foot(0.5f * (m->bmin.x + m->bmax.x), 0.5f * (m->bmin.y + m->bmax.y), m->bmin.z);
    std::vector<uint32_t> all(m->pos.size());
    for (uint32_t i = 0; i < (uint32_t)all.size(); ++i) all[i] = i;
    m->transform_verts(all, glm::translate(glm::mat4(1.0f), at - foot));
}

bool App::cad_insert_import(const cad::ImportF& im, const std::string& name, const glm::vec3& at,
                            float* width, const std::vector<int>* piece_material,
                            const std::vector<ImportedMaterial>* table) {
    if (!cad::kernel_available()) {
        hint_ = "THIS CARBON WAS BUILT WITHOUT THE EXACT KERNEL";
        return false;
    }
    if (!cad_eval_) cad_eval_ = std::make_unique<cad::Evaluator>();
    cad::Document d = cad_doc_;
    d.units = units_;
    const uint32_t id = d.add(cad::Feature{0, name, false, im});
    if (piece_material) {
        // The file's materials join the document's table (equal ones shared);
        // each piece's body wears its own.
        std::vector<int> remap;
        if (table)
            for (const ImportedMaterial& m : *table) {
                auto it = std::find(d.materials.begin(), d.materials.end(), m);
                int idx = (int)(it - d.materials.begin());
                if (it == d.materials.end()) {
                    if (kMaterialCount + d.materials.size() > 255) {
                        remap.push_back(-1); // table full: DEFAULT
                        continue;
                    }
                    d.materials.push_back(m);
                }
                remap.push_back(kMaterialCount + idx);
            }
        for (uint32_t piece = 0; piece < (uint32_t)piece_material->size(); ++piece) {
            int mat = (*piece_material)[piece];
            if (material_is_imported(mat))
                mat = mat - kMaterialCount < (int)remap.size() ? remap[mat - kMaterialCount] : -1;
            if (mat > 0) d.style_for(cad::BodyKey{id, piece}).material = mat;
        }
    }
    // Where its bodies sit as read, so the Move can set them down.
    std::vector<std::pair<uint32_t, std::string>> errs;
    std::string why;
    if (!cad::resolve(&d, &errs, &why)) {
        hint_ = "PARAMETERS: " + why;
        return false;
    }
    glm::dvec3 lo(1e300), hi(-1e300);
    cad::MoveF mv;
    {
        Trace t("drop: probe evaluate");
        const cad::Evaluation probe = cad_eval_->run(d, errs);
        for (const cad::BodyInfo& b : probe.model.bodies())
            if (b.key.feature == id) {
                lo = glm::min(lo, b.bmin);
                hi = glm::max(hi, b.bmax);
                mv.bodies.push_back(b.key);
            }
    }
    if (mv.bodies.empty()) {
        hint_ = "DROP: NOTHING TO IMPORT IN " + shout(name);
        return false;
    }
    const glm::dvec3 foot(0.5 * (lo.x + hi.x), 0.5 * (lo.y + hi.y), lo.z);
    mv.matrix = glm::translate(glm::dmat4(1.0), glm::dvec3(at) - foot);
    if (width) *width = (float)(hi.x - lo.x);
    const uint32_t moved = d.add(cad::Feature{0, "", false, mv});
    if (!cad_commit(std::move(d), "DROPPED " + shout(name), moved)) return false;
    edit_mode_ = sel_kind_ = EditMode::Object;
    sel_.clear();
    for (uint32_t i = 0; i < (uint32_t)cad_ev_.model.bodies().size(); ++i)
        if (cad_ev_.model.bodies()[i].key.feature == id) sel_.push_back(i);
    return true;
}

bool App::cad_insert_mesh(const std::string& path, const glm::vec3& at, float* width) {
    // A mesh joins the exact document as mesh bodies: one per object of the
    // file (glTF / USD / COLLADA / FBX nodes, 3MF build items, 3DM objects,
    // connected pieces of an OBJ/STL/PLY).
    std::string err, note;
    EditMesh m;
    if (file_is_rich(path)) {
        if (!load_rich(path, &m, &err, &note)) {
            hint_ = "DROP: " + err;
            return false;
        }
    } else {
        Mesh raw = load_mesh(path, &err, &note);
        if (raw.empty()) {
            hint_ = "DROP: " + (err.empty() ? std::string("NOTHING TO IMPORT") : err);
            return false;
        }
        m = EditMesh::from_mesh(raw);
    }
    if (m.empty()) {
        hint_ = "DROP: EMPTY GEOMETRY";
        return false;
    }
    // One body per object and material of the file: the OBJ's MTL comes in
    // with it, a body per material group wearing its material.
    std::vector<uint32_t> group(m.tris.size(), 0);
    std::vector<int> piece_material;
    std::map<std::pair<uint32_t, int>, uint32_t> groups;
    for (size_t t = 0; t < m.tris.size(); ++t) {
        const uint32_t solid = t < m.tri_solid.size() ? m.tri_solid[t] : 0;
        const int mat = t < m.tri_material.size() ? (int)m.tri_material[t] : 0;
        auto [it, fresh] = groups.emplace(std::make_pair(solid, mat), (uint32_t)groups.size());
        if (fresh) piece_material.push_back(mat);
        group[t] = it->second;
    }
    cad::ImportF im;
    if (!cad::import_mesh(m.pos, m.tris, group, path, &im, &err)) {
        hint_ = "DROP: " + err;
        return false;
    }
    if (!cad_insert_import(im, feature_name(path), at, width, &piece_material, &m.imported_materials))
        return false;
    if (!note.empty()) hint_ += " \xC2\xB7 " + note; // what the file's materials could not supply
    return true;
}

void App::poll_drops() {
    if (drop_jobs_.empty()) return;
    DropJob& job = drop_jobs_.front();
    if (job.result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        char t[32];
        std::snprintf(t, sizeof t, " \xC2\xB7 %.1f S", glfwGetTime() - job.t0);
        hint_ = "IMPORTING " + shout(job.name) + t;
        return;
    }
    DropResult r = job.result.get();
    const std::string name = job.name;
    const glm::vec3 at = job.at;
    drop_jobs_.erase(drop_jobs_.begin());
    if (!r.ok) {
        hint_ = "DROP: " + shout(name) + ": " + r.err;
        return;
    }
    if (!cad_mode_) {
        hint_ = "DROP: THE DOCUMENT CHANGED WHILE " + shout(name) + " WAS READ";
        return;
    }
    cad_insert_import(r.im, name, at, nullptr);
}

} // namespace photon
