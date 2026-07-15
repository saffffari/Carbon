#include "app.hpp"

#include "exporter.hpp"
#include "materials.hpp"
#include "mesh_loader.hpp"
#include "ply_writer.hpp"
#include "screenshot.hpp"
#include "step_loader.hpp"
#include "rich_loader.hpp"
#include "primitives.hpp"
#include "theme.hpp"

#include <thread>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace photon {

void App::run(const std::string& initial_file, bool autoshot, int start_mode,
              const std::string& start_env, int start_emode, int mat_all) {
    autoshot_ = autoshot;
    if (start_mode >= 0 && start_mode <= 3) display_ = (DisplayMode)start_mode;
    if (start_emode >= 0 && start_emode <= 3) edit_mode_ = (EditMode)start_emode;
    if (mat_all >= 0 && mat_all < kMaterialCount) mat_all_ = mat_all;
    init_window();
    ctx_.init(window_);
    mesh_renderer_.init(ctx_);
    bg_.init(ctx_);
    lines_.init(ctx_);
    grid_.init(ctx_);
    ssao_.init(ctx_);
    rt_ok_ = ctx_.rt_supported() && rt_.init(ctx_);
    if (!rt_ok_) std::printf("[6photon] hardware RT unavailable — RENDERED falls back to shaded\n");
    accum_.init(ctx_);
    tonemap_.init(ctx_);
    ui_.init(ctx_, window_);

    // HDRI folders, easyhdri-style: ship a few CC0 studios, let the user drop
    // more into ~/.config/6photon/hdri or point SIXP_HDRI_DIR anywhere.
    hdri_.init(ctx_);
    {
        std::vector<std::string> dirs = {std::string(PHOTON_ASSET_DIR) + "/hdri"};
        if (const char* home = std::getenv("HOME")) {
            dirs.push_back(std::string(home) + "/.config/6photon/hdri");
            dirs.push_back(std::string(home) + "/.local/share/6photon/hdri");
        }
        if (const char* d = std::getenv("SIXP_HDRI_DIR")) dirs.push_back(d);
        hdri_.scan(ctx_, dirs);
        if (!start_env.empty()) hdri_.set_active_by_name(start_env);
    }

    // Neutral technical grade: no vignette, gentle ACES so HDR highlights from
    // the HDRI passes roll off instead of clipping.
    grade_ = GradeParams{};

    camera_.set_view_preset(ViewPreset::Iso);
    camera_.snap();
    load_settings();

    if (!initial_file.empty()) load_file(initial_file);
    if (autoshot_) camera_.snap(); // headless capture: no easing, let accumulation build

    main_loop();
    cleanup();
}

void App::init_window() {
    if (!glfwInit()) {
        std::fprintf(stderr, "[6photon] glfwInit failed\n");
        std::exit(1);
    }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_DECORATED, GLFW_FALSE); // seamless: no WM chrome
    // Open windowed: 4:3, half the screen wide, centered on the work area.
    int wx = 0, wy = 0, ww = 1920, wh = 1080;
    if (GLFWmonitor* mon = glfwGetPrimaryMonitor())
        glfwGetMonitorWorkarea(mon, &wx, &wy, &ww, &wh);
    width_ = ww / 2;
    height_ = width_ * 3 / 4;
    if (height_ > wh - 40) { height_ = wh - 40; width_ = height_ * 4 / 3; }
    window_ = glfwCreateWindow(width_, height_, "6photon \xc2\xb7 build " __DATE__, nullptr, nullptr);
    glfwSetWindowPos(window_, wx + (ww - width_) / 2, wy + (wh - height_) / 2);
    if (!window_) {
        std::fprintf(stderr, "[6photon] window creation failed\n");
        std::exit(1);
    }
    glfwSetWindowUserPointer(window_, this);
    glfwSetFramebufferSizeCallback(window_, on_framebuffer_size);
    glfwSetDropCallback(window_, on_drop);
    glfwSetKeyCallback(window_, on_key);
    glfwSetMouseButtonCallback(window_, on_mouse_button);
    glfwSetCursorPosCallback(window_, on_cursor_pos);
    glfwSetScrollCallback(window_, on_scroll);
    glfwSetCharCallback(window_, on_char);
}

void App::load_file(const std::string& path) {
    if (transform_active()) {
        hint_ = "FINISH OR CANCEL THE ACTIVE TRANSFORM FIRST";
        return;
    }
    std::string err;
    EditMesh loaded;
    if (file_is_step(path)) {
        if (!load_step(path, &loaded, &err)) {
            std::fprintf(stderr, "[6photon] load failed: %s (%s)\n", path.c_str(),
                         err.empty() ? "unknown" : err.c_str());
            return;
        }
    } else if (file_is_rich(path)) {
        if (!load_rich(path, &loaded, &err)) {
            std::fprintf(stderr, "[6photon] load failed: %s (%s)\n", path.c_str(),
                         err.empty() ? "unknown" : err.c_str());
            hint_ = "LOAD FAILED: " + err;
            return;
        }
    } else {
        Mesh m = load_mesh(path, &err);
        if (m.empty()) {
            std::fprintf(stderr, "[6photon] load failed: %s (%s)\n", path.c_str(),
                         err.empty() ? "unknown" : err.c_str());
            return;
        }
        loaded = EditMesh::from_mesh(m);
    }
    sel_.clear();
    hover_ = -1;
    reset_transform_state();
    undo_stack_.clear();
    redo_stack_.clear();
    solid_hidden_.clear();
    solid_locked_.clear();
    hint_.clear();
    dirty_ = false;
    emesh_ = std::move(loaded);
    if (mat_all_ >= 0) { // --mat N: whole-scene preset for headless smoke tests
        std::vector<uint32_t> all(emesh_.solid_count);
        for (uint32_t s = 0; s < emesh_.solid_count; ++s) all[s] = s;
        emesh_.set_material_solids(all, (uint8_t)mat_all_);
    }
    rebuild_render_data();
    current_path_ = path;
    file_name_ = std::filesystem::path(path).filename().string();
    for (auto& ch : file_name_) ch = (char)std::toupper((unsigned char)ch);
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    refit();
    if (view_layout_ > 1) { // re-seat the split views around the new model
        int l = view_layout_;
        view_layout_ = 1;
        set_view_layout(l);
    }
    if (std::getenv("SIXP_SELECT0")) { // headless testing: pre-select object 0
        sel_.assign(1, 0);
        sel_kind_ = EditMode::Object;
    }
    std::printf("[6photon] %s: %zu verts / %zu tris -> %zu faces, %u solids\n",
                path.c_str(), emesh_.pos.size(), emesh_.tris.size(),
                emesh_.faces.size(), emesh_.solid_count);
}

void App::rebuild_render_data() {
    solid_hidden_.resize(emesh_.solid_count, 0);
    solid_locked_.resize(emesh_.solid_count, 0);
    vert_solid_.assign(emesh_.pos.size(), 0);
    for (const auto& f : emesh_.faces)
        for (uint32_t t : f.tris) {
            vert_solid_[emesh_.tris[t].x] = f.solid;
            vert_solid_[emesh_.tris[t].y] = f.solid;
            vert_solid_[emesh_.tris[t].z] = f.solid;
        }
    mesh_ = emesh_.to_render_mesh(&render_tri_src_, &vert_src_, &solid_hidden_);
    if (preview_active_) {
        for (size_t i = 0; i < mesh_.verts.size(); ++i) {
            uint32_t src = vert_src_[i];
            if (src < moving_flags_.size() && moving_flags_[src])
                mesh_.verts[i].color.a = 0; // vertex shader applies the preview
        }
    }
    mesh_renderer_.upload(ctx_, mesh_);
    lines_.upload(ctx_, emesh_.feature_edge_lines(preview_active_ ? &moving_flags_ : nullptr,
                                                   &solid_hidden_));
    feature_verts_ = emesh_.feature_verts();
    // Edge ink must CONTRAST the fill: white-ish parts get dark technical
    // lines, dark parts get white ones (wireframe on the void stays white).
    // Vertex color now carries the material id, so sample preset albedos.
    {
        double lum = 0.0;
        size_t n = std::min<size_t>(emesh_.tris.size(), 4096);
        for (size_t i = 0; i < n; ++i) {
            const glm::vec3& a =
                kMaterials[std::min<int>(emesh_.tri_material[i], kMaterialCount - 1)].albedo;
            lum += 0.2126 * a.x + 0.7152 * a.y + 0.0722 * a.z;
        }
        light_object_ = n == 0 || (lum / (double)n) > 0.45;
    }
    snap_.rebuild(emesh_);
    if (rt_ok_ && !mesh_.empty()) rt_.upload(ctx_, mesh_);
    ++geometry_rev_;
}

void App::rebuild_grid() {
    // Construction grid on world XY (z = 0), centered on the origin like every
    // CAD plane: 1-2-5 stepped from the scene size, majors every 5 minors, the
    // X/Y axes in their own ranges so they draw in axis colors.
    float span = std::max(scene_radius_ * 2.4f, 1e-3f);
    float raw = span / 12.0f;
    float mag = std::pow(10.0f, std::floor(std::log10(raw)));
    float step = (raw / mag <= 1.0f) ? mag : (raw / mag <= 2.0f) ? 2.0f * mag
                 : (raw / mag <= 5.0f) ? 5.0f * mag : 10.0f * mag;
    int n = (int)std::ceil(span / step);
    float ext = n * step;
    grid_step_ = step;

    std::vector<glm::vec4> v;
    for (int i = -n; i <= n; ++i) {
        if (i == 0) continue; // the axes draw separately, in color
        float c = i * step;
        v.push_back(glm::vec4(-ext, c, 0.0f, 0.0f));
        v.push_back(glm::vec4(ext, c, 0.0f, 0.0f));
        v.push_back(glm::vec4(c, -ext, 0.0f, 0.0f));
        v.push_back(glm::vec4(c, ext, 0.0f, 0.0f));
    }
    grid_axis_x_first_ = (uint32_t)v.size();
    v.push_back(glm::vec4(-ext, 0.0f, 0.0f, 0.0f));
    v.push_back(glm::vec4(ext, 0.0f, 0.0f, 0.0f));
    grid_axis_y_first_ = (uint32_t)v.size();
    v.push_back(glm::vec4(0.0f, -ext, 0.0f, 0.0f));
    v.push_back(glm::vec4(0.0f, ext, 0.0f, 0.0f));
    grid_.upload(ctx_, v);
}

void App::refit() {
    if (emesh_.empty()) return;
    int fbw = 0, fbh = 0;
    glfwGetFramebufferSize(window_, &fbw, &fbh);
    float aspect = (fbh > 0) ? (float)fbw / (float)fbh : 16.0f / 9.0f;
    camera_.fit(emesh_.center(), scene_radius_, aspect);
}

void App::refit_selection() {
    if (emesh_.empty()) return;
    // Gather the verts the current selection spans (any edit mode).
    std::vector<uint32_t> vs;
    if (sel_kind_ == EditMode::Object) {
        for (uint32_t v = 0; v < (uint32_t)emesh_.pos.size(); ++v)
            for (uint32_t s : sel_)
                if (v < vert_solid_.size() && vert_solid_[v] == s) { vs.push_back(v); break; }
    } else if (sel_kind_ == EditMode::Face) {
        for (uint32_t f : sel_)
            if (f < emesh_.faces.size())
                for (uint32_t t : emesh_.faces[f].tris) {
                    vs.push_back(emesh_.tris[t].x);
                    vs.push_back(emesh_.tris[t].y);
                    vs.push_back(emesh_.tris[t].z);
                }
    } else if (sel_kind_ == EditMode::Edge) {
        for (uint32_t e : sel_)
            if (e < emesh_.edges.size()) {
                vs.push_back(emesh_.edges[e].v0);
                vs.push_back(emesh_.edges[e].v1);
            }
    } else {
        vs = sel_;
    }
    if (vs.empty()) { refit(); return; }

    glm::vec3 lo(1e30f), hi(-1e30f);
    for (uint32_t v : vs)
        if (v < emesh_.pos.size()) {
            lo = glm::min(lo, emesh_.pos[v]);
            hi = glm::max(hi, emesh_.pos[v]);
        }
    glm::vec3 c = (lo + hi) * 0.5f;
    float r = std::max(glm::length(hi - lo) * 0.5f, scene_radius_ * 0.02f);
    int fbw = 0, fbh = 0;
    glfwGetFramebufferSize(window_, &fbw, &fbh);
    float aspect = (fbh > 0) ? (float)fbw / (float)fbh : 16.0f / 9.0f;
    camera_.fit(c, r * 1.15f, aspect); // slight margin so the target breathes
}

void App::open_file_dialog() {
    if (transform_active()) {
        hint_ = "FINISH OR CANCEL THE ACTIVE TRANSFORM FIRST";
        return;
    }
    if (dialog_active_.exchange(true)) return; // one picker at a time
    if (dialog_thread_.joinable()) dialog_thread_.join();
    dialog_thread_ = std::thread([this] {
        // kdialog (KDE) with a zenity fallback; both print the path on stdout.
        const char* cmd =
            system("command -v kdialog > /dev/null 2>&1") == 0
                ? "kdialog --getopenfilename \"$HOME\" "
                  "'3D models (*.step *.stp *.iges *.igs *.stl *.obj *.ply *.fbx *.3dm)' 2>/dev/null"
                : "zenity --file-selection --title='OPEN' --file-filter='3D models | "
                  "*.step *.stp *.iges *.igs *.stl *.obj *.ply' 2>/dev/null";
        std::string path;
        if (FILE* p = popen(cmd, "r")) {
            char buf[4096];
            if (fgets(buf, sizeof(buf), p)) path = buf;
            pclose(p);
        }
        while (!path.empty() && (path.back() == '\n' || path.back() == '\r'))
            path.pop_back();
        {
            std::lock_guard<std::mutex> lk(dialog_mx_);
            dialog_path_ = path;
        }
        dialog_active_ = false;
    });
}

void App::add_primitive(int kind, float a, float b, float c) {
    if (transform_active()) return;
    Mesh soup;
    const char* names[5] = {"BOX", "CYLINDER", "SPHERE", "CONE", "PLANE"};
    switch (kind) {
        case 0: soup = make_box(a, b, c); break;
        case 1: soup = make_cylinder(a, b); break;
        case 2: soup = make_sphere(a); break;
        case 3: soup = make_cone(a, b); break;
        case 4: soup = make_plane(a, b); break;
        default: return;
    }
    if (soup.empty()) return;
    EditMesh prim = EditMesh::from_mesh(soup);
    if (prim.empty()) return;

    const bool first = emesh_.empty();
    if (first) {
        emesh_ = std::move(prim);
        current_path_ = "untitled.stl";
        file_name_ = "UNTITLED";
        dirty_ = true; // fresh geometry lives only in RAM
    } else {
        backup_ = emesh_;
        push_undo();
        emesh_.append(prim);
    }
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
    // The newcomer arrives selected, gumball-ready.
    edit_mode_ = EditMode::Object;
    sel_kind_ = EditMode::Object;
    sel_.assign(1, emesh_.solid_count - 1);
    hover_ = -1;
    if (first) refit();
    hint_ = std::string("ADDED ") + names[kind];
}

void App::export_mesh(bool ply) {
    if (emesh_.empty() || transform_active()) return;
    std::string err, out;
    bool ok = false;
    if (ply) {
        out = edited_path(current_path_, ".ply");
        // Render verts carry material ids in color.r — swap in the preset
        // albedos so the PLY holds real colors.
        Mesh pm = mesh_;
        for (auto& v : pm.verts) {
            const glm::vec3& a =
                kMaterials[std::min<int>(v.color.r, kMaterialCount - 1)].albedo;
            v.color = {(uint8_t)(a.x * 255.0f + 0.5f), (uint8_t)(a.y * 255.0f + 0.5f),
                       (uint8_t)(a.z * 255.0f + 0.5f), 255};
        }
        ok = save_ply(out, pm, &err);
    } else {
        out = edited_path(current_path_, ".stl");
        ok = save_stl(out, emesh_, &err);
    }
    if (ok) dirty_ = false; // edits are on disk (as an export copy)
    hint_ = ok ? ("SAVED " + out) : ("SAVE FAILED: " + err);
    std::printf("[6photon] %s\n", hint_.c_str());
}

std::string App::recovery_path() {
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.local/share/6photon/recovery.6pr";
}

// 6PREC2: verbatim EditMesh state — positions, tris, materials, object ids,
// logical face ids, and source path. V1 remains readable for older recovery
// slots, though it did not contain exact imported face identity.
void App::save_recovery() {
    if (emesh_.empty()) return;
    // Copy and PushPull prepare topology before the user commits. During any
    // live transform, recovery must serialize the last committed mesh rather
    // than temporary duplicates, split vertices, or zero-height walls.
    const bool have_backup = cmd_ != Cmd::None || preview_active_ || gum_.kind != 0;
    const EditMesh& recovery = have_backup && !backup_.empty() ? backup_ : emesh_;
    if (recovery.tri_material.size() != recovery.tris.size() ||
        recovery.tri_solid.size() != recovery.tris.size() ||
        recovery.tri_face.size() != recovery.tris.size())
        return;
    std::filesystem::create_directories(
        std::filesystem::path(recovery_path()).parent_path());
    std::ofstream f(recovery_path(), std::ios::binary | std::ios::trunc);
    if (!f) return;
    char magic[8] = {'6', 'P', 'R', 'E', 'C', '2', 0, 0};
    uint32_t nv = (uint32_t)recovery.pos.size(), nt = (uint32_t)recovery.tris.size();
    uint32_t np = (uint32_t)current_path_.size(), sc = recovery.solid_count;
    f.write(magic, 8);
    f.write((const char*)&nv, 4);
    f.write((const char*)&nt, 4);
    f.write((const char*)&sc, 4);
    f.write((const char*)&np, 4);
    f.write((const char*)recovery.pos.data(), (std::streamsize)nv * sizeof(glm::vec3));
    f.write((const char*)recovery.tris.data(), (std::streamsize)nt * sizeof(glm::uvec3));
    f.write((const char*)recovery.tri_material.data(), (std::streamsize)nt);
    f.write((const char*)recovery.tri_solid.data(), (std::streamsize)nt * 4);
    f.write((const char*)recovery.tri_face.data(), (std::streamsize)nt * 4);
    f.write(current_path_.data(), (std::streamsize)np);
    last_autosave_ = glfwGetTime();
    std::printf("[6photon] recovery saved (%u verts, %u tris)\n", nv, nt);
}

bool App::load_recovery() {
    if (transform_active()) {
        hint_ = "FINISH OR CANCEL THE ACTIVE TRANSFORM FIRST";
        return false;
    }
    std::ifstream f(recovery_path(), std::ios::binary);
    if (!f) { hint_ = "NO RECOVERY FILE"; return false; }
    char magic[8] = {};
    uint32_t nv = 0, nt = 0, sc = 0, np = 0;
    f.read(magic, 8);
    const bool v1 = std::memcmp(magic, "6PREC1", 6) == 0;
    const bool v2 = std::memcmp(magic, "6PREC2", 6) == 0;
    if (!v1 && !v2) { hint_ = "RECOVERY FILE UNREADABLE"; return false; }
    f.read((char*)&nv, 4);
    f.read((char*)&nt, 4);
    f.read((char*)&sc, 4);
    f.read((char*)&np, 4);
    constexpr uint32_t kMaxRecoveryVerts = 100000000;
    constexpr uint32_t kMaxRecoveryTris = 100000000;
    constexpr uint32_t kMaxRecoveryPath = 1u << 20;
    if (!f || nv > kMaxRecoveryVerts || nt > kMaxRecoveryTris ||
        sc > kMaxRecoveryTris ||
        np > kMaxRecoveryPath) {
        hint_ = "RECOVERY FILE UNREADABLE";
        return false;
    }
    const uint64_t expected = 24ull + (uint64_t)nv * sizeof(glm::vec3) +
                              (uint64_t)nt * sizeof(glm::uvec3) +
                              (uint64_t)nt * (1 + 4 + (v2 ? 4 : 0)) + np;
    std::error_code size_ec;
    if (std::filesystem::file_size(recovery_path(), size_ec) != expected || size_ec) {
        hint_ = "RECOVERY FILE TRUNCATED";
        return false;
    }
    EditMesh em;
    em.pos.resize(nv);
    em.tris.resize(nt);
    em.tri_material.resize(nt);
    em.tri_solid.resize(nt);
    if (v2) em.tri_face.resize(nt);
    em.solid_count = sc;
    f.read((char*)em.pos.data(), (std::streamsize)nv * sizeof(glm::vec3));
    f.read((char*)em.tris.data(), (std::streamsize)nt * sizeof(glm::uvec3));
    f.read((char*)em.tri_material.data(), (std::streamsize)nt);
    f.read((char*)em.tri_solid.data(), (std::streamsize)nt * 4);
    if (v2) f.read((char*)em.tri_face.data(), (std::streamsize)nt * 4);
    std::string src(np, ' ');
    f.read(src.data(), (std::streamsize)np);
    if (!f) { hint_ = "RECOVERY FILE TRUNCATED"; return false; }
    for (const glm::uvec3& tri : em.tris)
        if (tri.x >= nv || tri.y >= nv || tri.z >= nv) {
            hint_ = "RECOVERY FILE UNREADABLE";
            return false;
        }
    em.recompute_bounds();
    const std::vector<uint32_t> face_seeds = em.tri_face;
    em.rebuild_topology(30.0f, v2 ? &face_seeds : nullptr);
    if (em.empty()) { hint_ = "RECOVERY FILE EMPTY"; return false; }
    reset_transform_state();
    emesh_ = std::move(em);
    undo_stack_.clear();
    redo_stack_.clear();
    sel_.clear();
    solid_hidden_.clear();
    solid_locked_.clear();
    hover_ = -1;
    current_path_ = src.empty() ? "recovered.stl" : src;
    file_name_ = std::filesystem::path(current_path_).filename().string() +
                 " (RECOVERED)";
    for (auto& ch : file_name_) ch = (char)std::toupper((unsigned char)ch);
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
    refit();
    dirty_ = true; // recovered state still lives only in RAM + the slot
    hint_ = "RECOVERED " + std::to_string(emesh_.tris.size()) + " TRIS";
    return true;
}

void App::poll_file_dialog() {
    // Keep a completed picker result queued until a transform is resolved;
    // otherwise a file chosen during a drag would be silently discarded.
    if (dialog_active_ || transform_active()) return;
    std::string path;
    {
        std::lock_guard<std::mutex> lk(dialog_mx_);
        path.swap(dialog_path_);
    }
    if (!path.empty()) load_file(path);
}

void App::set_view_layout(int n) {
    n = (n == 2 || n == 4) ? n : 1;
    if (n == view_layout_) return;
    view_layout_ = n;
    int ww = 0, wh = 0;
    glfwGetWindowSize(window_, &ww, &wh);
    compute_view_rects(ww, wh);
    views_[active_view_] = camera_;
    if (n >= 2) {
        // Classic drafting spread. The current camera keeps its slot 0; the
        // fresh tiles come up as fitted ortho faces (and an iso for the quad).
        const ViewPreset presets[3] = {ViewPreset::Top, ViewPreset::Front, ViewPreset::Right};
        for (int i = 1; i < n; ++i) {
            Camera c = camera_;
            if (n == 4 && i == 3) {
                c.set_view_preset(ViewPreset::Iso);
                c.set_ortho(false);
            } else {
                c.set_view_preset(presets[i - 1]);
                c.set_ortho(true);
            }
            if (!emesh_.empty()) {
                float a = view_rects_[i].z / std::max(view_rects_[i].w, 1.0f);
                c.fit(emesh_.center(), scene_radius_, a);
            }
            c.snap();
            views_[i] = c;
        }
        if (active_view_ >= n) switch_view(0);
    } else if (active_view_ != 0) {
        views_[0] = camera_; // whatever you were flying becomes THE view
        active_view_ = 0;
    }
}

void App::compute_view_rects(int ww, int wh) {
    float W = (float)std::max(ww, 1), H = (float)std::max(wh, 1);
    const bool pt = (display_ == DisplayMode::PathTraced) && rt_ok_;
    view_count_ = pt ? 1 : view_layout_; // the accumulator owns the whole frame
    if (view_count_ == 1) { // single view keeps the whole frame + ndc shift
        view_rects_[0] = {0, 0, W, H};
        return;
    }
    // Tiles split the OPEN viewport — right of the sidebar, under the menu —
    // so no view hides behind chrome.
    float x0 = ui_.sidebar_width(), y0 = ui_.menu_height();
    float w = std::max(W - x0, 64.0f), h = std::max(H - y0, 64.0f);
    if (view_count_ == 2) {
        view_rects_[0] = {x0, y0, w * 0.5f, h};
        view_rects_[1] = {x0 + w * 0.5f, y0, w * 0.5f, h};
    } else {
        view_rects_[0] = {x0, y0, w * 0.5f, h * 0.5f};
        view_rects_[1] = {x0 + w * 0.5f, y0, w * 0.5f, h * 0.5f};
        view_rects_[2] = {x0, y0 + h * 0.5f, w * 0.5f, h * 0.5f};
        view_rects_[3] = {x0 + w * 0.5f, y0 + h * 0.5f, w * 0.5f, h * 0.5f};
    }
    if (active_view_ >= view_count_) active_view_ = 0;
}

int App::view_at(float x, float y) const {
    for (int i = 0; i < view_count_; ++i) {
        const glm::vec4& r = view_rects_[i];
        if (x >= r.x && x < r.x + r.z && y >= r.y && y < r.y + r.w) return i;
    }
    return active_view_;
}

void App::switch_view(int i) {
    if (i == active_view_ || i < 0 || i >= view_count_) return;
    views_[active_view_] = camera_;
    active_view_ = i;
    camera_ = views_[i];
    int ww = 0, wh = 0;
    glfwGetWindowSize(window_, &ww, &wh);
    refresh_active_vp(ww, wh); // same-frame: the click that switched also picks
}

void App::refresh_active_vp(int ww, int wh) {
    const glm::vec4& r = view_rects_[active_view_];
    float W = (float)std::max(ww, 1), H = (float)std::max(wh, 1);
    float aspect = r.z / std::max(r.w, 1.0f);
    // Clip-space remap: NDC of the active camera lands exactly on its tile, so
    // every editor path (pick, snap, gumball, marquee, overlays) keeps using
    // whole-window coordinates and needs no per-view awareness at all.
    glm::mat4 remap(1.0f);
    remap[0][0] = r.z / W;
    remap[1][1] = r.w / H;
    remap[3][0] = (r.x + r.z * 0.5f) / W * 2.0f - 1.0f;
    remap[3][1] = 1.0f - (r.y + r.w * 0.5f) / H * 2.0f;
    last_vp_ = remap * camera_.proj(aspect) * camera_.view();
}

bool App::cursor_world_point(int fb_w, int fb_h, glm::vec3* out) {
    if (mesh_.empty() || fb_w <= 0 || fb_h <= 0) return false;
    double mx = 0, my = 0;
    glfwGetCursorPos(window_, &mx, &my);
    int ww = 0, wh = 0;
    glfwGetWindowSize(window_, &ww, &wh);
    int px = (int)(mx * (double)fb_w / (double)std::max(ww, 1));
    int py = (int)(my * (double)fb_h / (double)std::max(wh, 1));
    float d = ctx_.read_depth_window(px, py);
    if (d >= 1.0f) return false;
    float aspect = (float)fb_w / (float)fb_h;
    glm::mat4 inv_vp = glm::inverse(camera_.proj(aspect) * camera_.view());
    float nx = 2.0f * (float)px / (float)fb_w - 1.0f;
    float ny = 1.0f - 2.0f * (float)py / (float)fb_h;
    glm::vec4 wp = inv_vp * glm::vec4(nx, ny, d, 1.0f);
    *out = glm::vec3(wp) / wp.w;
    return true;
}

void App::update_camera_nav(int fb_w, int fb_h) {
    bool need_pick = pivot_pick_pending_ || zoom_pick_pending_ || pan_depth_pending_;
    glm::vec3 wp{0.0f};
    bool hit = false;
    if (need_pick) hit = cursor_world_point(fb_w, fb_h, &wp);

    if (pivot_pick_pending_) {
        pivot_pick_pending_ = false;
        if (hit) camera_.set_pivot(wp);
    }
    if (zoom_pick_pending_) {
        zoom_pick_pending_ = false;
        constexpr float kFZoomStep = 4.0f;
        if (hit) camera_.dolly_to(kFZoomStep, wp, true);
    }
    if (pan_depth_pending_) {
        pan_depth_pending_ = false;
        if (hit) {
            float vz = -(camera_.view() * glm::vec4(wp, 1.0f)).z;
            camera_.set_pan_depth(vz);
        } else {
            camera_.set_pan_depth(0.0f);
        }
    }
}

void App::main_loop() {
    using namespace theme;
    // Flat grey viewport, dead neutral — lifted enough to read as a surface.
    const float g = BG_VIEWPORT_LINEAR;
    const float bg[4] = {g, g, g, 1.0f};
    const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};

    double prev_t = glfwGetTime();
    while (!glfwWindowShouldClose(window_)) {
        glfwPollEvents();
        poll_file_dialog();
        if (dirty_ && glfwGetTime() - last_autosave_ > 300.0) save_recovery();
        if (glfwWindowShouldClose(window_) && dirty_ && !quit_confirmed_) {
            glfwSetWindowShouldClose(window_, GLFW_FALSE);
            exit_prompt_ = true; // ask first; recovery is written either way
        }

        double now = glfwGetTime();
        float dt = (float)std::clamp(now - prev_t, 0.0, 0.1);
        prev_t = now;
        if (dt > 0.0f) fps_ema_ = fps_ema_ * 0.95f + (1.0f / dt) * 0.05f;

        int fbw = 0, fbh = 0;
        glfwGetFramebufferSize(window_, &fbw, &fbh);
        if (fbw == 0 || fbh == 0) continue; // minimized

        update_camera_nav(fbw, fbh);
        camera_.update(dt);

        // Center the model in the open area right of the sidebar: shift NDC x
        // by the sidebar's fraction of the window (0 while collapsed). Picking,
        // snapping, SSAO and the path tracer all derive from inverse(proj*view),
        // so they follow automatically.
        {
            int ww = 0, wh = 0;
            glfwGetWindowSize(window_, &ww, &wh);
            camera_.set_ndc_shift(view_layout_ == 1 ? ui_.sidebar_width() / (float)std::max(ww, 1)
                                                    : 0.0f);
        }

        float aspect = (float)fbw / (float)fbh;
        {
            int ww = 0, wh = 0;
            glfwGetWindowSize(window_, &ww, &wh);
            compute_view_rects(ww, wh);
            views_[active_view_] = camera_; // keep the sleeping copy fresh
            if (view_count_ > 1) camera_.set_ndc_shift(0.0f); // tiles own the frame
            refresh_active_vp(ww, wh);
        }
        // Editor screen-space math lives in LOGICAL window coordinates — the
        // same space ImGui draws in — so overlays land on the geometry on
        // HiDPI (framebuffer px != window points).
        {
            int ww = 0, wh = 0;
            glfwGetWindowSize(window_, &ww, &wh);
            last_viewport_ = glm::vec2((float)std::max(ww, 1), (float)std::max(wh, 1));
        }
        update_editor(fbw, fbh);

        FrameContext frame;
        if (!ctx_.begin_frame(frame)) continue;

        ui_.begin_frame();

        // Sidebar: all of the GUI (command line, modes, display, snap, object
        // tree, env, status) — or, when collapsed, just the reopen tab.
        {
            EditMode mode_before = edit_mode_;
            SidebarState sb;
            sb.file_name = file_name_;
            sb.tri_count = mesh_.triangle_count();
            sb.fps = fps_ema_;
            sb.command_hint = hint_;
            sb.ortho = camera_.ortho();
            for (uint32_t si = 0; si < emesh_.solid_count; ++si) {
                SolidRow row;
                uint32_t tris = 0;
                for (const auto& f : emesh_.faces)
                    if (f.solid == si) tris += (uint32_t)f.tris.size();
                if (tris == 0) continue; // stable ids: deleted objects leave gaps
                char lbl[32];
                std::snprintf(lbl, sizeof(lbl), "OBJECT %u", si + 1);
                row.id = si;
                row.label = lbl;
                row.tris = tris;
                row.visible = si < solid_hidden_.size() && !solid_hidden_[si];
                row.locked = si < solid_locked_.size() && solid_locked_[si];
                sb.solids.push_back(std::move(row));
            }
            if (sel_kind_ == EditMode::Object) sb.selected_solids = &sel_;
            sb.edit_mode = &edit_mode_;
            sb.display = &display_;
            sb.snap_on = &snap_on_;
            sb.gumball_on = &show_gumball_;
            sb.hdri = &hdri_;
            sb.env_rot_deg = &env_rot_deg_;
            sb.env_gain = &env_gain_;
            sb.env_sat = &env_sat_;
            sb.env_ambient = &env_ambient_;
            sb.env_ground = &env_ground_;
            sb.env_ground_z_scale = &env_ground_z_scale_;
            sb.env_ground_z_offset = &env_ground_z_offset_;
            sb.show_grid = &show_grid_;
            sb.show_hidden = &show_hidden_;
            sb.units = &units_;
            sb.unit_scale = unit_scale();
            sb.unit_label = unit_label();
            sb.view_layout = view_layout_;
            sb.panel_obj_h = &panel_obj_h_;
            sb.panel_mat_h = &panel_mat_h_;
            sb.panel_env_h = &panel_env_h_;
            sb.has_recovery = std::filesystem::exists(recovery_path());
            sb.exit_prompt = exit_prompt_;
            exit_prompt_ = false; // one-shot: the popup owns itself after open
            ui_.main_menu(sb, &show_ui_);
            ui_.sidebar(sb, &show_ui_, &sidebar_w_px_);
            if (edit_mode_ != mode_before) {
                if (transform_active()) {
                    edit_mode_ = mode_before;
                } else {
                    sel_.clear();
                    hover_ = -1;
                }
            }
            auto deselect_solid = [&](uint32_t solid) {
                sel_.erase(std::remove_if(sel_.begin(), sel_.end(), [&](uint32_t id) {
                    if (sel_kind_ == EditMode::Object) return id == solid;
                    if (sel_kind_ == EditMode::Face)
                        return id < emesh_.faces.size() && emesh_.faces[id].solid == solid;
                    if (sel_kind_ == EditMode::Edge && id < emesh_.edges.size()) {
                        const EditMesh::Edge& edge = emesh_.edges[id];
                        const uint32_t t = edge.t0 != EditMesh::kNone ? edge.t0 : edge.t1;
                        return t < emesh_.tri_solid.size() && emesh_.tri_solid[t] == solid;
                    }
                    return sel_kind_ == EditMode::Point && id < vert_solid_.size() &&
                           vert_solid_[id] == solid;
                }), sel_.end());
                hover_ = -1;
            };
            if (!transform_active() && sb.toggled_visible >= 0 &&
                sb.toggled_visible < (int)solid_hidden_.size()) {
                solid_hidden_[sb.toggled_visible] ^= 1;
                if (solid_hidden_[sb.toggled_visible])
                    deselect_solid((uint32_t)sb.toggled_visible);
                rebuild_render_data();
            }
            if (!transform_active() && sb.toggled_locked >= 0 &&
                sb.toggled_locked < (int)solid_locked_.size()) {
                solid_locked_[sb.toggled_locked] ^= 1;
                if (solid_locked_[sb.toggled_locked])
                    deselect_solid((uint32_t)sb.toggled_locked);
            }
            switch (sb.action) {
                case SidebarAction::Move: start_command(Cmd::Move); break;
                case SidebarAction::Copy: start_command(Cmd::Copy); break;
                case SidebarAction::Rotate: start_command(Cmd::Rotate); break;
                case SidebarAction::Rotate3D: start_command(Cmd::Rotate3D); break;
                case SidebarAction::Scale: start_command(Cmd::Scale); break;
                case SidebarAction::Scale1D: start_command(Cmd::Scale1D); break;
                case SidebarAction::PushPull: start_command(Cmd::PushPull); break;
                case SidebarAction::Delete: delete_selection(); break;
                case SidebarAction::Undo: undo(); break;
                case SidebarAction::Redo: redo(); break;
                case SidebarAction::Frame: refit_selection(); break;
                case SidebarAction::Open: open_file_dialog(); break;
                case SidebarAction::ExportStl: export_mesh(false); break;
                case SidebarAction::ExportStlQuit:
                    export_mesh(false);
                    if (!dirty_) { // export succeeded — safe to leave
                        quit_confirmed_ = true;
                        glfwSetWindowShouldClose(window_, GLFW_TRUE);
                    }
                    break;
                case SidebarAction::ExportPly: export_mesh(true); break;
                case SidebarAction::Screenshot: screenshot_pending_ = true; break;
                case SidebarAction::Quit: glfwSetWindowShouldClose(window_, GLFW_TRUE); break;
                case SidebarAction::SelectAll: select_all(); break;
                case SidebarAction::InvertSel: invert_selection(); break;
                case SidebarAction::CopyClip: copy_selection(); break;
                case SidebarAction::Paste: paste_clipboard(); break;
                case SidebarAction::FrameAll: refit(); break;
                case SidebarAction::ToggleOrtho: camera_.set_ortho(!camera_.ortho()); break;
                case SidebarAction::CreatePrim:
                    add_primitive(sb.create_prim, sb.prim_dims[0], sb.prim_dims[1],
                                  sb.prim_dims[2]);
                    break;
                case SidebarAction::Layout1: set_view_layout(1); break;
                case SidebarAction::Layout2: set_view_layout(2); break;
                case SidebarAction::Layout4: set_view_layout(4); break;
                case SidebarAction::OpenRecovery: load_recovery(); break;
                case SidebarAction::QuitDiscard:
                    save_recovery(); // last insurance before the edits vanish
                    quit_confirmed_ = true;
                    glfwSetWindowShouldClose(window_, GLFW_TRUE);
                    break;
                default: break;
            }
            if (sb.clicked_solid >= 0 && !transform_active()) {
                edit_mode_ = EditMode::Object;
                if (sel_kind_ != EditMode::Object) sel_.clear();
                sel_kind_ = EditMode::Object;
                uint32_t id = (uint32_t)sb.clicked_solid;
                auto it = std::find(sel_.begin(), sel_.end(), id);
                if (sb.clicked_shift) {
                    if (it != sel_.end()) sel_.erase(it);
                    else sel_.push_back(id);
                } else {
                    sel_.assign(1, id);
                }
            }
            // Material swatch: apply the preset to the face/object selection,
            // or to everything when nothing is selected.
            if (sb.clicked_material >= 0 && !transform_active() && !emesh_.empty()) {
                uint8_t m = (uint8_t)sb.clicked_material;
                backup_ = emesh_;
                push_undo();
                if (sel_kind_ == EditMode::Face && !sel_.empty()) {
                    emesh_.set_material_faces(sel_, m);
                } else if (sel_kind_ == EditMode::Object && !sel_.empty()) {
                    emesh_.set_material_solids(sel_, m);
                } else {
                    std::vector<uint32_t> all(emesh_.solid_count);
                    for (uint32_t si = 0; si < emesh_.solid_count; ++si) all[si] = si;
                    emesh_.set_material_solids(all, m);
                }
                rebuild_render_data();
                hint_ = std::string("MATERIAL ") + kMaterials[m].name;
            }
        }

        {
            ImDrawList* fg = ImGui::GetForegroundDrawList();
            const glm::vec4& ar = view_rects_[active_view_];
            fg->PushClipRect(ImVec2(ar.x, ar.y), ImVec2(ar.x + ar.z, ar.y + ar.w), true);
            draw_editor_overlay();
            fg->PopClipRect();
        }

        // Orientation cube (top-right): faces snap to ortho views, RMB on the
        // invader toggles projection, RMB elsewhere resets to iso perspective.
        {
            glm::vec3 f = -glm::normalize(
                glm::vec3(glm::inverse(camera_.view())[2])); // world forward
            glm::vec3 fc(f.x, f.z, -f.y);                    // cube space (Z-up remap)
            float az = std::atan2(-fc.x, -fc.z);
            float el = std::asin(std::clamp(-fc.y, -1.0f, 1.0f));
            if (view_count_ > 1) {
                // Hairline tile seams; the focused tile gets a whisper of ink.
                ImDrawList* fg = ImGui::GetForegroundDrawList();
                for (int v = 0; v < view_count_; ++v) {
                    const glm::vec4& r = view_rects_[v];
                    fg->AddRect(ImVec2(r.x, r.y), ImVec2(r.x + r.z, r.y + r.w),
                                ImGui::ColorConvertFloat4ToU32(theme::lin(theme::BG_RAISED)));
                }
                const glm::vec4& ar = view_rects_[active_view_];
                fg->AddRect(ImVec2(ar.x + 1, ar.y + 1),
                            ImVec2(ar.x + ar.z - 1, ar.y + ar.w - 1),
                            ImGui::ColorConvertFloat4ToU32(
                                ImVec4(theme::lin(theme::INK).x, theme::lin(theme::INK).y,
                                       theme::lin(theme::INK).z, 0.30f)));
            }
            int clicked = ui_.view_cube(az, el, camera_.settling(), camera_.ortho(),
                                        show_ui_ ? sidebar_w_px_ : 0.0f);
            if (clicked >= 0 && clicked <= 5) {
                camera_.set_view_preset((ViewPreset)clicked);
                camera_.set_ortho(true); // face views are drafting views
            } else if (clicked == -2) {
                camera_.set_view_preset(ViewPreset::Iso);
                camera_.set_ortho(false);
            } else if (clicked == -3) {
                camera_.set_ortho(!camera_.ortho());
            }
        }

        // Environment uniforms (outside any render pass).
        {
            EnvUbo env{};
            if (const HdriEntry* he = hdri_.active_entry()) {
                for (int i = 0; i < 9; ++i) env.sh[i] = glm::vec4(he->sh[i], 0.0f);
                env.params = glm::vec4(1.0f, env_gain_, glm::radians(env_rot_deg_), 0.0f);
            }
            env.params.w = scene_radius_; // triplanar imperfection tile scale
            // AMBIENT scales with the environment's own average brightness, so
            // one knob position means the same LIFT in a dark studio or a
            // blown-out sky (raw value would vanish in one, flood the other).
            float amb = env_ambient_;
            if (const HdriEntry* ae = hdri_.active_entry()) {
                float dcl = glm::dot(ae->sh[0], glm::vec3(0.2126f, 0.7152f, 0.0722f)) *
                            0.282095f;
                amb *= glm::clamp(dcl * 3.0f, 0.15f, 8.0f);
            }
            env.knobs = glm::vec4(env_sat_, amb, 0.0f, 0.0f);
            for (int i = 0; i < kMaterialCount; ++i) {
                env.mat_albedo[i] = glm::vec4(material_albedo_linear(i), 0.0f);
                env.mat_mr[i] = glm::vec4(kMaterials[i].metallic, kMaterials[i].roughness,
                                          kMaterials[i].imperfection, 0.0f);
            }
            mesh_renderer_.update_env(frame.cmd, env);
        }

        glm::mat4 vp = last_vp_;

        // Ink for lines: linear so it tonemaps back to the OP-1 off-white.
        const glm::vec3 ink_lin{srgb_to_linear(INK.r), srgb_to_linear(INK.g),
                                srgb_to_linear(INK.b)};
        // Dark technical ink for edges ON light fills (near-black after ACES).
        const glm::vec3 ink_dark{0.010f, 0.010f, 0.012f};

        const bool have_mesh = mesh_renderer_.ready() && !emesh_.empty();
        MeshPush push{};
        push.mvp = vp;
        push.light_dir = glm::vec4(glm::normalize(glm::vec3(0.45f, 0.3f, 0.85f)), 0.0f);
        push.params = glm::vec4(0.22f, 1.0f, 1e9f, 1.0f);
        push.eye_mode = glm::vec4(camera_.position(), 0.0f);
        push.preview = preview_;

        // RENDERED mode: hardware path trace + progressive accumulation. Any
        // change (view, geometry, env, size, edit preview) restarts the sum.
        const bool pt_active = (display_ == DisplayMode::PathTraced) && rt_ok_ &&
                               have_mesh && !preview_active_;
        if (pt_active) {
            const HdriEntry* he = hdri_.active_entry();
            // Epsilon view compare: the camera eases asymptotically, so exact
            // mat4 equality would reset the accumulator forever.
            float vp_delta = 0.0f;
            for (int ci = 0; ci < 4; ++ci)
                for (int ri = 0; ri < 4; ++ri)
                    vp_delta = std::max(vp_delta, std::fabs(vp[ci][ri] - prev_pt_vp_[ci][ri]));
            bool reset = accum_count_ == 0 || prev_geom_rev_ != geometry_rev_ ||
                         vp_delta > 1e-5f || prev_env_ != hdri_.active() ||
                         prev_env_gain_ != env_gain_ || prev_env_rot_ != env_rot_deg_ ||
                         prev_env_sat_ != env_sat_ || prev_env_amb_ != env_ambient_ ||
                         prev_env_ground_ != env_ground_ ||
                         prev_env_ground_z_scale_ != env_ground_z_scale_ ||
                         prev_env_ground_z_offset_ != env_ground_z_offset_ ||
                         prev_pt_w_ != (uint32_t)fbw || prev_pt_h_ != (uint32_t)fbh;
            prev_geom_rev_ = geometry_rev_;
            prev_pt_vp_ = vp;
            prev_env_ = hdri_.active();
            prev_env_gain_ = env_gain_;
            prev_env_rot_ = env_rot_deg_;
            prev_env_sat_ = env_sat_;
            prev_env_amb_ = env_ambient_;
            prev_env_ground_ = env_ground_;
            prev_env_ground_z_scale_ = env_ground_z_scale_;
            prev_env_ground_z_offset_ = env_ground_z_offset_;
            prev_pt_w_ = (uint32_t)fbw;
            prev_pt_h_ = (uint32_t)fbh;
            accum_count_ = reset ? 1 : accum_count_ + 1;

            RtPush rp{};
            rp.inv_viewproj = glm::inverse(vp);
            rp.cam_pos = glm::vec4(camera_.position(), 4.0f); // 4 spp per frame
            float amb_rt = env_ambient_;
            {
                float dcl = glm::dot(he ? he->sh[0] : glm::vec3(1.0f),
                                     glm::vec3(0.2126f, 0.7152f, 0.0722f)) * 0.282095f;
                amb_rt *= glm::clamp(dcl * 3.0f, 0.15f, 8.0f);
            }
            rp.light_dir = glm::vec4(glm::radians(env_rot_deg_), env_sat_, amb_rt, 0.0f);
            rp.params = glm::vec4((float)(frame_no_ % 100000), he ? env_gain_ : 0.0f,
                                  1.0f, scene_radius_); // env background ON in render mode
            glm::vec3 sc = emesh_.center();
            const float floor_z = emesh_.bmin.z + env_ground_z_offset_ * scene_radius_;
            rp.ground = glm::vec4(sc.x, sc.y, floor_z,
                                  env_ground_ ? env_ground_z_scale_ : 0.0f);
            rt_.render(ctx_, frame, rp, he ? he->view : VK_NULL_HANDLE, hdri_.sampler(),
                       mesh_renderer_.imperfection_view(), mesh_renderer_.imperfection_sampler());
            accum_.run(ctx_, frame, accum_count_, reset);
        } else {
            accum_count_ = 0;
        }

        // Per-view matrices + framebuffer-space tile rects. views_[active] was
        // synced to camera_ above, so view 0..N all render from live state.
        glm::mat4 view_vps[4];
        glm::vec4 view_fb[4];
        {
            int ww = 0, wh = 0;
            glfwGetWindowSize(window_, &ww, &wh);
            float fsx = (float)fbw / (float)std::max(ww, 1);
            float fsy = (float)fbh / (float)std::max(wh, 1);
            for (int v = 0; v < view_count_; ++v) {
                const glm::vec4& r = view_rects_[v];
                float av = r.z / std::max(r.w, 1.0f);
                view_vps[v] = views_[v].proj(av) * views_[v].view();
                view_fb[v] = glm::vec4(r.x * fsx, r.y * fsy, r.z * fsx, r.w * fsy);
            }
        }

        // Pass 1: fills (AO'd afterwards). Lines wait for the overlay pass so
        // the ink stays clean over the occluded surfaces.
        bool want_ssao = false;
        if (!pt_active) {
        ctx_.begin_hdr_rendering(frame, bg);
        for (int v = 0; v < view_count_ && have_mesh; ++v) {
            ctx_.set_region(frame, view_fb[v].x, view_fb[v].y, view_fb[v].z, view_fb[v].w,
                            true);
            MeshPush push_v = push;
            push_v.mvp = view_vps[v];
            push_v.eye_mode = glm::vec4(views_[v].position(), push.eye_mode.w);
        {
            switch (display_) {
                case DisplayMode::Wireframe: {
                    // TECHNICAL wireframe: contour band for curved silhouettes,
                    // then a depth prepass so pass 2 can split VISIBLE edges
                    // (solid ink) from HIDDEN ones (faint) — Rhino-style.
                    MeshPush cp = push_v;
                    cp.eye_mode.w = 1.0f;
                    mesh_renderer_.draw(frame.cmd, cp, MeshRenderer::Pipe::Lit);
                    mesh_renderer_.draw(frame.cmd, push_v, MeshRenderer::Pipe::DepthOnly);
                    break;
                }
                case DisplayMode::Ghosted: {
                    // Depth prepass gives SSAO (and the LEQUAL fill) a surface.
                    mesh_renderer_.draw(frame.cmd, push_v, MeshRenderer::Pipe::DepthOnly);
                    MeshPush gp = push_v;
                    gp.params.w = 0.26f;
                    mesh_renderer_.draw(frame.cmd, gp, MeshRenderer::Pipe::Ghost);
                    want_ssao = true;
                    break;
                }
                case DisplayMode::Shaded:
                case DisplayMode::PathTraced: // placeholder until the RT pass lands
                    mesh_renderer_.draw(frame.cmd, push_v, MeshRenderer::Pipe::Lit);
                    want_ssao = true;
                    break;
            }
        }
        }
        ctx_.end_hdr_rendering(frame);

        // SSAO reconstructs positions from depth with ONE projection — mixed
        // ortho/persp tiles would feed it garbage, so it rests in split view.
        if (have_mesh && want_ssao && view_count_ == 1) {
            SsaoParams sp;
            sp.radius = 0.11f * scene_radius_;
            sp.intensity = 1.65f;
            sp.power = 1.8f;
            sp.bias = 0.0012f * scene_radius_;
            sp.ortho = camera_.ortho();
            // SHADED gets the indirect bounce; GHOSTED keeps pure AO (the
            // x-ray read gets muddy with bounce light).
            sp.gi = (display_ == DisplayMode::Shaded) ? 0.7f : 0.0f;
            ssao_.run(ctx_, frame, camera_.proj(aspect), sp);
        }

        // Pass 2: line overlays (and later: gizmos, snap glyphs).
        ctx_.begin_hdr_rendering_load(frame);
        for (int v = 0; v < view_count_; ++v) {
        ctx_.set_region(frame, view_fb[v].x, view_fb[v].y, view_fb[v].z, view_fb[v].w, true);
        if (show_grid_ && !pt_active && grid_.ready()) {
            LinePush gp{};
            gp.mvp = view_vps[v];
            gp.params = glm::vec4(-2e-5f, 0.0f, 0.0f, 0.0f); // sit BEHIND coplanar faces
            gp.color = glm::vec4(ink_lin * 0.8f, 0.08f);      // very light
            grid_.draw(frame.cmd, gp, true, 0, grid_axis_x_first_);
            gp.color = glm::vec4(srgb_to_linear(RED.r), srgb_to_linear(RED.g),
                                 srgb_to_linear(RED.b), 0.45f);
            grid_.draw(frame.cmd, gp, true, grid_axis_x_first_, 2);
            gp.color = glm::vec4(srgb_to_linear(GREEN.r), srgb_to_linear(GREEN.g),
                                 srgb_to_linear(GREEN.b), 0.45f);
            grid_.draw(frame.cmd, gp, true, grid_axis_y_first_, 2);
        }
        if (have_mesh) {
            LinePush lp{};
            lp.mvp = view_vps[v];
            // A tiny D32-scale epsilon keeps coplanar visible edges continuous.
            // The old 6e-5 NDC pull was 60x larger and exposed long hidden stubs.
            lp.params = glm::vec4(1e-6f, 0.0f, 0.0f, 0.0f);
            lp.preview = preview_;
            switch (display_) {
                case DisplayMode::Wireframe:
                    // Hidden edges first, whisper-faint and depth-free; then
                    // visible edges solid, depth-tested against the prepass.
                    if (show_hidden_) {
                        lp.color = glm::vec4(ink_lin * 1.0f, 0.10f);
                        lines_.draw(frame.cmd, lp, false);
                    }
                    lp.color = glm::vec4(ink_lin * 2.2f, 1.0f);
                    lines_.draw(frame.cmd, lp, true);
                    break;
                case DisplayMode::Ghosted:
                    // Hidden structure is an explicit x-ray layer. The visible
                    // shell is always depth-tested, for both light and dark fills.
                    if (show_hidden_) {
                        lp.color = glm::vec4(ink_lin * 1.2f, 0.30f);
                        lines_.draw(frame.cmd, lp, false);
                    }
                    lp.color = light_object_ ? glm::vec4(ink_dark, 0.9f)
                                             : glm::vec4(ink_lin * 1.6f, 0.85f);
                    lines_.draw(frame.cmd, lp, true);
                    break;
                case DisplayMode::Shaded:
                case DisplayMode::PathTraced:
                    if (show_hidden_) { // hidden structure, whisper-faint
                        lp.color = glm::vec4(ink_lin * 1.0f, 0.08f);
                        lines_.draw(frame.cmd, lp, false);
                    }
                    lp.color = light_object_ ? glm::vec4(ink_dark, 1.0f)
                                             : glm::vec4(ink_lin * 1.8f, 1.0f);
                    lines_.draw(frame.cmd, lp, true); // depth-tested edge overlay
                    break;
            }
        }
        } // view loop
        ctx_.end_hdr_rendering(frame);
        } // !pt_active

        ctx_.begin_swapchain_rendering(frame, black);
        tonemap_.draw(frame, ctx_.hdr_view(), grade_);
        ui_.end_frame(frame.cmd);
        ctx_.end_swapchain_rendering(frame);

        const bool capture_frame = screenshot_pending_ ||
                                   (autoshot_ && frame_no_ + 1 == 24);
        if (capture_frame) {
            screenshot_pending_ = false;
            std::string out;
            if (save_swapchain_png(ctx_, frame, &out))
                std::printf("[6photon] screenshot: %s\n", out.c_str());
            if (autoshot_) glfwSetWindowShouldClose(window_, GLFW_TRUE);
        } else {
            ctx_.end_frame(frame);
        }
        ++frame_no_;
    }
}

static std::string settings_path() {
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.config/6photon/settings";
}

void App::load_settings() {
    std::ifstream f(settings_path());
    std::string k;
    float v;
    while (f >> k >> v) {
        if (k == "sidebar_w") sidebar_w_px_ = v;
        else if (k == "show_grid") show_grid_ = v > 0.5f;
        else if (k == "show_gumball") show_gumball_ = v > 0.5f;
        else if (k == "env_rot") env_rot_deg_ = v;
        else if (k == "env_gain") env_gain_ = v;
        else if (k == "env_sat") env_sat_ = v;
        else if (k == "env_ambient") env_ambient_ = v;
        else if (k == "env_ground") env_ground_ = (v != 0.0f);
        else if (k == "env_ground_z_scale")
            env_ground_z_scale_ = std::clamp(v, 0.25f, 4.0f);
        else if (k == "env_ground_z_offset")
            env_ground_z_offset_ = std::clamp(v, -1.0f, 1.0f);
        else if (k == "view_layout") view_layout_ = ((int)v == 2 || (int)v == 4) ? (int)v : 1;
        else if (k == "panel_obj_h") panel_obj_h_ = v;
        else if (k == "panel_mat_h") panel_mat_h_ = v;
        else if (k == "panel_env_h") panel_env_h_ = v;
        else if (k == "show_hidden") show_hidden_ = (v != 0.0f);
        else if (k == "units") units_ = std::clamp((int)v, 0, 2);
    }
}

void App::save_settings() {
    std::filesystem::create_directories(
        std::filesystem::path(settings_path()).parent_path());
    std::ofstream f(settings_path(), std::ios::trunc);
    f << "sidebar_w " << sidebar_w_px_ << "\n"
      << "show_grid " << (show_grid_ ? 1 : 0) << "\n"
      << "show_gumball " << (show_gumball_ ? 1 : 0) << "\n"
      << "env_rot " << env_rot_deg_ << "\n"
      << "env_gain " << env_gain_ << "\n"
      << "env_sat " << env_sat_ << "\n"
      << "env_ambient " << env_ambient_ << "\n"
      << "env_ground " << (env_ground_ ? 1 : 0) << "\n"
      << "env_ground_z_scale " << env_ground_z_scale_ << "\n"
      << "env_ground_z_offset " << env_ground_z_offset_ << "\n"
      << "view_layout " << view_layout_ << "\n"
      << "panel_obj_h " << panel_obj_h_ << "\n"
      << "panel_mat_h " << panel_mat_h_ << "\n"
      << "panel_env_h " << panel_env_h_ << "\n"
      << "show_hidden " << (show_hidden_ ? 1 : 0) << "\n"
      << "units " << units_ << "\n";
}

void App::cleanup() {
    // The picker worker captures App state. Keep App alive until it has
    // finished instead of allowing a detached thread to write after teardown.
    if (dialog_thread_.joinable()) dialog_thread_.join();
    save_settings();
    vkDeviceWaitIdle(ctx_.device());
    hdri_.shutdown(ctx_); // ImGui thumbnail descriptors must go before ImGui does
    ui_.shutdown(ctx_);
    tonemap_.shutdown(ctx_);
    ssao_.shutdown(ctx_);
    lines_.shutdown(ctx_);
    grid_.shutdown(ctx_);
    bg_.shutdown(ctx_);
    mesh_renderer_.shutdown(ctx_);
    ctx_.shutdown();
    glfwDestroyWindow(window_);
    glfwTerminate();
}

// ------------------------------ input ---------------------------------------

void App::on_framebuffer_size(GLFWwindow* w, int, int) {
    static_cast<App*>(glfwGetWindowUserPointer(w))->ctx_.notify_resize();
}

void App::on_drop(GLFWwindow* w, int count, const char** paths) {
    auto* app = static_cast<App*>(glfwGetWindowUserPointer(w));
    if (count > 0) app->load_file(paths[0]);
}

void App::on_key(GLFWwindow* w, int key, int, int action, int mods) {
    auto* app = static_cast<App*>(glfwGetWindowUserPointer(w));
    if (action != GLFW_PRESS && action != GLFW_REPEAT) return;
    if (app->ui_.wants_keyboard()) return;

    const bool ctrl = (mods & GLFW_MOD_CONTROL) != 0;
    const bool alt = (mods & GLFW_MOD_ALT) != 0;
    const bool shift = (mods & GLFW_MOD_SHIFT) != 0;

    switch (key) {
        case GLFW_KEY_TAB:
            if (ctrl) { // ctrl+tab: cycle display modes
                app->display_ = (DisplayMode)(((int)app->display_ + 1) % 4);
            } else if (!app->transform_active()) {
                // tab: cycle edit modes (object -> point -> edge -> face)
                app->edit_mode_ = (EditMode)(((int)app->edit_mode_ + 1) % 4);
                app->sel_.clear();
                app->hover_ = -1;
            }
            break;
        case GLFW_KEY_Z:
            if (ctrl && shift) app->redo();
            else if (ctrl) app->undo();
            else app->refit(); // Z: zoom extents
            break;
        case GLFW_KEY_HOME:
            app->refit();
            break;
        case GLFW_KEY_F:
            if (alt) app->refit();          // alt+F: frame ALL, always
            else app->refit_selection();    // F: frame selection (all if none)
            break;
        case GLFW_KEY_O:
            if (ctrl) app->open_file_dialog();
            else app->camera_.set_ortho(!app->camera_.ortho());
            break;
        case GLFW_KEY_Y:
            if (ctrl) app->redo(); // the other redo convention
            break;
        case GLFW_KEY_A:
            if (ctrl) app->select_all();
            break;
        case GLFW_KEY_I:
            if (ctrl) app->invert_selection();
            break;
        case GLFW_KEY_V:
            if (ctrl) app->paste_clipboard();
            break;
        case GLFW_KEY_Q:
        case GLFW_KEY_W:
            if (ctrl) glfwSetWindowShouldClose(w, GLFW_TRUE);
            break;
        case GLFW_KEY_1:
            if (alt) app->set_view_layout(1);
            break;
        case GLFW_KEY_2:
            if (alt) app->set_view_layout(2);
            break;
        case GLFW_KEY_4:
            if (alt) app->set_view_layout(4);
            break;
        case GLFW_KEY_H:
            app->show_ui_ = !app->show_ui_;
            break;
        case GLFW_KEY_G:
            app->show_grid_ = !app->show_grid_;
            break;
        case GLFW_KEY_F12:
            app->screenshot_pending_ = true;
            break;

        // --- commands (Rhino nicknames from the 6Photon spec) -----------------
        case GLFW_KEY_M:
            if (!ctrl) app->start_command(Cmd::Move);
            break;
        case GLFW_KEY_C:
            if (ctrl) app->copy_selection();
            else app->start_command(Cmd::Copy);
            break;
        case GLFW_KEY_R:
            if (!ctrl) app->start_command(alt ? Cmd::Rotate3D : Cmd::Rotate);
            break;
        case GLFW_KEY_S:
            // ctrl+S: export binary STL; ctrl+shift+S: binary PLY.
            // STEP stays import-only by design.
            if (ctrl) app->export_mesh(shift);
            else app->start_command(alt ? Cmd::Scale1D : Cmd::Scale);
            break;
        case GLFW_KEY_P:
            if (!ctrl) app->start_command(Cmd::PushPull);
            break;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER:
            if (app->cmd_ != Cmd::None) {
                if (!app->numbuf_.empty()) app->apply_numeric();
                else if (app->preview_active_) app->advance_command();
            }
            break;
        case GLFW_KEY_BACKSPACE:
            if (!app->numbuf_.empty()) app->numbuf_.pop_back();
            break;
        case GLFW_KEY_DELETE:
            app->delete_selection();
            break;
        case GLFW_KEY_ESCAPE:
            if (app->transform_active()) {
                app->cancel_command(true);
            } else if (app->marquee_ || app->lmb_down_) {
                app->marquee_ = false;       // abandon an in-flight marquee
                app->marquee_finalize_ = false;
                app->lmb_down_ = false;
            } else {
                app->sel_.clear();
                app->hint_.clear();
            }
            break;
        default:
            break;
    }
}

void App::on_mouse_button(GLFWwindow* w, int button, int action, int mods) {
    auto* app = static_cast<App*>(glfwGetWindowUserPointer(w));
    bool down = (action == GLFW_PRESS);
    if (down && app->ui_.wants_mouse()) return;
    if (down && app->view_count_ > 1) { // pressing in a tile focuses it
        double mx = 0, my = 0;
        glfwGetCursorPos(w, &mx, &my);
        app->switch_view(app->view_at((float)mx, (float)my));
    }

    const bool shift = (mods & GLFW_MOD_SHIFT) != 0;

    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        if (down) {
            if (app->cmd_ != Cmd::None) {
                app->click_pending_ = true; // commands advance on press
                app->click_shift_ = shift;
            } else {
                double mx = 0, my = 0;
                glfwGetCursorPos(w, &mx, &my);
                app->lmb_down_ = true;
                // Arm a gumball probe only when one can actually exist. This
                // keeps an empty-scene or gumball-off click from becoming a
                // permanent "active transform" that blocks Open/Add.
                app->gum_try_ = app->show_gumball_ && !app->emesh_.empty() &&
                                !app->sel_.empty();
                app->marquee_ = false;
                app->marquee_a_ = app->marquee_b_ = glm::vec2((float)mx, (float)my);
            }
        } else {
            if (app->gum_.kind != 0) {
                app->gum_release_ = true; // gumball drag commits on release
            } else if (app->marquee_) {
                app->marquee_finalize_ = true; // classified next update_editor
                app->click_shift_ = shift;
            } else if (app->lmb_down_) {
                app->click_pending_ = true; // plain click = single pick
                app->click_shift_ = shift;
            }
            app->lmb_down_ = false;
        }
    }

    // MX Master thumb buttons: FRONT (forward) drags orbit, BACK drags pan.
    if (button == GLFW_MOUSE_BUTTON_4) { // BACK: orbit
        app->orbiting_ = down;
        app->camera_.set_orbiting(down);
        if (!down) app->panning_ = false;
        glfwGetCursorPos(w, &app->last_x_, &app->last_y_);
        return;
    }
    if (button == GLFW_MOUSE_BUTTON_5) { // FRONT: pan
        app->panning_ = down;
        if (down) app->pan_depth_pending_ = true;
        glfwGetCursorPos(w, &app->last_x_, &app->last_y_);
        return;
    }

    // RMB / MMB: orbit; +Shift: pan. LMB stays free for selection & commands.
    if (button == GLFW_MOUSE_BUTTON_RIGHT || button == GLFW_MOUSE_BUTTON_MIDDLE) {
        if (down && shift) {
            app->panning_ = true;
            app->pan_depth_pending_ = true;
        } else if (down) {
            app->orbiting_ = true;
            app->camera_.set_orbiting(true);
            if (button == GLFW_MOUSE_BUTTON_RIGHT) {
                // Double-RMB re-pivots onto the surface under the cursor.
                double now = glfwGetTime();
                double mx = 0, my = 0;
                glfwGetCursorPos(w, &mx, &my);
                bool same_spot = std::fabs(mx - app->last_rclick_x_) < 6.0 &&
                                 std::fabs(my - app->last_rclick_y_) < 6.0;
                if (now - app->last_rclick_time_ < 0.30 && same_spot)
                    app->pivot_pick_pending_ = true;
                app->last_rclick_time_ = now;
                app->last_rclick_x_ = mx;
                app->last_rclick_y_ = my;
            }
        } else {
            app->panning_ = false;
            if (app->orbiting_) {
                app->orbiting_ = false;
                app->camera_.set_orbiting(false);
            }
        }
    }
    glfwGetCursorPos(w, &app->last_x_, &app->last_y_);
}

void App::on_cursor_pos(GLFWwindow* w, double x, double y) {
    auto* app = static_cast<App*>(glfwGetWindowUserPointer(w));
    double dx = x - app->last_x_;
    double dy = y - app->last_y_;
    app->last_x_ = x;
    app->last_y_ = y;

    if (app->orbiting_) {
        app->camera_.orbit((float)dx, (float)dy);
    } else if (app->panning_) {
        int ww = 0, wh = 0;
        glfwGetWindowSize(w, &ww, &wh);
        app->camera_.pan((float)dx, (float)dy, (float)std::max(wh, 1));
    }
}

void App::on_scroll(GLFWwindow* w, double, double yoff) {
    auto* app = static_cast<App*>(glfwGetWindowUserPointer(w));
    if (app->view_count_ > 1) {
        double mx = 0, my = 0;
        glfwGetCursorPos(w, &mx, &my);
        app->switch_view(app->view_at((float)mx, (float)my));
    }
    if (app->ui_.wants_mouse()) return;
    app->camera_.dolly((float)yoff);
}

} // namespace photon
