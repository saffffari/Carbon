#include "app.hpp"
#include "trace.hpp"
#include "cad/document_json.hpp"
#include "format_io.hpp"
#include "alu/part_mesh.hpp"
#include <map>

#include "alu/bom.hpp"
#include "blender_export.hpp"
#include "exporter.hpp"
#include "materials.hpp"
#include "mesh_loader.hpp"
#include "ply_writer.hpp"
#include "screenshot.hpp"
#include "step_cache.hpp"
#include "step_loader.hpp"
#include "rich_loader.hpp"
#include "primitives.hpp"
#include "theme.hpp"

#include <thread>
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>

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
    if (!rt_ok_) std::printf("[carbon] hardware RT unavailable — RENDERED falls back to shaded\n");
    accum_.init(ctx_);
    tonemap_.init(ctx_);
    ui_.init(ctx_, window_);
    init_item_catalog();

    // HDRI folders, easyhdri-style: ship a few CC0 studios, let the user drop
    // more into ~/.config/carbon/hdri or point SIXP_HDRI_DIR anywhere.
    hdri_.init(ctx_);
    {
        std::vector<std::string> dirs = {std::string(PHOTON_ASSET_DIR) + "/hdri"};
        if (const char* home = std::getenv("HOME")) {
            dirs.push_back(std::string(home) + "/.config/carbon/hdri");
            dirs.push_back(std::string(home) + "/.local/share/carbon/hdri");
            dirs.push_back(std::string(home) + "/.config/6photon/hdri"); // pre-rename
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
    {
        std::string error;
        if (!agent_bridge_.start_from_environment(&error) && !error.empty())
            std::fprintf(stderr, "[carbon] agent bridge: %s\n", error.c_str());
    }
    {
        std::string shortcut_error;
        if (std::filesystem::exists(Shortcuts::path()) && !shortcuts_.load(Shortcuts::path(), &shortcut_error))
            std::fprintf(stderr, "[carbon] shortcuts: %s\n", shortcut_error.c_str());
    }

    if (!initial_file.empty()) {
        load_file(initial_file);
    } else {
        // A blank window is a rail workspace: nothing to delete first, the
        // 10 / 100 mm grid reads as a floor at this distance, and W lays the
        // first rail where you click.
        int fbw = 0, fbh = 0;
        glfwGetFramebufferSize(window_, &fbw, &fbh);
        const float aspect = (fbh > 0) ? (float)fbw / (float)fbh : 16.0f / 9.0f;
        scene_radius_ = 500.0f; // one metre of bench
        camera_.set_scene_scale(scene_radius_);
        camera_.fit(glm::vec3(0.0f), scene_radius_, aspect);
        camera_.snap();
        rebuild_grid();
        hint_.clear();
        dirty_ = false; // pristine default; closing untouched must not prompt
        // A blank document is an exact timeline: sketch, extrude, fillet,
        // curves and surfaces commit features. W still starts a frame (the
        // empty timeline gives way). CARBON_MESH_DOCUMENT keeps the mesh
        // document for the legacy sketch-feature scenarios.
        if (!std::getenv("CARBON_MESH_DOCUMENT")) cad_new();
    }
    // Automation hook for the same App method used by FILE > EXPORT BLENDER
    // PACKAGE. Together with --shot this exercises the final command path.
    if (std::getenv("SIXP_BLENDER_EXPORT")) export_blender_package();
    // Bounded integration smoke: exercise the same transform, undo/redo,
    // Save and Open paths as the UI, exclusively in an explicit copy.
    if (autoshot_) if (const char* target = std::getenv("CARBON_VERIFY_FRAME_COPY")) {
        if (alu_.parts.empty()) throw std::runtime_error("FRAME TEST NEEDS A FREE PART");
        if (const char* source = std::getenv("CARBON_VERIFY_IMPORT")) load_file(source);
        const uint32_t part_id = alu_.parts.back().id;
        std::vector<uint32_t> bodies;
        for (const auto& [id, s] : alu_solids_) if (id == part_id) bodies.push_back(s);
        const auto before = alu::extract_part(emesh_, bodies);
        backup_ = emesh_; sel_ = bodies; sel_kind_ = EditMode::Object;
        cmd_ = Cmd::Move; cmd_verts_.clear();
        for (auto s : bodies) { auto vv = emesh_.solid_verts(s); cmd_verts_.insert(cmd_verts_.end(), vv.begin(), vv.end()); }
        commit_edit(glm::translate(glm::mat4(1), glm::vec3(3, -2, 1)), true);
        const auto moved = alu::extract_part(emesh_, bodies);
        undo();
        if (alu::extract_part(emesh_, bodies).pos != before.pos) throw std::runtime_error("FRAME UNDO FAILED");
        redo();
        if (alu::extract_part(emesh_, bodies).pos != moved.pos) throw std::runtime_error("FRAME REDO FAILED");
        std::map<uint32_t, EditMesh> expected;
        for (const auto& p : alu_.parts) {
            std::vector<uint32_t> solids;
            for (const auto& [id, s] : alu_solids_) if (id == p.id) solids.push_back(s);
            expected.emplace(p.id, alu::extract_part(emesh_, solids));
        }
        if (!write_mesh_file(target, true)) throw std::runtime_error("FRAME SAVE FAILED");
        const auto records = alu_;
        load_file(target);
        if (alu_.parts.size() != expected.size() || alu_.rails.size() != records.rails.size())
            throw std::runtime_error("FRAME RELOAD COUNTS FAILED");
        for (const auto& p : alu_.parts) {
            std::vector<uint32_t> solids;
            for (const auto& [id, s] : alu_solids_) if (id == p.id) solids.push_back(s);
            auto actual = alu::extract_part(emesh_, solids);
            const auto& e = expected.at(p.id);
            if (actual.pos != e.pos || actual.tris != e.tris || actual.tri_material != e.tri_material)
                throw std::runtime_error("FRAME GEOMETRY RELOAD FAILED: " + p.name);
        }
        std::printf("[carbon] FRAME VERIFY PASS: transform, undo, redo, save/reopen; %zu components exact\n", expected.size());
    }
    if (autoshot_) if (const char* selected = std::getenv("CARBON_VERIFY_SELECTION")) {
        const uint32_t id = (uint32_t)std::strtoul(selected, nullptr, 10);
        if (id >= emesh_.solid_count) throw std::runtime_error("SELECTION VERIFY ID OUT OF RANGE");
        sel_kind_ = edit_mode_ = EditMode::Object; sel_.assign(1, id);
    }
    if (autoshot_) camera_.snap(); // headless capture: no easing, let accumulation build

    main_loop();
    cleanup();
}

void App::init_window() {
    if (!glfwInit()) {
        std::fprintf(stderr, "[carbon] glfwInit failed\n");
        std::exit(1);
    }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_DECORATED, GLFW_FALSE); // seamless: no WM chrome
    // Scripted review runs (tools/carbon_review_session.py) open beside a
    // person who may be typing elsewhere; do not take their keyboard.
    if (std::getenv("CARBON_NO_FOCUS")) {
        glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);
    }
    // Open windowed: 4:3, half the screen wide, centered on the work area.
    int wx = 0, wy = 0, ww = 1920, wh = 1080;
    if (GLFWmonitor* mon = glfwGetPrimaryMonitor())
        glfwGetMonitorWorkarea(mon, &wx, &wy, &ww, &wh);
    width_ = ww / 2;
    height_ = width_ * 3 / 4;
    if (height_ > wh - 40) { height_ = wh - 40; width_ = height_ * 4 / 3; }
    // CARBON_WINDOW_SIZE=WxH pins the logical window size (scripted review
    // and screenshot runs want a known framebuffer).
    if (const char* ws = std::getenv("CARBON_WINDOW_SIZE")) {
        int w = 0, h = 0;
        if (std::sscanf(ws, "%dx%d", &w, &h) == 2 && w >= 320 && h >= 240 &&
            w <= 16384 && h <= 16384) {
            width_ = w;
            height_ = h;
        }
    }
    window_ = glfwCreateWindow(width_, height_, "carbon \xc2\xb7 build " __DATE__, nullptr, nullptr);
    glfwSetWindowPos(window_, wx + (ww - width_) / 2, wy + (wh - height_) / 2);
    if (!window_) {
        std::fprintf(stderr, "[carbon] window creation failed\n");
        std::exit(1);
    }
    // Window/taskbar icon — the Carbon 6C mark. (No-op on Wayland, where the
    // .desktop entry's icon rules; packaging/install.sh handles that.)
    {
        int iw = 0, ih = 0, comp = 0;
        if (stbi_uc* px = stbi_load(PHOTON_ASSET_DIR "/icon/carbon-256.png", &iw, &ih,
                                    &comp, 4)) {
            GLFWimage img{iw, ih, px};
            glfwSetWindowIcon(window_, 1, &img);
            stbi_image_free(px);
        }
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

void App::init_item_catalog() {
    item_catalog_.close();
    item_catalog_status_.clear();

    std::vector<std::filesystem::path> candidates;
    if (const char* explicit_path = std::getenv("CARBON_ITEM24_CATALOG");
        explicit_path && *explicit_path)
        candidates.emplace_back(explicit_path);
    candidates.emplace_back(std::string(PHOTON_DATA_DIR) +
                            "/item24/generated/catalog.sqlite3");
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
        candidates.emplace_back(std::filesystem::path(xdg) / "carbon/item24/catalog.sqlite3");
    if (const char* home = std::getenv("HOME"); home && *home)
        candidates.emplace_back(std::filesystem::path(home) /
                                ".local/share/carbon/item24/catalog.sqlite3");

    std::string last_error;
    for (const std::filesystem::path& path : candidates) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec) || ec) continue;
        std::string err;
        if (!item_catalog_.open(path.string(), &err)) {
            last_error = std::move(err);
            continue;
        }
        if (!item_browser_.bind(&item_catalog_, &err)) {
            last_error = std::move(err);
            item_catalog_.close();
            continue;
        }
        apply_item_catalog_filters();
        const std::int64_t count = item_catalog_.item_count(&err);
        if (count < 0) {
            last_error = std::move(err);
            item_catalog_.close();
            continue;
        }
        item_catalog_status_ = std::to_string(count) + " ITEM COMPONENTS · " +
                               path.filename().string();
        std::printf("[carbon] item catalog: %s (%lld definitions)\n",
                    path.string().c_str(), (long long)count);
        return;
    }

    item_catalog_status_ =
        last_error.empty()
            ? "INDEX NOT BUILT · RUN tools/item24_catalog_import.py ON THE OFFICIAL PACKAGE"
            : "ITEM INDEX UNREADABLE · " + last_error;
}

void App::apply_item_catalog_filters() {
    if (!item_catalog_.is_open()) return;
    item24::BrowserFilters filters;
    filters.text = item_query_.data();
    filters.ready_cad_only = item_ready_only_;
    const auto& categories = item_browser_.categories();
    if (item_category_ > 0 && item_category_ <= (int)categories.size())
        filters.category = categories[(size_t)item_category_ - 1];
    else
        item_category_ = 0;
    std::string err;
    if (!item_browser_.set_filters(std::move(filters), &err))
        item_catalog_status_ = "ITEM QUERY FAILED · " + err;
}

void App::insert_selected_item(bool begin_move) {
    if (transform_active()) {
        hint_ = "FINISH OR CANCEL THE ACTIVE TRANSFORM FIRST";
        return;
    }
    const item24::CatalogItem* selected = item_browser_.selected_row();
    if (!selected) {
        hint_ = "SELECT AN ITEM COMPONENT FIRST";
        return;
    }

    std::string err;
    const std::vector<item24::CatalogAsset> assets =
        item_catalog_.assets(selected->definition_id, &err);
    if (!err.empty()) {
        hint_ = "ITEM CAD LOOKUP FAILED: " + err;
        return;
    }
    const item24::CatalogAsset* ready = nullptr;
    for (const item24::CatalogAsset& asset : assets)
        if (asset.importable) {
            ready = &asset;
            break;
        }
    if (!ready) {
        hint_ = "EXACT NATIVE CAD FOUND · SOLID EDGE CONVERSION REQUIRED";
        return;
    }

    std::vector<std::filesystem::path> paths;
    if (!ready->path.empty()) {
        const std::filesystem::path raw(ready->path);
        paths.push_back(raw);
        if (raw.is_relative() && !item_catalog_.path().empty())
            paths.push_back(std::filesystem::path(item_catalog_.path()).parent_path() / raw);
    }
    constexpr const char* kFileUri = "file://";
    if (ready->uri.rfind(kFileUri, 0) == 0)
        paths.emplace_back(ready->uri.substr(std::char_traits<char>::length(kFileUri)));
    if (ready->member.empty() && !ready->source_local_path.empty())
        paths.emplace_back(ready->source_local_path);

    std::filesystem::path source;
    for (const std::filesystem::path& candidate : paths) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
            source = candidate;
            break;
        }
    }
    if (source.empty()) {
        hint_ = "READY STEP IS ARCHIVED · MATERIALIZE THIS ASSET FROM THE ITEM INDEX";
        return;
    }

    const bool synchronous_automation =
        autoshot_ || mat_all_ >= 0 ||
        std::getenv("SIXP_BLENDER_EXPORT") != nullptr;
    if (file_is_step(source.string()) && !synchronous_automation) {
        PendingStepLoad request;
        request.kind = PendingStepLoad::Kind::InsertItem;
        request.path = source.string();
        request.begin_move = begin_move;
        request.item_name = selected->name;
        request.item_category = selected->category;
        request.item_supplier = selected->supplier;
        request.item_definition_id = selected->definition_id;
        request.item_part_number = selected->part_number;
        begin_step_load(std::move(request));
        return;
    }

    EditMesh loaded;
    if (file_is_step(source.string())) {
        if (!load_step_cached(source.string(), &loaded, &err)) {
            hint_ = "ITEM CAD LOAD FAILED: " + err;
            return;
        }
    } else if (file_is_rich(source.string())) {
        if (!load_rich(source.string(), &loaded, &err)) {
            hint_ = "ITEM CAD LOAD FAILED: " + err;
            return;
        }
    } else {
        Mesh imported = load_mesh(source.string(), &err);
        if (imported.empty()) {
            hint_ = "ITEM CAD LOAD FAILED: " + err;
            return;
        }
        loaded = EditMesh::from_mesh(imported);
    }
    if (loaded.empty()) {
        hint_ = "ITEM CAD LOAD FAILED: EMPTY GEOMETRY";
        return;
    }

    backup_ = emesh_;
    push_undo();
    const uint32_t first_solid = emesh_.solid_count;
    if (emesh_.empty()) emesh_ = std::move(loaded);
    else emesh_.append(loaded);
    for (uint32_t solid = first_solid; solid < emesh_.solid_count; ++solid)
        import_src_.push_back({solid, source.string()});
    alu_register_import(first_solid, source.string());
    for (uint32_t solid = first_solid; solid < emesh_.solid_count; ++solid) {
        BlenderEntityMetadata meta;
        meta.solid_id = solid;
        meta.name = selected->name.empty() ? "ITEM COMPONENT" : selected->name;
        meta.kind = selected->category.empty() ? "item24-part" : selected->category;
        meta.supplier = selected->supplier.empty() ? "item24" : selected->supplier;
        meta.catalog_key = selected->definition_id;
        meta.article_no = selected->part_number;
        meta.source_path = source.string();
        // Filename-derived article candidates are not proof that a part is
        // currently orderable. A future supplier snapshot may promote this.
        meta.article_verified = false;
        catalog_import_meta_.push_back(std::move(meta));
    }
    sel_.clear();
    for (uint32_t solid = first_solid; solid < emesh_.solid_count; ++solid)
        sel_.push_back(solid);
    sel_kind_ = EditMode::Object;
    edit_mode_ = EditMode::Object;
    hover_ = -1;
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
    hint_ = "INSERTED ITEM " +
            (selected->part_number.empty() ? selected->name : selected->part_number) +
            " · SELECTED FOR PLACEMENT";
    if (begin_move) start_command(Cmd::Move);
}

void App::load_file(const std::string& path) {
    if (transform_active()) {
        hint_ = "FINISH OR CANCEL THE ACTIVE TRANSFORM FIRST";
        return;
    }
    // .aluframe documents regenerate from their records (editor_frame.cpp).
    {
        std::string lower = path;
        for (auto& c : lower) c = (char)std::tolower((unsigned char)c);
        if (std::filesystem::path(lower).extension() == ".carbon-surface") {
            cancel_step_load();
            cad_mode_ = false;
            open_nurbs(path);
            return;
        }
        if (lower.size() > 9 && lower.compare(lower.size() - 9, 9, ".aluframe") == 0) {
            cancel_step_load();
            cad_mode_ = false;
            alu_open(path);
            return;
        }
        // .carbon-part documents replay from their sketch features.
        if (std::filesystem::path(lower).extension() == ".carbon-part") {
            cancel_step_load();
            cad_mode_ = false;
            part_open(path);
            return;
        }
        // .carbon is the exact timeline (GEOMETRY.md "Exact modeling core").
        if (std::filesystem::path(lower).extension() == ".carbon") {
            cancel_step_load();
            cad_open(path);
            return;
        }
    }
    // Everything else opens as a mesh (STEP/IGES through the fast cached
    // viewer path; the first exact tool turns it into a timeline).
    cad_mode_ = false;
    const bool synchronous_automation =
        autoshot_ || mat_all_ >= 0 ||
        std::getenv("SIXP_BLENDER_EXPORT") != nullptr;
    if (file_is_step(path) && !synchronous_automation) {
        PendingStepLoad request;
        request.kind = PendingStepLoad::Kind::OpenFile;
        request.path = path;
        request.append_to_frame = !alu_.empty();
        begin_step_load(std::move(request));
        return;
    }
    cancel_step_load();
    std::string err, note; // note: what a file's materials could not supply
    EditMesh loaded;
    if (file_is_step(path)) {
        if (!load_step_cached(path, &loaded, &err)) {
            std::fprintf(stderr, "[carbon] load failed: %s (%s)\n", path.c_str(),
                         err.empty() ? "unknown" : err.c_str());
            return;
        }
    } else if (file_is_rich(path)) {
        if (!load_rich(path, &loaded, &err, &note)) {
            std::fprintf(stderr, "[carbon] load failed: %s (%s)\n", path.c_str(),
                         err.empty() ? "unknown" : err.c_str());
            hint_ = "LOAD FAILED: " + err;
            return;
        }
    } else {
        // A point-cloud PLY belongs in Photon, not Carbon. The header-only
        // classifier is effectively instant; do not read gigabytes of vertex
        // payload merely to discover there are no faces after the fact.
        std::string mesh_ext = std::filesystem::path(path).extension().string();
        for (char& c : mesh_ext) c = (char)std::tolower((unsigned char)c);
        if (mesh_ext == ".ply" && !file_is_mesh(path)) {
            hint_ = "POINT-CLOUD PLY · OPEN IN PHOTON";
            std::fprintf(stderr, "[carbon] %s: %s\n", path.c_str(), hint_.c_str());
            return;
        }
        Mesh m = load_mesh(path, &err, &note);
        if (m.empty()) {
            std::fprintf(stderr, "[carbon] load failed: %s (%s)\n", path.c_str(),
                         err.empty() ? "unknown" : err.c_str());
            return;
        }
        loaded = EditMesh::from_mesh(m);
    }
    // A live frame treats an opened mesh as an IMPORT: append the part so it
    // can be mounted (N), instead of replacing the document. One undo entry;
    // the source path rides along for .aluframe persistence.
    if (!alu_.empty()) {
        backup_ = emesh_;
        push_undo();
        const uint32_t sbase = emesh_.solid_count;
        if (emesh_.empty()) emesh_ = std::move(loaded);
        else emesh_.append(loaded);
        for (uint32_t s = sbase; s < emesh_.solid_count; ++s)
            import_src_.push_back({s, path});
        alu_register_import(sbase, path);
        sel_.clear();
        for (uint32_t s = sbase; s < emesh_.solid_count; ++s) sel_.push_back(s);
        sel_kind_ = EditMode::Object;
        edit_mode_ = EditMode::Object;
        hover_ = -1;
        scene_radius_ = std::max(emesh_.radius(), 1e-4f);
        camera_.set_scene_scale(scene_radius_);
        rebuild_grid();
        rebuild_render_data();
        hint_ = note.empty() ? "IMPORTED \xC2\xB7 N MOUNTS IT ON A SLOT" : note;
        return;
    }
    sketch_clear(); // a work plane pinned to the old document is meaningless
    alu_clear();    // frame records belong to the old document too
    part_clear();   // and so do its sketch features
    import_src_.clear();
    catalog_import_meta_.clear();
    sel_.clear();
    hover_ = -1;
    reset_transform_state();
    undo_stack_.clear();
    redo_stack_.clear();
    solid_hidden_.clear();
    solid_locked_.clear();
    hint_ = note;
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
    std::printf("[carbon] %s: %zu verts / %zu tris -> %zu faces, %u solids\n",
                path.c_str(), emesh_.pos.size(), emesh_.tris.size(),
                emesh_.faces.size(), emesh_.solid_count);
}

// Each solid's triangles as index runs into the render mesh (bodies are mostly
// contiguous), so the selection / hover tint can draw exactly one part's
// surface. Call whenever mesh_ / render_tri_src_ change.
void App::rebuild_solid_runs() {
    solid_runs_.assign(emesh_.solid_count, {});
    for (uint32_t r = 0; r < (uint32_t)render_tri_src_.size(); ++r) {
        const uint32_t t = render_tri_src_[r];
        if (t >= emesh_.tri_solid.size()) continue;
        const uint32_t s = emesh_.tri_solid[t];
        if (s >= solid_runs_.size()) continue;
        std::vector<glm::uvec2>& runs = solid_runs_[s];
        if (!runs.empty() && runs.back().x + runs.back().y == r * 3) runs.back().y += 3;
        else runs.push_back({r * 3, 3});
    }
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
    Trace t_rd("    render data");
    {
        Trace t("      to_render_mesh");
        mesh_ = emesh_.to_render_mesh(&render_tri_src_, &vert_src_, &solid_hidden_);
    }
    rebuild_solid_runs();
    // Everything outside the active component carries a flag in the spare
    // colour channel; the shaded pass draws it as a ghost (mesh.frag).
    const bool focus = tree_focus_ && tree_outside_.size() == emesh_.solid_count;
    if (focus) {
        for (size_t i = 0; i < mesh_.verts.size(); ++i) {
            const uint32_t src = vert_src_[i];
            const uint32_t s = src < vert_solid_.size() ? vert_solid_[src] : 0;
            if (s < tree_outside_.size() && tree_outside_[s]) mesh_.verts[i].color.b = 255;
        }
    }
    if (preview_active_) {
        for (size_t i = 0; i < mesh_.verts.size(); ++i) {
            uint32_t src = vert_src_[i];
            if (src < moving_flags_.size() && moving_flags_[src])
                mesh_.verts[i].color.a = 0; // vertex shader applies the preview
        }
    }
    {
        Trace t("      mesh upload");
        mesh_renderer_.upload(ctx_, mesh_);
    }
    // Context keeps its ghosted surface and gives up its edge ink.
    std::vector<uint8_t> unlined;
    if (focus) {
        unlined = tree_outside_;
        for (size_t s = 0; s < unlined.size() && s < solid_hidden_.size(); ++s)
            if (solid_hidden_[s]) unlined[s] = 1;
    }
    {
        Trace t("      edge lines");
        lines_.upload(ctx_, emesh_.feature_edge_lines(preview_active_ ? &moving_flags_ : nullptr,
                                                       focus ? &unlined : &solid_hidden_));
        feature_verts_ = emesh_.feature_verts();
    }
    // Edge ink must CONTRAST the fill: white-ish parts get dark technical
    // lines, dark parts get white ones (wireframe on the void stays white).
    // Vertex color now carries the material id, so sample preset albedos.
    {
        double lum = 0.0;
        size_t n = std::min<size_t>(emesh_.tris.size(), 4096);
        for (size_t i = 0; i < n; ++i) {
            const glm::vec3 a = emesh_.material_albedo_srgb(emesh_.tri_material[i]);
            lum += 0.2126 * a.x + 0.7152 * a.y + 0.0722 * a.z;
        }
        light_object_ = n == 0 || (lum / (double)n) > 0.45;
    }
    {
        Trace t("      snap rebuild");
        snap_.rebuild(emesh_, cad_mode_ ? &cad_snap_points_ : nullptr);
    }
    ++geometry_rev_;
    // A shaded open should not pay for acceleration structures that may never
    // be used. RENDERED mode builds them on demand in the frame loop.
    rt_geometry_rev_ = ~0ull;
}

void App::rebuild_grid() {
    // Construction grid on world XY (z = 0), centered on the origin like every
    // CAD plane. The pitch is a real unit, not a function of scene size:
    // 10 mm (1/10 in when the document reads in inches). grid.frag draws the
    // decades above and below it that suit each pixel, out to the horizon.
    grid_step_ = units_ == 1 ? 2.54f : 10.0f;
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
    dialog_purpose_ = 0;
    dialog_thread_ = std::thread([this] {
        // kdialog (KDE) with a zenity fallback; both print the path on stdout.
        const char* cmd =
            system("command -v kdialog > /dev/null 2>&1") == 0
                ? "kdialog --getopenfilename \"$HOME\" "
                  "'3D models (*.step *.stp *.iges *.igs *.stl *.obj *.ply *.off *.glb *.gltf *.fbx *.3dm "
                  "*.dae *.usd *.usda *.usdc *.usdz *.3mf *.carbon-surface)' 2>/dev/null"
                : "zenity --file-selection --title='OPEN' --file-filter='3D models | "
                  "*.step *.stp *.iges *.igs *.stl *.obj *.ply *.off *.glb *.gltf *.fbx *.3dm "
                  "*.dae *.usd *.usda *.usdc *.usdz *.3mf *.carbon-surface' 2>/dev/null";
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
    if (cad_mode_) {
        cad_add_primitive(kind, a, b, c);
        return;
    }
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

namespace {

std::string lower_ext(const std::string& path) {
    const size_t dot = path.find_last_of('.');
    const size_t slash = path.find_last_of('/');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
        return {};
    std::string e = path.substr(dot);
    for (char& c : e) c = (char)std::tolower((unsigned char)c);
    return e;
}

// A document we may write straight back to: an absolute on-disk path with an
// authorable mesh extension. "untitled.stl" (no slash) is a new document.
bool writable_mesh_path(const std::string& path) {
    if (path.find('/') == std::string::npos) return false;
    const std::string e = lower_ext(path);
    return e == ".stl" || e == ".ply";
}

} // namespace

// Write the document to `path` (.ply keeps material colors, everything else
// is binary STL). update_current rebinds the document to the new path (Save);
// exports leave the current file untouched.
bool App::write_mesh_file(const std::string& path, bool update_current) {
    // The exact timeline and its exact exports.
    {
        const std::string e = lower_ext(path);
        if (e == ".carbon") {
            const bool ok = cad_save(path, update_current && path == cad_path_);
            if (ok && quit_after_save_) {
                quit_confirmed_ = true;
                glfwSetWindowShouldClose(window_, GLFW_TRUE);
            }
            quit_after_save_ = false;
            return ok;
        }
        if (cad_mode_ && (e == ".step" || e == ".stp" || e == ".iges" || e == ".igs" || e == ".brep" ||
                          e == ".stl")) {
            std::string err;
            const cad::Model& m = cad_ev_.model;
            const bool ok = e == ".step" || e == ".stp" ? m.export_step(path, {}, &err)
                            : e == ".iges" || e == ".igs" ? m.export_iges(path, {}, &err)
                            : e == ".brep" ? m.export_brep(path, {}, &err)
                                           : m.export_stl(path, {}, 3.0, &err);
            hint_ = ok ? "EXPORTED " + std::filesystem::path(path).filename().string() +
                             (e == ".stl" ? " (FROM EXACT BODIES)" : " (EXACT)")
                       : "EXPORT FAILED: " + err;
            return ok;
        }
    }
    // .aluframe saves records, never meshes (ALUFRAME.md: the parametric
    // store is the document; solids are derived caches).
    if (lower_ext(path) == ".aluframe") {
        if (alu_.empty()) {
            hint_ = "NO FRAME TO SAVE";
            return false;
        }
        const bool ok = alu_save(path);
        if (ok && update_current) {
            current_path_ = path;
            std::string stem = std::filesystem::path(path).stem().string();
            for (char& c : stem) c = (char)std::toupper((unsigned char)c);
            file_name_ = stem;
        }
        if (ok && quit_after_save_) {
            quit_confirmed_ = true;
            glfwSetWindowShouldClose(window_, GLFW_TRUE);
        }
        quit_after_save_ = false;
        return ok;
    }
    // .carbon-part saves the sketch-feature list, never a mesh.
    if (lower_ext(path) == ".carbon-part") {
        const bool ok = part_save(path, update_current && path == part_path_);
        if (ok && update_current) {
            part_path_ = path;
            current_path_ = path;
            std::string stem = std::filesystem::path(path).stem().string();
            for (char& c : stem) c = (char)std::toupper((unsigned char)c);
            file_name_ = stem;
            dirty_ = false;
        }
        if (ok && quit_after_save_) {
            quit_confirmed_ = true;
            glfwSetWindowShouldClose(window_, GLFW_TRUE);
        }
        quit_after_save_ = false;
        return ok;
    }
    if (emesh_.empty()) return false;
    std::string err;
    bool ok = false;
    const auto extension = lower_ext(path);
    if (extension == ".obj" || extension == ".off" || extension == ".glb" || extension == ".3mf") {
        ok = save_exchange(path, emesh_, &err);
    } else if (extension == ".ply") {
        // Render verts carry material ids in color.r — swap in the preset
        // (or imported) albedos so the PLY holds real colors.
        Mesh pm = mesh_;
        for (auto& v : pm.verts) {
            const glm::vec3 a = emesh_.material_albedo_srgb(v.color.r);
            v.color = {(uint8_t)(a.x * 255.0f + 0.5f), (uint8_t)(a.y * 255.0f + 0.5f),
                       (uint8_t)(a.z * 255.0f + 0.5f), 255};
        }
        ok = save_ply(path, pm, &err);
    } else {
        ok = save_stl(path, emesh_, &err);
    }
    if (ok) {
        if (update_current) dirty_ = false; // exports do not replace the document
        if (update_current) {
            current_path_ = path;
            size_t slash = path.find_last_of('/');
            std::string stem = slash == std::string::npos ? path : path.substr(slash + 1);
            size_t dot = stem.find_last_of('.');
            if (dot != std::string::npos) stem = stem.substr(0, dot);
            for (char& c : stem) c = (char)std::toupper((unsigned char)c);
            file_name_ = stem;
        }
    }
    hint_ = ok ? ("SAVED " + path) : ("SAVE FAILED: " + err);
    std::printf("[carbon] %s\n", hint_.c_str());
    if (ok && quit_after_save_) {
        quit_confirmed_ = true;
        glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }
    quit_after_save_ = false;
    return ok;
}

// Native save picker on the shared dialog worker; the chosen path is applied
// by poll_file_dialog according to `purpose` (1 save, 2 export STL, 3 PLY).
void App::save_file_dialog(const std::string& suggest, int purpose) {
    if (transform_active()) {
        hint_ = "FINISH OR CANCEL THE ACTIVE TRANSFORM FIRST";
        return;
    }
    if (dialog_active_.exchange(true)) return; // one picker at a time
    if (dialog_thread_.joinable()) dialog_thread_.join();
    dialog_purpose_ = purpose;
    dialog_thread_ = std::thread([this, suggest] {
        // Single-quote the suggestion for the shell; embedded quotes become
        // the standard '\'' splice.
        std::string q;
        for (char c : suggest)
            if (c == '\'') q += "'\\''";
            else q += c;
        const bool have_kdialog =
            system("command -v kdialog > /dev/null 2>&1") == 0;
        const std::string cmd =
            have_kdialog
                ? "kdialog --getsavefilename '" + q +
                      "' 'Carbon (*.stl *.ply *.obj *.off *.glb *.3mf *.aluframe *.carbon-part)' 2>/dev/null"
                : "zenity --file-selection --save --title='SAVE' --filename='" + q +
                      "' 2>/dev/null";
        std::string path;
        if (FILE* p = popen(cmd.c_str(), "r")) {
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

void App::save_document(bool save_as) {
    // An exact document saves its timeline (.carbon), never a mesh.
    if (cad_mode_ && !transform_active() && !cad_doc_.empty()) {
        if (!save_as && !cad_path_.empty()) {
            cad_save(cad_path_, true);
            if (quit_after_save_) {
                quit_confirmed_ = true;
                glfwSetWindowShouldClose(window_, GLFW_TRUE);
            }
            quit_after_save_ = false;
            return;
        }
        std::string suggest;
        if (!cad_path_.empty()) suggest = cad_path_;
        else if (current_path_.find('/') == std::string::npos) {
            const char* home = std::getenv("HOME");
            suggest = std::string(home ? home : ".") + "/untitled.carbon";
        } else suggest = edited_path(current_path_, ".carbon");
        save_file_dialog(suggest, 1);
        return;
    }
    if (emesh_.empty() || transform_active()) {
        quit_after_save_ = false; // a SAVE & QUIT that cannot save must not
        return;                   // arm a later unrelated save to quit
    }
    // A live frame saves as .aluframe records (write_mesh_file dispatches).
    if (!alu_.empty()) {
        const bool is_alu = lower_ext(current_path_) == ".aluframe";
        if (!save_as && is_alu && current_path_.find('/') != std::string::npos) {
            write_mesh_file(current_path_, true);
            return;
        }
        std::string suggest;
        if (current_path_.find('/') == std::string::npos) {
            const char* home = std::getenv("HOME");
            suggest = std::string(home ? home : ".") + "/" +
                      (is_alu && !current_path_.empty() ? current_path_
                                                        : "untitled.aluframe");
        } else {
            suggest = edited_path(current_path_, ".aluframe");
        }
        save_file_dialog(suggest, 1);
        return;
    }
    // A document made of sketch features saves as its feature list.
    if (part_editable() && part_seed_mesh().empty()) {
        if (!save_as && !part_path_.empty()) {
            write_mesh_file(part_path_, true);
            return;
        }
        std::string suggest;
        if (!part_path_.empty()) suggest = part_path_;
        else if (current_path_.find('/') == std::string::npos) {
            const char* home = std::getenv("HOME");
            suggest = std::string(home ? home : ".") + "/untitled.carbon-part";
        } else suggest = edited_path(current_path_, ".carbon-part");
        save_file_dialog(suggest, 1);
        return;
    }
    if (!save_as && writable_mesh_path(current_path_)) {
        write_mesh_file(current_path_, true); // plain Save on an on-disk mesh
        return;
    }
    // New document, Save As, or a source we must not overwrite (STEP/OBJ/...):
    // pick a destination. Suggest the source-derived edit copy.
    std::string suggest;
    if (current_path_.find('/') == std::string::npos) {
        const char* home = std::getenv("HOME");
        suggest = std::string(home ? home : ".") + "/" +
                  (current_path_.empty() ? "untitled.stl" : current_path_);
    } else if (writable_mesh_path(current_path_)) {
        suggest = current_path_;
    } else {
        suggest = edited_path(current_path_, ".stl");
    }
    save_file_dialog(suggest, 1);
}

void App::export_dialog(bool ply) {
    if (emesh_.empty() || transform_active()) return;
    std::string suggest;
    if (current_path_.find('/') == std::string::npos) {
        const char* home = std::getenv("HOME");
        suggest = std::string(home ? home : ".") + "/untitled" +
                  (ply ? ".ply" : ".stl");
    } else {
        suggest = edited_path(current_path_, ply ? ".ply" : ".stl");
    }
    save_file_dialog(suggest, ply ? 3 : 2);
}

// One-click rendering hand-off. The package is always a new sibling directory
// so an earlier Blender scene or artist edit is never overwritten. Carbon
// writes evaluated triangles plus logical-face/material/instance metadata and
// a generated importer; Blender owns the non-destructive render finishing.
bool App::export_blender_package(const std::string& directory) {
    if (emesh_.empty()) {
        hint_ = "NOTHING TO EXPORT";
        return false;
    }
    if (transform_active()) {
        hint_ = "FINISH OR CANCEL THE ACTIVE TRANSFORM FIRST";
        return false;
    }

    // A Workshop view belongs to the assembly document it was published from.
    const std::string assembly = workshop_bound_ ? workshop_.source_path() : std::string();
    std::filesystem::path source(assembly.empty() ? current_path_ : assembly);
    std::filesystem::path parent;
    if (source.is_absolute()) parent = source.parent_path();
    else if (const char* home = std::getenv("HOME")) parent = home;
    else parent = std::filesystem::current_path();
    std::string stem = source.stem().string();
    if (stem.empty()) stem = "untitled";

    std::filesystem::path package = parent / (stem + "-blender");
    std::error_code path_error;
    if (!directory.empty()) {
        package = directory; // an explicit destination is never renamed or replaced
        if (std::filesystem::symlink_status(package, path_error).type() !=
            std::filesystem::file_type::not_found) {
            hint_ = "BLENDER EXPORT FAILED: THE DIRECTORY EXISTS";
            return false;
        }
        path_error.clear();
    }
    for (uint32_t suffix = 2;
         directory.empty() && std::filesystem::exists(package, path_error) && !path_error; ++suffix)
        package = parent / (stem + "-blender-" + std::to_string(suffix));
    if (path_error) {
        hint_ = "BLENDER EXPORT FAILED: " + path_error.message();
        return false;
    }

    BlenderExportOptions options;
    options.source_path = source.string();
    options.hidden_solids = solid_hidden_;
    auto metadata_index = [&](uint32_t solid) -> int {
        for (size_t i = 0; i < options.entities.size(); ++i)
            if (options.entities[i].solid_id == solid) return (int)i;
        return -1;
    };
    auto put_metadata = [&](BlenderEntityMetadata value) {
        const int at = metadata_index(value.solid_id);
        if (at >= 0) options.entities[(size_t)at] = std::move(value);
        else options.entities.push_back(std::move(value));
    };

    const alu::AluCatalog* catalog = alu_.empty() ? nullptr : alu_catalog();
    for (const auto& [entity_id, solid_id] : alu_solids_) {
        BlenderEntityMetadata meta;
        meta.solid_id = solid_id;
        meta.entity_id = entity_id;
        meta.supplier = catalog ? catalog->vendor : "item Industrietechnik (item24.com)";
        for (const alu::AluRail& rail : alu_.rails) {
            if (rail.id != entity_id) continue;
            meta.kind = "profile";
            meta.catalog_key = rail.profile;
            meta.name = "PROFILE " + rail.profile + " | " +
                        std::to_string((int)std::llround(rail.length_mm)) + " MM";
            if (catalog) {
                if (const alu::AluProfileSpec* spec = catalog->profile(rail.profile)) {
                    meta.name = spec->name + " | " +
                                std::to_string((int)std::llround(rail.length_mm)) + " MM";
                    meta.article_no = spec->article_no;
                    meta.article_verified = spec->verified;
                }
            }
            break;
        }
        for (const alu::AluConnector& connector : alu_.connectors) {
            if (connector.id != entity_id) continue;
            meta.kind = "connector";
            meta.catalog_key = connector.part;
            meta.name = "CONNECTOR " + connector.part;
            if (catalog) {
                if (const alu::AluPartSpec* spec = catalog->part(connector.part)) {
                    meta.name = spec->name;
                    meta.article_no = spec->article_no;
                    meta.article_verified = spec->verified;
                }
            }
            break;
        }
        for (const alu::AluMount& mount : alu_.mounts) {
            if (mount.id != entity_id) continue;
            meta.kind = "mounted-part";
            meta.source_path = mount.source;
            meta.name = std::filesystem::path(mount.source).filename().string();
            if (meta.name.empty()) meta.name = "MOUNT " + std::to_string(mount.id);
            break;
        }
        put_metadata(std::move(meta));
    }
    for (const BlenderEntityMetadata& catalog_meta : catalog_import_meta_) {
        const int at = metadata_index(catalog_meta.solid_id);
        if (at < 0) {
            put_metadata(catalog_meta);
            continue;
        }
        // A catalog part may also be an Aluframe mount. Preserve the mount's
        // assembly entity/kind while enriching it with supplier provenance.
        BlenderEntityMetadata& meta = options.entities[(size_t)at];
        if (!catalog_meta.name.empty()) meta.name = catalog_meta.name;
        if (!catalog_meta.supplier.empty()) meta.supplier = catalog_meta.supplier;
        if (!catalog_meta.catalog_key.empty()) meta.catalog_key = catalog_meta.catalog_key;
        if (!catalog_meta.article_no.empty()) meta.article_no = catalog_meta.article_no;
        if (!catalog_meta.source_path.empty()) meta.source_path = catalog_meta.source_path;
        // A verified Aluframe catalog identity remains verified; an unverified
        // filename candidate cannot promote itself.
        meta.article_verified =
            meta.article_verified || catalog_meta.article_verified;
    }
    // Workshop components keep their names and supplier identity: the Blender
    // outliner reads like the BOM.
    if (workshop_bound_) {
        const rechner::AssemblyDocument& doc = workshop_.document();
        for (uint32_t solid = 0; solid < emesh_.solid_count; ++solid) {
            const rechner::ComponentInstance* instance = doc.instance(workshop_.solid_instance(solid));
            const rechner::ComponentDefinition* definition =
                instance ? doc.definition(instance->definition_key) : nullptr;
            if (!definition) continue;
            BlenderEntityMetadata meta;
            meta.solid_id = solid;
            meta.entity_id = (uint32_t)instance->id;
            meta.name = instance->name.empty() ? definition->name : instance->name;
            meta.kind = rechner::to_string(definition->kind);
            meta.supplier = definition->supplier_part.supplier;
            meta.catalog_key = definition->key;
            meta.article_no = definition->supplier_part.sku;
            meta.source_path = definition->geometry.uri;
            meta.article_verified = definition->supplier_part.verified;
            put_metadata(std::move(meta));
        }
    }
    for (const auto& [solid_id, import_path] : import_src_) {
        if (metadata_index(solid_id) >= 0) continue;
        BlenderEntityMetadata meta;
        meta.solid_id = solid_id;
        meta.kind = "imported-part";
        meta.source_path = import_path;
        meta.name = std::filesystem::path(import_path).filename().string();
        put_metadata(std::move(meta));
    }
    for (uint32_t solid = 0; solid < emesh_.solid_count; ++solid) {
        if (metadata_index(solid) >= 0) continue;
        BlenderEntityMetadata meta;
        meta.solid_id = solid;
        meta.name = "BODY " + std::to_string(solid + 1);
        meta.source_path = current_path_;
        put_metadata(std::move(meta));
    }

    BlenderExportStats stats;
    std::string err;
    if (!photon::save_blender_package(package.string(), emesh_, options, &stats, &err)) {
        hint_ = "BLENDER EXPORT FAILED: " + err;
        std::fprintf(stderr, "[carbon] %s\n", hint_.c_str());
        return false;
    }
    hint_ = "BLENDER PACKAGE READY: " + package.filename().string();
    std::printf("[carbon] %s (%u objects, %u shared meshes)\n",
                package.string().c_str(), stats.instance_count,
                stats.unique_geometry_count);
    return true;
}

std::string App::recovery_path() {
    if (const char* path = std::getenv("CARBON_RECOVERY_PATH"); path && *path)
        return path;
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data)
        return std::string(data) + "/carbon/recovery.6pr";
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.local/share/carbon/recovery.6pr";
}

// 6PREC2: verbatim EditMesh state — positions, tris, materials, object ids,
// logical face ids, and source path. 6PREC3 appends the imported material
// table (an OBJ's MTL) and is written only when there is one. V1 remains
// readable for older recovery slots, though it did not contain exact
// imported face identity.
void App::save_recovery() {
    // An exact document's recovery is its timeline, beside the mesh slot.
    if (cad_mode_ && !cad_doc_.empty()) {
        std::filesystem::create_directories(std::filesystem::path(recovery_path()).parent_path());
        std::string err;
        cad::save_document(recovery_path() + ".carbon", cad_doc_, true, &err);
        return;
    }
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
    // 6PREC3 = 6PREC2 + the imported material table after the path.
    const std::string table = recovery.imported_materials.empty()
                                  ? std::string() : encode_imported_materials(recovery.imported_materials);
    char magic[8] = {'6', 'P', 'R', 'E', 'C', table.empty() ? '2' : '3', 0, 0};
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
    f.write(table.data(), (std::streamsize)table.size());
    last_autosave_ = glfwGetTime();
    std::printf("[carbon] recovery saved (%u verts, %u tris)\n", nv, nt);
}

static std::string legacy_recovery_path() {
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.local/share/6photon/recovery.6pr";
}

bool App::load_recovery() {
    if (transform_active()) {
        hint_ = "FINISH OR CANCEL THE ACTIVE TRANSFORM FIRST";
        return false;
    }
    {
        // A timeline recovery wins over an older mesh dump.
        namespace fs = std::filesystem;
        std::error_code ec;
        const std::string timeline = recovery_path() + ".carbon";
        const bool have_timeline = fs::exists(timeline, ec);
        const bool have_mesh = fs::exists(recovery_path(), ec);
        if (have_timeline && (!have_mesh || fs::last_write_time(timeline, ec) >= fs::last_write_time(recovery_path(), ec))) {
            if (!cad_open(timeline)) return false;
            cad_path_.clear(); // the recovery slot is not the document's file
            current_path_.clear();
            file_name_ = "RECOVERED";
            dirty_ = true;
            return true;
        }
    }
    cad_mode_ = false;
    std::ifstream f(recovery_path(), std::ios::binary);
    const char* explicit_recovery = std::getenv("CARBON_RECOVERY_PATH");
    if (!f && !(explicit_recovery && *explicit_recovery))
        f.open(legacy_recovery_path(), std::ios::binary); // pre-rename slot
    if (!f) { hint_ = "NO RECOVERY FILE"; return false; }
    char magic[8] = {};
    uint32_t nv = 0, nt = 0, sc = 0, np = 0;
    f.read(magic, 8);
    const bool v1 = std::memcmp(magic, "6PREC1", 6) == 0;
    const bool v3 = std::memcmp(magic, "6PREC3", 6) == 0; // v2 + imported materials
    const bool v2 = v3 || std::memcmp(magic, "6PREC2", 6) == 0;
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
    const uint64_t size = std::filesystem::file_size(recovery_path(), size_ec);
    if ((v3 ? size <= expected || size - expected > (1u << 24) : size != expected) || size_ec) {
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
    std::string table(v3 ? size - expected : 0, '\0');
    f.read(table.data(), (std::streamsize)table.size());
    if (!f) { hint_ = "RECOVERY FILE TRUNCATED"; return false; }
    if (v3 && !decode_imported_materials(table.data(), table.size(), &em.imported_materials)) {
        hint_ = "RECOVERY FILE UNREADABLE";
        return false;
    }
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
    sketch_clear();
    part_clear(); // a recovered mesh carries no feature list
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
    if (path.empty()) {
        quit_after_save_ = false; // a canceled SAVE & QUIT stays open
        return;
    }
    const int purpose = dialog_purpose_;
    dialog_purpose_ = 0;
    if (purpose == 0) {
        load_file(path);
        return;
    }
    // Save/export: default the extension when the user typed none.
    const std::string e = lower_ext(path);
    if (e != ".stl" && e != ".ply" && e != ".obj" && e != ".off" && e != ".glb" && e != ".3mf" && e != ".aluframe")
        path += purpose == 3 ? ".ply" : ".stl";
    write_mesh_file(path, purpose == 1);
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
        // The drafting spread, laid out as Rhino does: Top | Perspective over
        // Front | Right for four, Perspective | Top for two. The camera you
        // were flying becomes the perspective tile and stays the active one;
        // the others come up as fitted orthographic faces.
        const Camera flying = camera_;
        const int live = n == 4 ? 1 : 0;
        const ViewPreset four[4] = {ViewPreset::Top, ViewPreset::None, ViewPreset::Front, ViewPreset::Right};
        const ViewPreset two[2] = {ViewPreset::None, ViewPreset::Top};
        for (int i = 0; i < n; ++i) {
            if (i == live) {
                views_[i] = flying;
                continue;
            }
            Camera c = flying;
            c.set_view_preset(n == 4 ? four[i] : two[i]);
            c.set_ortho(true);
            if (!emesh_.empty()) {
                float a = view_rects_[i].z / std::max(view_rects_[i].w, 1.0f);
                c.fit(emesh_.center(), scene_radius_, a);
            }
            c.snap();
            views_[i] = c;
        }
        active_view_ = live;
        camera_ = views_[live];
        refresh_active_vp(ww, wh);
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
    // Tiles split the OPEN viewport — right of the sidebar, under the menu,
    // above the bottom bar — so no view hides behind chrome.
    float x0 = ui_.sidebar_width(), y0 = ui_.menu_height();
    float w = std::max(W - x0, 64.0f), h = std::max(H - y0 - kBottomBar, 64.0f);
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
    cursor_pos(&mx, &my);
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
        Trace t_frame("slow frame", 8.4); // misses 120 Hz
        glfwPollEvents();
        poll_file_dialog();
        poll_step_load();
        poll_drops();
        agent_bridge_.poll([this](const alu::JValue& request) { return agent_request(request); });
        if (workshop_bound_ && workshop_geometry_revision_ != geometry_rev_) {
            workshop_.invalidate_viewport(); workshop_bound_ = false;
            tree_unbind();
            hint_ = "DIRECT EDIT \xC2\xB7 THE VIEW IS NO LONGER THE ASSEMBLY \xC2\xB7 CTRL+Z BRINGS IT BACK";
        }
        rechner::FlattenedAssembly workshop_view;
        if (!transform_active() && !pending_step_.active() && workshop_.take_viewport(&workshop_view)) {
            backup_ = emesh_; push_undo();
            emesh_ = std::move(workshop_view.mesh); alu_ = alu::AluDoc{}; alu_solids_.clear();
            // The published assembly is a new scene; the previous feature list
            // went onto the undo stack with the mesh it described.
            sketch_clear(); part_ = sketch::Part{}; part_states_.clear(); part_seed_.reset();
            part_detached_ = false; part_path_.clear();
            sel_.clear(); solid_hidden_.clear(); solid_locked_.clear(); hover_ = -1;
            current_path_ = "workshop-view.stl"; file_name_ = "WORKSHOP VIEW";
            cad_mode_ = false; // the assembly view is a mesh scene of its own
            scene_radius_ = std::max(emesh_.radius(), 1e-4f); camera_.set_scene_scale(scene_radius_);
            rebuild_render_data(); rebuild_grid(); refit(); dirty_ = true;
            workshop_base_materials_ = emesh_.tri_material;
            workshop_bound_ = true; workshop_geometry_revision_ = geometry_rev_;
            tree_bind();
        }
        if (workshop_bound_) {
            std::vector<glm::vec3> emission;
            if (workshop_.take_light_update(&emission)) {
                auto materials = workshop_base_materials_;
                for (size_t t=0; t<emesh_.tris.size() && t<materials.size(); ++t) {
                    uint32_t solid = emesh_.tri_solid[t];
                    if (solid < emission.size() && glm::length(emission[solid]) > 0) {
                        auto rgb = emission[solid];
                        materials[t] = rgb.r > rgb.b * 1.25f ? 8 : rgb.b > rgb.r * 2.0f ? 10 : 9;
                    }
                }
                if (materials != emesh_.tri_material) { emesh_.tri_material = std::move(materials); rebuild_render_data(); }
                workshop_geometry_revision_ = geometry_rev_;
            }
        }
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
        {
            Trace t("  update_editor", 4.0);
            update_editor(fbw, fbh);
        }

        if (display_ == DisplayMode::PathTraced && rt_ok_ && !mesh_.empty() &&
            !preview_active_ && rt_geometry_rev_ != geometry_rev_) {
            rt_.upload(ctx_, mesh_);
            rt_geometry_rev_ = geometry_rev_;
        }

        FrameContext frame;
        if (!ctx_.begin_frame(frame)) continue;

        Trace t_ui("  ui+render", 4.0);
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
            const bool stats_changed = ui_stats_revision_ != geometry_rev_;
            if (stats_changed) {
                ui_solid_cache_.clear();
            // Build object-tree statistics in one pass.  The previous nested
            // loop rescanned every face for every solid on every frame, which
            // made the sidebar O(solids * faces) for large imported assemblies.
            std::vector<uint32_t> solid_tri_counts(emesh_.solid_count, 0);
            std::vector<int> solid_materials(emesh_.solid_count, -1);
            for (const auto& f : emesh_.faces) {
                if (f.solid < solid_tri_counts.size())
                    solid_tri_counts[f.solid] += (uint32_t)f.tris.size();
                if (f.solid < solid_materials.size() && !f.tris.empty()) {
                    const uint32_t t = f.tris.front(); // logical faces have uniform materials
                    const int mat = t < emesh_.tri_material.size() ? emesh_.tri_material[t] : 0;
                    int& current = solid_materials[f.solid];
                    if (current == -1) current = mat;
                    else if (current != mat) current = -2;
                }
            }
            for (uint32_t si = 0; si < emesh_.solid_count; ++si) {
                SolidRow row;
                const uint32_t tris = solid_tri_counts[si];
                if (tris == 0) continue; // stable ids: deleted objects leave gaps
                char lbl[32];
                std::snprintf(lbl, sizeof(lbl), "OBJECT %u", si + 1);
                row.id = si;
                row.label = lbl;
                row.material = solid_materials[si];
                if (row.material >= kMaterialCount) row.material_name = emesh_.material_name((uint8_t)row.material);
                const uint32_t entity = alu_of_solid(si);
                if (const auto* rail = alu_.rail(entity)) {
                    row.label = rail->name.empty() ? "RAIL " + std::to_string(rail->id) : rail->name;
                    row.group = rail->group.empty() ? "FRAME/RAILS" : rail->group;
                    if (const auto* catalog = alu_catalog()) {
                        row.details = alu::rail_sourcing_text(*rail, *catalog);
                        // One readable line up top; the sourcing record stays
                        // behind a disclosure in the details panel.
                        const alu::AluProfileSpec* spec = catalog->profile(rail->profile);
                        std::string profile = spec ? spec->name : rail->profile;
                        if (profile.rfind("PROFILE ", 0) == 0 || profile.rfind("Profile ", 0) == 0)
                            profile.erase(0, 8);
                        char len[48];
                        std::snprintf(len, sizeof len, " \xC2\xB7 %.1f MM", rail->length_mm);
                        row.source = profile + len;
                    }
                    row.function = rail->function;
                    row.taggable = true;
                    if (!rail->function.empty()) {
                        std::string tag = rail->function;
                        for (char& ch : tag) ch = (char)std::toupper((unsigned char)ch);
                        row.source += " \xC2\xB7 " + tag;
                    }
                }
                for (const auto& c : alu_.connectors) if (c.id == entity) {
                    const alu::AluPartSpec* part = alu_cat_state_ == 1 ? alu_cat_.part(c.part) : nullptr;
                    row.label = part ? part->name : "CONNECTOR " + std::to_string(c.id);
                    row.group = "FRAME/CONNECTORS";
                    row.source = c.joint_rail_b ? "JOINT OF RAIL " + std::to_string(c.joint_rail_a) +
                                                      " AND RAIL " + std::to_string(c.joint_rail_b)
                                                : std::string(c.joint_end_a ? "END" : "START") +
                                                      " OF RAIL " + std::to_string(c.joint_rail_a);
                    row.function = c.function;
                    row.taggable = true;
                    break;
                }
                for (const auto& p : alu_.parts) if (p.id == entity) {
                    row.label = p.name; row.group = p.group; row.source = p.source;
                    // Multi-solid imports keep individual body selection.
                    size_t n = 0, ix = 0;
                    for (const auto& [id, s] : alu_solids_) if (id == entity) { ++n; if (s <= si) ++ix; }
                    if (n > 1) row.label += " / " + std::to_string(ix);
                    break;
                }
                row.tris = tris;
                row.visible = si >= solid_hidden_.size() || !solid_hidden_[si];
                row.locked = si < solid_locked_.size() && solid_locked_[si];
                ui_solid_cache_.push_back(std::move(row));
            }
                ui_stats_revision_ = geometry_rev_;
            }
            sb.solids = ui_solid_cache_;
            for (auto& row : sb.solids) {
                row.visible = row.id >= solid_hidden_.size() || !solid_hidden_[row.id];
                row.locked = row.id < solid_locked_.size() && solid_locked_[row.id];
            }
            if (sel_kind_ == EditMode::Object) sb.selected_solids = &sel_;
            sb.selection_epoch = selection_epoch_;
            sb.edit_mode = &edit_mode_;
            sb.display = &display_;
            sb.gizmo_space = &gizmo_space_;
            sb.face_selected = sel_kind_ == EditMode::Face && !sel_.empty();
            sb.sketch_construction = &sketch_construction_;
            sb.sketch_open = sketch_active_;
            sb.sketch_picking = cmd_ == Cmd::SkPlane;
            sb.sketch_plane_active =
                sketch_active_ && sk_plane_.kind == sketch::PlaneKind::Origin ? sk_plane_.axis : -1;
            uint64_t inspection_hash = uint64_t(sel_kind_);
            for (auto id : sel_) inspection_hash = (inspection_hash ^ id) * 1099511628211ull;
            if (inspection_revision_ != geometry_rev_ || inspection_selection_ != inspection_hash) {
                inspection_ = inspect_selection(emesh_, int(sel_kind_), sel_);
                inspection_revision_ = geometry_rev_; inspection_selection_ = inspection_hash;
            }
            sb.inspection = &inspection_;
            if (workshop_bound_) sb.component_inspector = [this](uint32_t solid) { workshop_.draw_instance_inspector(solid); };
            if (workshop_bound_ && !tree_sel_.empty()) {
                // The selection is a component, not a pile of bodies.
                const rechner::AssemblyDocument& doc = workshop_.document();
                sb.selection_title = tree_sel_.size() == 1
                                         ? rechner::tree_label(doc, tree_sel_[0])
                                         : std::to_string(tree_sel_.size()) + " COMPONENTS";
                size_t parts = 0;
                for (const rechner::Id id : tree_sel_) parts += rechner::tree_subtree(doc, id).size();
                sb.selection_note = parts > tree_sel_.size()
                                        ? std::to_string(parts - tree_sel_.size()) + " PARTS CARRIED"
                                        : std::string();
            }
            if (cad_mode_ && !workshop_bound_) {
                // An exact document: the browser (parameters, bodies, sketches,
                // the exact tools) replaces the flat object list.
                sb.tree_panel = [this] { draw_cad_browser(); };
                sb.tree_rows = 6 + (int)cad_ev_.model.bodies().size() + (int)cad_doc_.params.size() +
                               (int)std::count_if(cad_doc_.features.begin(), cad_doc_.features.end(),
                                                  [](const cad::Feature& f) {
                                                      return std::holds_alternative<cad::SketchF>(f.data) ||
                                                             std::holds_alternative<cad::CurveF>(f.data);
                                                  });
            }
            if (workshop_bound_) {
                sb.tree_panel = [this] { draw_tree_panel(); };
                sb.tree_rows = (int)rechner::tree_rows(workshop_.document(), tree_view_).size() + 1;
            }
            sb.snap_on = &snap_on_;
            sb.gumball_on = &show_gumball_;
            sb.hdri = &hdri_;
            sb.env_rot_deg = &env_rot_deg_;
            sb.env_gain = &env_gain_;
            sb.env_sat = &env_sat_;
            sb.env_ambient = &env_ambient_;
            sb.env_backdrop = &env_backdrop_;
            sb.env_ground_scale = &env_ground_scale_;
            sb.env_ground = &env_ground_;
            sb.render_denoise = &render_denoise_;
            sb.environment_open = &environment_open_;
            sb.shortcuts = &shortcuts_;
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
            sb.has_recovery = std::filesystem::exists(recovery_path()) ||
                              std::filesystem::exists(legacy_recovery_path());
            sb.item_catalog_available = item_catalog_.is_open();
            sb.item_catalog_status = item_catalog_status_;
            sb.item_query = item_query_.data();
            sb.item_query_capacity = item_query_.size();
            sb.item_categories = item_browser_.categories();
            sb.item_category = &item_category_;
            sb.item_ready_only = &item_ready_only_;
            sb.item_selected = item_browser_.selected_definition_id();
            sb.item_page = item_browser_.page_number();
            sb.item_can_previous = item_browser_.can_previous();
            sb.item_can_next = item_browser_.can_next();
            sb.item_rows.reserve(item_browser_.rows().size());
            for (const item24::CatalogItem& item : item_browser_.rows()) {
                ComponentRow row;
                row.definition_id = item.definition_id;
                row.part_number = item.part_number;
                row.name = item.name;
                row.category = item.category;
                row.asset_count = (int)std::min<std::int64_t>(
                    item.asset_count, std::numeric_limits<int>::max());
                row.ready_asset_count = (int)std::min<std::int64_t>(
                    item.importable_asset_count, std::numeric_limits<int>::max());
                row.ambiguous = item.ambiguous;
                sb.item_rows.push_back(std::move(row));
            }
            if (stats_changed && alu_.empty()) {
                ui_bom_summary_.clear(); ui_bom_detail_.clear();
                if (workshop_bound_) {
                    // "6 x", "291.7 mm": a count or a length as a person writes it.
                    const auto plain = [](double value) {
                        char text[32];
                        std::snprintf(text, sizeof text, "%.6g", value);
                        return std::string(text);
                    };
                    for (const auto& item : workshop_.report().bom.lines) {
                        ui_bom_detail_ += plain(item.piece_quantity) + " x " + item.description;
                        if (!item.supplier.empty()) ui_bom_detail_ += " | " + item.supplier;
                        if (!item.sku.empty()) ui_bom_detail_ += " " + item.sku;
                        if (item.cut_length_mm > 0) ui_bom_detail_ += " | cut " + plain(item.cut_length_mm) + " mm";
                        if (!item.price_known) ui_bom_detail_ += " | QUOTE REQUIRED";
                        if (!item.product_url.empty()) ui_bom_detail_ += " | " + item.product_url;
                        if (!item.verified) ui_bom_detail_ += " | VERIFY SOURCE";
                        ui_bom_detail_ += "\n";
                    }
                }
            }
            // FRAME section: live record counts + one-line BOM totals.
            if (const alu::AluCatalog* cat = alu_catalog()) {
                sb.alu_available = true;
                {
                    const char* kinds[4] = {"angle-set", "cube", "cap", "foot"};
                    for (int i = 0; i < 4; ++i) sb.connector_kinds[i] = connector_part(kinds[i]) != nullptr;
                }
                const alu::AluProfileSpec* ap = cat->profile(alu_.active_profile);
                sb.alu_profile = ap ? ap->name : alu_.active_profile;
                sb.alu_rails = (int)alu_.rails.size();
                sb.alu_brackets = (int)alu_.connectors.size();
                sb.alu_mounts = (int)alu_.mounts.size();
                sb.alu_parts = (int)alu_.parts.size();
                if (stats_changed) ui_alu_open_joints_ = alu_open_joints().size();
                sb.alu_open_joints = (int)ui_alu_open_joints_;
                if (stats_changed && !alu_.empty()) {
                    const alu::Bom bom = alu::make_bom(alu_, *cat);
                    double cut_m = 0.0;
                    for (const alu::BomLine& l : bom.lines)
                        cut_m += l.cut_mm * l.qty / 1000.0;
                    char line[96];
                    if (bom.total_eur > 0.0)
                        std::snprintf(line, sizeof line,
                                      "BOM: %zu LINES \xC2\xB7 %.1f M CUT \xC2\xB7 %.0f EUR%s",
                                      bom.lines.size(), cut_m, bom.total_eur,
                                      bom.unverified ? "*" : "");
                    else
                        std::snprintf(line, sizeof line,
                                      "BOM: %zu LINES \xC2\xB7 %.1f M CUT%s",
                                      bom.lines.size(), cut_m,
                                      bom.unverified ? " \xC2\xB7 VERIFY*" : "");
                    ui_bom_summary_ = line;
                    ui_bom_detail_.clear();
                    for (const auto& item : bom.lines) {
                        ui_bom_detail_ += std::to_string(item.qty) + " x " + item.desc;
                        if (!item.article_no.empty()) ui_bom_detail_ += " | item " + item.article_no;
                        if (item.cut_mm > 0) ui_bom_detail_ += " | cut " + std::to_string(item.cut_mm) + " mm";
                        ui_bom_detail_ += item.verified ? "" : " | VERIFY SOURCE";
                        ui_bom_detail_ += "\n";
                    }
                }
            }
            sb.alu_bom_line = ui_bom_summary_;
            if ((sketch_active_ && cmd_ != Cmd::SkPlane) || !part_.empty())
                sb.sketch_panel = [this] { draw_part_panel(); };
            sb.tool_panel = [this] { draw_tool_palette(); };
            sb.target = [this](const std::string& name) { ui_target(name); };
            if (cad_mode_ && cad_edit_feature_ && !sketch_active_)
                sb.feature_panel = [this] { draw_cad_editor(); };
            else if (workshop_bound_)
                sb.feature_panel = [this] { draw_tree_strip(); };
            ui_.set_bottom_bar(kBottomBar);
            sb.alu_frame_active = !alu_.empty() || is_frame_cmd(cmd_);
            if (cad_mode_ && !cad_doc_.empty()) sb.alu_available = false; // rails need a frame document
            if (cad_mode_ && !workshop_bound_) {
                sb.tree_title.clear(); // the document name heads the browser
                // The selection reads as exact bodies, not triangles.
                const std::vector<cad::BodyKey> keys = cad_selected_bodies();
                if (sel_kind_ == EditMode::Object && !keys.empty()) {
                    double vol = 0.0;
                    uint32_t faces = 0;
                    std::string name;
                    for (const cad::BodyInfo& b : cad_ev_.model.bodies())
                        if (std::find(keys.begin(), keys.end(), b.key) != keys.end()) {
                            vol += b.volume;
                            faces += b.faces;
                            name = b.name;
                        }
                    const double u = unit_scale();
                    sb.selection_title = keys.size() == 1 ? name : std::to_string(keys.size()) + " BODIES";
                    char note[96];
                    std::snprintf(note, sizeof note, "EXACT \xC2\xB7 %u FACES \xC2\xB7 %.2f %s3", faces,
                                  vol / (u * u * u), unit_label());
                    sb.selection_note = note;
                }
            }
            sb.exit_prompt = exit_prompt_;
            exit_prompt_ = false; // one-shot: the popup owns itself after open
            ui_.main_menu(sb, &show_ui_);
            ui_targets_.clear(); // this frame's click targets: tree rows, chips, panel cells
            ui_.sidebar(sb, &show_ui_, &sidebar_w_px_);
            ui_.viewport_overlays(sb);
            ui_.environment_drawer(sb);
            draw_sketch_chips(); // the extrude modes while extruding
            draw_tree_overlay(); // where you are in the assembly, and how the selected part is held
            draw_cad_ui();       // the command line, and in an exact document the timeline
            draw_context_menu(); // right click: what fits the selection
            draw_icon_sheet();   // CARBON_ICON_SHEET=1 only
            if (sb.sketch_plane >= 0 && !transform_active()) sketch_set_plane(sb.sketch_plane);
            if (sb.set_function >= 0)
                set_frame_function(sb.set_function_solid,
                                   sb.set_function == 0 ? "" : alu::kFunctions[sb.set_function - 1]);
            ui_.shortcuts_page(shortcuts_);
            workshop_.draw(&alu_, alu_catalog());
            drawing_export_.draw(emesh_, &solid_hidden_, current_path_, ui_bom_detail_);
            draw_nurbs_editor();
            if (sb.clicked_item >= 0 &&
                sb.clicked_item < (int)item_browser_.rows().size())
                item_browser_.select(
                    item_browser_.rows()[(size_t)sb.clicked_item].definition_id);
            if (!sb.item_dropped_definition.empty())
                item_browser_.select(sb.item_dropped_definition);
            if (sb.item_filters_changed) apply_item_catalog_filters();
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
                dirty_ = true;
            }
            if (!transform_active() && !sb.toggled_group.empty()) {
                auto member = [&](const SolidRow& r) {
                    return r.group == sb.toggled_group || r.group.starts_with(sb.toggled_group + "/");
                };
                bool any_visible = false;
                for (const auto& row : sb.solids) if (member(row) && row.visible) any_visible = true;
                for (const auto& row : sb.solids) if (member(row) && row.id < solid_hidden_.size()) {
                    solid_hidden_[row.id] = any_visible;
                    if (any_visible) deselect_solid(row.id);
                }
                dirty_ = true;
                rebuild_render_data();
            }
            if (!transform_active() && sb.toggled_locked >= 0 &&
                sb.toggled_locked < (int)solid_locked_.size()) {
                solid_locked_[sb.toggled_locked] ^= 1;
                gum_basis_revision_ = ~0ull;
                if (solid_locked_[sb.toggled_locked])
                    deselect_solid((uint32_t)sb.toggled_locked);
            }
            switch (sb.action) {
                case SidebarAction::DrawingExport: drawing_export_.visible = true; break;
                case SidebarAction::Nurbs: nurbs_open_ = true; break;
                case SidebarAction::Shortcuts: ui_.toggle_shortcuts(); break;
                case SidebarAction::Workshop: workshop_.visible = !workshop_.visible; break;
                case SidebarAction::Move: start_command(Cmd::Move); break;
                case SidebarAction::Copy: start_command(Cmd::Copy); break;
                case SidebarAction::Rotate: start_command(Cmd::Rotate); break;
                case SidebarAction::Rotate3D: start_command(Cmd::Rotate3D); break;
                case SidebarAction::Scale: start_command(Cmd::Scale); break;
                case SidebarAction::Scale1D: start_command(Cmd::Scale1D); break;
                case SidebarAction::PushPull: start_command(Cmd::PushPull); break;
                case SidebarAction::Chamfer: start_command(Cmd::Chamfer); break;
                case SidebarAction::Hole: start_command(Cmd::Hole); break;
                case SidebarAction::Inset: start_command(Cmd::Inset); break;
                case SidebarAction::BoolUnion: start_command(Cmd::Union); break;
                case SidebarAction::BoolSubtract: start_command(Cmd::Subtract); break;
                case SidebarAction::BoolIntersect: start_command(Cmd::Intersect); break;
                case SidebarAction::Mirror: start_command(Cmd::Mirror); break;
                case SidebarAction::Split: start_command(Cmd::Split); break;
                case SidebarAction::LinPattern: start_command(Cmd::LinPattern); break;
                case SidebarAction::CircPattern: start_command(Cmd::CircPattern); break;
                case SidebarAction::SkPlane: start_command(Cmd::SkPlane); break;
                case SidebarAction::SkLine: start_command(Cmd::SkLine); break;
                case SidebarAction::SkRect: start_command(Cmd::SkRect); break;
                case SidebarAction::SkCircle: start_command(Cmd::SkCircle); break;
                case SidebarAction::SkSlot: start_command(Cmd::SkSlot); break;
                case SidebarAction::SkArc: start_command(Cmd::SkArc); break;
                case SidebarAction::SkOffset: start_command(Cmd::SkOffset); break;
                case SidebarAction::SkTrim: start_command(Cmd::SkTrim); break;
                case SidebarAction::Extrude: start_command(Cmd::Extrude); break;
                case SidebarAction::NewExact: run_command("new"); break;
                case SidebarAction::ExportStep: run_command("exportstep"); break;
                case SidebarAction::ExportIges: run_command("exportiges"); break;
                case SidebarAction::FrRail: start_command(Cmd::FrRail); break;
                case SidebarAction::FrBracket: start_command(Cmd::FrBracket); break;
                case SidebarAction::FrMount: start_command(Cmd::FrMount); break;
                case SidebarAction::FrConnect: start_connector(sb.connector_kind); break;
                case SidebarAction::FrGap:
                    if (is_frame_cmd(cmd_) && cmd_stage_ == 0) cancel_command(false);
                    start_command(Cmd::FrGap);
                    break;
                case SidebarAction::FrExportBom: alu_export_bom(); break;
                case SidebarAction::FrCycleProfile:
                    if (alu_cat_state_ == 1 && !alu_cat_.profiles.empty()) {
                        size_t at = 0;
                        for (size_t i = 0; i < alu_cat_.profiles.size(); ++i)
                            if (alu_cat_.profiles[i].key == alu_.active_profile) at = i;
                        alu_.active_profile =
                            alu_cat_.profiles[(at + 1) % alu_cat_.profiles.size()].key;
                    }
                    break;
                case SidebarAction::ItemRefresh:
                    init_item_catalog();
                    break;
                case SidebarAction::ItemPrevious: {
                    std::string err;
                    if (!item_browser_.previous_page(&err) && !err.empty())
                        item_catalog_status_ = "ITEM QUERY FAILED · " + err;
                    break;
                }
                case SidebarAction::ItemNext: {
                    std::string err;
                    if (!item_browser_.next_page(&err) && !err.empty())
                        item_catalog_status_ = "ITEM QUERY FAILED · " + err;
                    break;
                }
                case SidebarAction::ItemInsert:
                    insert_selected_item();
                    break;
                case SidebarAction::ItemDrop:
                    insert_selected_item(true);
                    break;
                case SidebarAction::Delete: delete_selection(); break;
                case SidebarAction::Undo: undo(); break;
                case SidebarAction::Redo: redo(); break;
                case SidebarAction::Frame: refit_selection(); break;
                case SidebarAction::Open: open_file_dialog(); break;
                case SidebarAction::Save: save_document(false); break;
                case SidebarAction::SaveAs: save_document(true); break;
                case SidebarAction::ExportStl: export_dialog(false); break;
                case SidebarAction::ExportStlQuit:
                    // SAVE & QUIT: leaves once the write lands (immediately
                    // for an on-disk mesh, after the picker otherwise).
                    quit_after_save_ = true;
                    save_document(false);
                    break;
                case SidebarAction::ExportPly: export_dialog(true); break;
                case SidebarAction::ExportObj: save_file_dialog(edited_path(current_path_, ".obj"), 2); break;
                case SidebarAction::ExportOff: save_file_dialog(edited_path(current_path_, ".off"), 2); break;
                case SidebarAction::ExportGlb: save_file_dialog(edited_path(current_path_, ".glb"), 2); break;
                case SidebarAction::Export3mf: save_file_dialog(edited_path(current_path_, ".3mf"), 2); break;
                case SidebarAction::ExportBlender: export_blender_package(); break;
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
                ++selection_epoch_;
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
            // Material drag-and-drop: while a swatch is dragged the ui reports
            // it every frame; the frame it stops (mouse released) we paint the
            // face/object under the cursor — if the drop landed in the viewport.
            if (sb.drag_material >= 0) {
                mat_drag_ = sb.drag_material;
            } else if (mat_drag_ >= 0) {
                const int m = mat_drag_;
                mat_drag_ = -1;
                double mx = 0, my = 0;
                cursor_pos(&mx, &my);
                if (mx > ui_.sidebar_width() && my > ui_.menu_height() &&
                    !transform_active() && !emesh_.empty()) {
                    const int face = pick(EditMode::Face);
                    if (face >= 0 && (uint32_t)face < emesh_.faces.size()) {
                        // A material on a whole body a sketch feature made is
                        // stored on that feature and does not detach the list.
                        const std::vector<uint32_t> body = {emesh_.faces[face].solid};
                        const bool owned = edit_mode_ != EditMode::Face && part_owns(body);
                        backup_ = emesh_;
                        part_publishing_ = owned;
                        push_undo();
                        part_publishing_ = false;
                        if (owned) part_note_material(body, (uint8_t)m);
                        if (edit_mode_ == EditMode::Face)
                            emesh_.set_material_faces({(uint32_t)face}, (uint8_t)m);
                        else
                            emesh_.set_material_solids({emesh_.faces[face].solid},
                                                       (uint8_t)m);
                        rebuild_render_data();
                        hint_ = std::string("MATERIAL ") + kMaterials[m].name +
                                (edit_mode_ == EditMode::Face ? " \xe2\x86\x92 FACE"
                                                              : " \xe2\x86\x92 OBJECT");
                    }
                }
            }
            if (sb.clicked_material >= 0 && !transform_active() && !emesh_.empty()) {
                uint8_t m = (uint8_t)sb.clicked_material;
                std::vector<uint32_t> whole; // bodies painted whole
                if (sel_kind_ == EditMode::Object && !sel_.empty()) whole = sel_;
                else if (!(sel_kind_ == EditMode::Face && !sel_.empty())) {
                    std::vector<uint8_t> live(emesh_.solid_count, 0);
                    for (uint32_t s : emesh_.tri_solid)
                        if (s < live.size()) live[s] = 1;
                    for (uint32_t si = 0; si < emesh_.solid_count; ++si)
                        if (live[si]) whole.push_back(si);
                }
                const bool owned = part_owns(whole);
                backup_ = emesh_;
                part_publishing_ = owned;
                push_undo();
                part_publishing_ = false;
                if (owned) part_note_material(whole, m);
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
            float cube_left = ui_.sidebar_width(), cube_bottom = -1.0f;
            if (view_count_ > 1) {
                // Solid seams between the tiles, the focused tile a step
                // brighter, and each tile's view named in its corner.
                ImDrawList* fg = ImGui::GetBackgroundDrawList();
                for (int v = 0; v < view_count_; ++v) {
                    const glm::vec4& r = view_rects_[v];
                    fg->AddRect(ImVec2(r.x, r.y), ImVec2(r.x + r.z, r.y + r.w), theme::u32(theme::BG_PANEL), 0.0f, 0,
                                2.0f);
                    const Camera& cam = v == active_view_ ? camera_ : views_[v];
                    const glm::vec3 back = glm::vec3(glm::inverse(cam.view())[2]);
                    const char* name = "Perspective";
                    if (cam.ortho()) {
                        name = "Ortho";
                        const glm::vec3 a = glm::abs(back);
                        if (a.z > 0.999f) name = back.z > 0 ? "Top" : "Bottom";
                        else if (a.y > 0.999f) name = back.y < 0 ? "Front" : "Back";
                        else if (a.x > 0.999f) name = back.x > 0 ? "Right" : "Left";
                    }
                    ImDrawList* lbl = ImGui::GetForegroundDrawList();
                    lbl->AddText(ImVec2(r.x + 10.0f, r.y + 8.0f),
                                 theme::u32(v == active_view_ ? theme::INK : theme::MUTE), name);
                }
                const glm::vec4& ar = view_rects_[active_view_];
                ImGui::GetForegroundDrawList()->AddRect(ImVec2(ar.x + 1, ar.y + 1),
                                                        ImVec2(ar.x + ar.z - 1, ar.y + ar.w - 1),
                                                        theme::u32(theme::BG_HOVER), 0.0f, 0, 1.0f);
                cube_left = ar.x;
                cube_bottom = ar.y + ar.w;
            }
            int clicked = ui_.view_cube(az, el, camera_.settling(), camera_.ortho(),
                                        show_ui_ ? cube_left : 0.0f, cube_bottom);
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
            // AMBIENT is a flat lift in the shaded view. mesh.frag divides the
            // HDRI's own level out of its fill, so the raw knob means the same
            // lift under every environment (scaling it by the HDRI's brightness
            // flooded bright studios with a uniform grey that ate the form).
            env.knobs = glm::vec4(env_sat_, env_ambient_, 0.0f, 0.0f);
            for (int i = 0; i < kMaterialCount; ++i) {
                env.mat_albedo[i] = glm::vec4(material_albedo_linear(i), 0.0f);
                env.mat_mr[i] = glm::vec4(kMaterials[i].metallic, kMaterials[i].roughness,
                                          kMaterials[i].imperfection, kMaterials[i].emission);
            }
            mesh_renderer_.update_env(frame.cmd, env);
        }

        glm::mat4 vp = last_vp_;

        // Ink for lines: linear so it tonemaps back to the OP-1 off-white.
        const glm::vec3 ink_lin{srgb_to_linear(INK.r), srgb_to_linear(INK.g),
                                srgb_to_linear(INK.b)};
        const bool have_mesh = mesh_renderer_.ready() && !emesh_.empty();
        MeshPush push{};
        push.mvp = vp;
        {
            // The key rides with the camera, from over the viewer's left
            // shoulder: whatever you look at has a lit side, a turned side and
            // a shaded side, so faces separate at every angle.
            const glm::mat4 cam = glm::inverse(camera_.view());
            const glm::vec3 right(cam[0]), up(cam[1]), back(cam[2]);
            const glm::vec3 key = glm::normalize(-0.42f * right + 0.58f * up + 0.70f * back +
                                                 glm::vec3(0.0f, 0.0f, 0.25f));
            push.light_dir = glm::vec4(key, 0.0f);
        }
        push.params = glm::vec4(0.22f, 1.0f, 1e9f, 1.0f);
        push.eye_mode = glm::vec4(camera_.position(), 0.0f);
        push.preview = preview_;

        // RENDERED mode: hardware path trace + progressive accumulation. Any
        // change (view, geometry, env, size, edit preview) restarts the sum.
        const bool pt_active = (display_ == DisplayMode::PathTraced) && rt_ok_ &&
                               rt_.ready() && have_mesh && !preview_active_;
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
                         prev_env_backdrop_ != env_backdrop_ ||
                         prev_env_gscale_ != env_ground_scale_ ||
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
            prev_env_backdrop_ = env_backdrop_;
            prev_env_gscale_ = env_ground_scale_;
            prev_env_ground_ = env_ground_;
            prev_env_ground_z_scale_ = env_ground_z_scale_;
            prev_env_ground_z_offset_ = env_ground_z_offset_;
            prev_pt_w_ = (uint32_t)fbw;
            prev_pt_h_ = (uint32_t)fbh;
            accum_count_ = reset ? 1 : accum_count_ + 1;

            RtPush rp{};
            rp.inv_viewproj = glm::inverse(vp);
            // A discarded moving-view batch needs only one sample. Once the
            // camera holds still, spend four samples on each converging batch.
            rp.cam_pos = glm::vec4(camera_.position(), reset ? 1.0f : 4.0f);
            float amb_rt = env_ambient_;
            {
                float dcl = glm::dot(he ? he->sh[0] : glm::vec3(1.0f),
                                     glm::vec3(0.2126f, 0.7152f, 0.0722f)) * 0.282095f;
                amb_rt *= glm::clamp(dcl * 3.0f, 0.15f, 8.0f);
            }
            rp.light_dir = glm::vec4(glm::radians(env_rot_deg_), env_sat_, amb_rt,
                                     env_ground_scale_);
            rp.params = glm::vec4((float)(frame_no_ % 100000), he ? env_gain_ : 0.0f,
                                  env_backdrop_, scene_radius_); // z: backdrop gain
            glm::vec3 sc = emesh_.center();
            const float floor_z = emesh_.bmin.z + env_ground_z_offset_ * scene_radius_;
            rp.ground = glm::vec4(sc.x, sc.y, floor_z,
                                  env_ground_ ? env_ground_z_scale_ : 0.0f);
            rt_.render(ctx_, frame, rp, he ? he->view : VK_NULL_HANDLE, hdri_.sampler(),
                       mesh_renderer_.imperfection_view(), mesh_renderer_.imperfection_sampler());
            accum_.run(ctx_, frame, accum_count_, reset,
                       rt_.guide_view(frame.frame_index), render_denoise_);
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
                    if (tree_focus_) {
                        // One component is active: it is drawn solid, the
                        // rest of the assembly as a faint ghost around it.
                        MeshPush solid = push_v;
                        solid.eye_mode.w = 2.0f;
                        mesh_renderer_.draw(frame.cmd, solid, MeshRenderer::Pipe::Lit);
                        MeshPush ghost = push_v;
                        ghost.eye_mode.w = 3.0f;
                        ghost.params.w = 0.10f;
                        mesh_renderer_.draw(frame.cmd, ghost, MeshRenderer::Pipe::Ghost);
                    } else {
                        mesh_renderer_.draw(frame.cmd, push_v, MeshRenderer::Pipe::Lit);
                    }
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
            // 0.45: shaded faces are darker since the HDRI's level is divided
            // out of the fill, so the old 0.7 bounce dominated them.
            sp.gi = (display_ == DisplayMode::Shaded) ? 0.45f : 0.0f;
            ssao_.run(ctx_, frame, camera_.proj(aspect), sp);
        }

        // Pass 2: line overlays (and later: gizmos, snap glyphs).
        ctx_.begin_hdr_rendering_load(frame);
        for (int v = 0; v < view_count_; ++v) {
        ctx_.set_region(frame, view_fb[v].x, view_fb[v].y, view_fb[v].z, view_fb[v].w, true);
        if (show_grid_ && !pt_active && grid_.ready()) {
            rebuild_grid(); // pitch follows the document units; trivially cheap
            GridPush gp{};
            glm::mat4 grid_plane(1.0f);
            if (sketch_active_ && view_count_ == 1) {
                grid_plane[0] = glm::vec4(sketch_frame_.x, 0.0f);
                grid_plane[1] = glm::vec4(sketch_frame_.y, 0.0f);
                grid_plane[2] = glm::vec4(sketch_frame_.z, 0.0f);
                grid_plane[3] = glm::vec4(sketch_frame_.origin, 1.0f);
            } else if (views_[v].ortho()) {
                const glm::vec3 back = glm::abs(glm::vec3(glm::inverse(views_[v].view())[2]));
                if (back.x > back.y && back.x > back.z) { // side: YZ
                    grid_plane[0] = {0, 1, 0, 0};
                    grid_plane[1] = {0, 0, 1, 0};
                    grid_plane[2] = {1, 0, 0, 0};
                } else if (back.y > back.z) { // front: XZ
                    grid_plane[1] = {0, 0, 1, 0};
                    grid_plane[2] = {0, -1, 0, 0};
                }
            }
            // Inverted in double: the near plane is 1/1000 of the distance.
            gp.inv_mvp = glm::mat4(glm::inverse(glm::dmat4(view_vps[v]) * glm::dmat4(grid_plane)));
            gp.color = glm::vec4(ink_lin, 1.0f);
            // Alphas are pre-tonemap: through ACES over the #0d0d0d clear
            // they land near #15 / #19 / #22 / #2c, axes #38 on screen: a
            // floor you read when you look for it, never a pattern you see.
            // y: the finest decade enters at 14 px between lines.
            gp.params = glm::vec4(grid_step_, 14.0f, 2e-5f, 0.040f); // z: sit BEHIND coplanar faces
            gp.weights = glm::vec4(0.0060f, 0.0085f, 0.016f, 0.028f);
            grid_.draw(frame.cmd, gp);
        }
        if (have_mesh && display_ != DisplayMode::Wireframe) {
            // Selection (orange) and hover (ink) washes on the VISIBLE surface
            // only: the Ghost pipe depth-tests against what is already drawn.
            const bool sel_objects = sel_kind_ == EditMode::Object && !sel_.empty();
            auto tint = [&](const uint32_t* solids, size_t n, glm::vec3 rgb_lin, float alpha) {
                tint_runs_.clear();
                for (size_t i = 0; i < n; ++i)
                    if (solids[i] < solid_runs_.size())
                        tint_runs_.insert(tint_runs_.end(), solid_runs_[solids[i]].begin(),
                                          solid_runs_[solids[i]].end());
                if (tint_runs_.empty()) return;
                MeshPush tp = push;
                tp.mvp = view_vps[v];
                tp.eye_mode = glm::vec4(views_[v].position(), 4.0f);
                tp.light_dir = glm::vec4(rgb_lin, 0.0f);
                tp.params.w = alpha;
                mesh_renderer_.draw_runs(frame.cmd, tp, MeshRenderer::Pipe::Ghost, tint_runs_);
            };
            if (sel_objects)
                tint(sel_.data(), sel_.size(),
                     glm::vec3(srgb_to_linear(ORANGE.r), srgb_to_linear(ORANGE.g),
                               srgb_to_linear(ORANGE.b)), 0.13f);
            if (cmd_ == Cmd::None && edit_mode_ == EditMode::Object && hover_ >= 0 &&
                !(sel_objects &&
                  std::find(sel_.begin(), sel_.end(), (uint32_t)hover_) != sel_.end())) {
                const uint32_t h = (uint32_t)hover_;
                tint(&h, 1, ink_lin, 0.07f);
            }
        }
        if (have_mesh) {
            LinePush lp{};
            lp.mvp = view_vps[v];
            // A tiny D32-scale epsilon keeps coplanar visible edges continuous.
            // The old 6e-5 NDC pull was 60x larger and exposed long hidden stubs.
            lp.params = glm::vec4(1e-6f, 0.0f, 0.0f, 0.0f);
            lp.preview = preview_;
            // Persistent wire ink communicates context before hovering. Keep
            // orange selection overlays authoritative; command families tint
            // the unselected scene without changing its material metadata.
            // Idle wire is neutral ink in every edit mode (the mode color
            // belongs to the mode strip, pre-highlight and gizmo, not the
            // whole scene); an active command family tints it.
            glm::vec3 wire_srgb{INK.r, INK.g, INK.b};
            switch (cmd_) {
                case Cmd::Hole: case Cmd::Subtract: case Cmd::Split: case Cmd::SkTrim:
                    wire_srgb = {0.88f, 0.31f, 0.30f}; break;
                case Cmd::Union: case Cmd::Extrude: case Cmd::FrRail: case Cmd::SkPlane:
                case Cmd::FrBracket: case Cmd::FrMount: case Cmd::FrConnect: case Cmd::FrGap:
                    wire_srgb = {0.20f, 0.74f, 0.53f}; break;
                case Cmd::Mirror: case Cmd::LinPattern: case Cmd::CircPattern:
                    wire_srgb = {0.66f, 0.48f, 0.89f}; break;
                case Cmd::PushPull: case Cmd::Inset: case Cmd::Chamfer: case Cmd::Intersect:
                    wire_srgb = {0.95f, 0.64f, 0.26f}; break;
                case Cmd::None: break;
                default: wire_srgb = {0.24f, 0.58f, 0.91f}; break;
            }
            const glm::vec3 wire_lin{srgb_to_linear(wire_srgb.r),
                                     srgb_to_linear(wire_srgb.g),
                                     srgb_to_linear(wire_srgb.b)};
            switch (display_) {
                case DisplayMode::Wireframe:
                    // Hidden edges first, whisper-faint and depth-free; then
                    // visible edges solid, depth-tested against the prepass.
                    if (show_hidden_) {
                        lp.color = glm::vec4(wire_lin, 0.10f);
                        lines_.draw(frame.cmd, lp, false);
                    }
                    lp.color = glm::vec4(wire_lin * 2.2f, 1.0f);
                    lines_.draw(frame.cmd, lp, true);
                    break;
                case DisplayMode::Ghosted:
                    // Hidden structure is an explicit x-ray layer. The visible
                    // shell is always depth-tested, for both light and dark fills.
                    if (show_hidden_) {
                        lp.color = glm::vec4(wire_lin * 1.2f, 0.30f);
                        lines_.draw(frame.cmd, lp, false);
                    }
                    lp.color = light_object_ ? glm::vec4(wire_lin * 0.20f, 0.9f)
                                             : glm::vec4(wire_lin * 1.6f, 0.85f);
                    lines_.draw(frame.cmd, lp, true);
                    break;
                case DisplayMode::Shaded:
                case DisplayMode::PathTraced:
                    // Solid means solid: no hidden structure leaks through the
                    // bodies (that read is GHOSTED's / WIREFRAME's job).
                    lp.color = light_object_ ? glm::vec4(wire_lin * 0.12f, 1.0f)
                                             : glm::vec4(wire_lin * 1.8f, 1.0f);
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
            Trace t_shot("screenshot capture");
            if (save_swapchain_png(ctx_, frame, &out)) {
                last_screenshot_path_ = out;
                std::printf("[carbon] screenshot: %s\n", out.c_str());
            }
            if (autoshot_) glfwSetWindowShouldClose(window_, GLFW_TRUE);
        } else {
            ctx_.end_frame(frame);
        }
        ++frame_no_;
    }
}

static std::string settings_path() {
    if (const char* path = std::getenv("CARBON_SETTINGS_PATH"); path && *path)
        return path;
    if (const char* config = std::getenv("XDG_CONFIG_HOME"); config && *config)
        return std::string(config) + "/carbon/settings";
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.config/carbon/settings";
}

void App::load_settings() {
    std::ifstream f(settings_path());
    const char* explicit_settings = std::getenv("CARBON_SETTINGS_PATH");
    if (!f && !(explicit_settings && *explicit_settings)) {
        // Pre-rename fallback: adopt 6photon-era settings once; saves land
        // in the carbon path from then on.
        const char* home = std::getenv("HOME");
        f.open(std::string(home ? home : ".") + "/.config/6photon/settings");
    }
    std::string k;
    float v;
    bool current_grid_style = false;
    while (f >> k >> v) {
        if (!std::isfinite(v)) continue;
        if (k == "light_grid_version") current_grid_style = v >= 1.0f;
        else if (k == "render_denoise") render_denoise_ = v != 0.0f;
        else if (k == "environment_open") environment_open_ = v != 0.0f;
        else if (k == "sidebar_w") sidebar_w_px_ = v;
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
            env_ground_z_offset_ = std::clamp(v, -10.0f, 10.0f);
        else if (k == "env_backdrop") env_backdrop_ = std::clamp(v, 0.0f, 2.0f);
        else if (k == "env_ground_scale")
            env_ground_scale_ = std::clamp(v, 0.1f, 10.0f);
        else if (k == "view_layout") view_layout_ = ((int)v == 2 || (int)v == 4) ? (int)v : 1;
        else if (k == "panel_obj_h") panel_obj_h_ = v;
        else if (k == "panel_mat_h") panel_mat_h_ = v;
        else if (k == "panel_env_h") panel_env_h_ = v;
        else if (k == "show_hidden") show_hidden_ = (v != 0.0f);
        else if (k == "units") units_ = std::clamp((int)v, 0, 2);
    }
    // Adopt the requested light grid on the first launch of this UI revision;
    // subsequent launches preserve the user's own grid toggle.
    if (!current_grid_style) show_grid_ = true;
}

void App::save_settings() {
    std::filesystem::create_directories(
        std::filesystem::path(settings_path()).parent_path());
    std::ofstream f(settings_path(), std::ios::trunc);
    f << "render_denoise " << render_denoise_ << "\n"
      << "light_grid_version 1\n"
      << "environment_open " << environment_open_ << "\n"
      << "sidebar_w " << sidebar_w_px_ << "\n"
      << "show_grid " << (show_grid_ ? 1 : 0) << "\n"
      << "show_gumball " << (show_gumball_ ? 1 : 0) << "\n"
      << "env_rot " << env_rot_deg_ << "\n"
      << "env_gain " << env_gain_ << "\n"
      << "env_sat " << env_sat_ << "\n"
      << "env_ambient " << env_ambient_ << "\n"
      << "env_ground " << (env_ground_ ? 1 : 0) << "\n"
      << "env_ground_z_scale " << env_ground_z_scale_ << "\n"
      << "env_ground_z_offset " << env_ground_z_offset_ << "\n"
      << "env_backdrop " << env_backdrop_ << "\n"
      << "env_ground_scale " << env_ground_scale_ << "\n"
      << "view_layout " << view_layout_ << "\n"
      << "panel_obj_h " << panel_obj_h_ << "\n"
      << "panel_mat_h " << panel_mat_h_ << "\n"
      << "panel_env_h " << panel_env_h_ << "\n"
      << "show_hidden " << (show_hidden_ ? 1 : 0) << "\n"
      << "units " << units_ << "\n";
}

void App::cleanup() {
    agent_bridge_.stop();
    // The picker worker captures App state. Keep App alive until it has
    // finished instead of allowing a detached thread to write after teardown.
    cancel_step_load();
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
    app->drop_files(std::vector<std::string>(paths, paths + std::max(count, 0)));
}

void App::on_key(GLFWwindow* w, int key, int, int action, int mods) {
    auto* app = static_cast<App*>(glfwGetWindowUserPointer(w));
    if (action != GLFW_PRESS && action != GLFW_REPEAT) return;
    if (key == GLFW_KEY_ESCAPE && app->pending_step_.active()) {
        app->cancel_step_load("STEP LOAD CANCELED");
        return;
    }
    if (key == GLFW_KEY_HOME && action == GLFW_PRESS) {
        app->ui_.toggle_shortcuts();
        return;
    }
    if (app->ui_.shortcut_key(key, mods, app->shortcuts_)) return;
    if (app->ui_.wants_keyboard()) return;
    // A running exact tool owns a few letters (X / Y / Z axes, C closes a
    // curve, Backspace drops its last point) before shortcuts see them.
    if (action == GLFW_PRESS && app->cmd_ == Cmd::Cad && app->cad_key(key, mods)) return;
    // Resting on a sketch entity, the key printed on an offered relation
    // applies it (H horizontal, V vertical, ...). Any other key falls through.
    if (action == GLFW_PRESS && (mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER)) == 0 &&
        app->sketch_idle_key(key))
        return;
    // In a bound assembly J holds a part, and Tab cycles the hold words.
    if (action == GLFW_PRESS && (mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER)) == 0 &&
        app->tree_key(key, mods))
        return;
    // Resolve a user chord exactly once. An overridden default no longer fires.
    if (key != GLFW_KEY_ENTER && key != GLFW_KEY_KP_ENTER &&
        key != GLFW_KEY_BACKSPACE && key != GLFW_KEY_ESCAPE) {
        const Shortcut* shortcut = app->shortcuts_.resolve({key, mods});
        if (!shortcut) return;
        if (action == GLFW_REPEAT) return;
        key = shortcut->command.key;
        mods = shortcut->command.mods;
    }

    const bool ctrl = (mods & GLFW_MOD_CONTROL) != 0;
    const bool alt = (mods & GLFW_MOD_ALT) != 0;
    const bool shift = (mods & GLFW_MOD_SHIFT) != 0;

    switch (key) {
        case GLFW_KEY_TAB:
            if (ctrl) { // ctrl+tab: cycle display modes
                app->display_ = (DisplayMode)(((int)app->display_ + 1) % 4);
            } else if (app->cmd_ == Cmd::Extrude) {
                // tab while extruding: NEW BODY -> ADD -> CUT -> INTERSECT
                using sketch::FeatureMode;
                FeatureMode shown = app->extrude_mode_;
                const bool negative = app->numbuf_.empty() ? app->cmd_value_ < 0.0f
                                                           : app->numbuf_[0] == '-';
                if (!app->extrude_mode_explicit_)
                    shown = negative ? FeatureMode::Cut
                            : app->sketch_body_ != EditMesh::kNone ? FeatureMode::Add
                                                                   : FeatureMode::NewBody;
                app->extrude_mode_ = (FeatureMode)(((int)shown + 1) % 4);
                app->extrude_mode_explicit_ = true;
            } else if (!app->transform_active()) {
                // tab: cycle edit modes (object -> point -> edge -> face)
                app->edit_mode_ = (EditMode)(((int)app->edit_mode_ + 1) % 4);
                app->sel_.clear();
                app->hover_ = -1;
            }
            break;
        case GLFW_KEY_Z:
            if (ctrl && shift) app->redo();
            else if (ctrl) {
                // Inside an open sketch, undo steps back through the sketch first.
                if (!(app->sketch_idle() && app->sk_undo())) app->undo();
            } else app->refit(); // Z: zoom extents
            break;
        case GLFW_KEY_F5:
            app->nurbs_open_ = !app->nurbs_open_;
            break;
        case GLFW_KEY_F7:
            app->drawing_export_.visible = true;
            break;
        case GLFW_KEY_F8:
            app->workshop_.visible = !app->workshop_.visible;
            break;
        case GLFW_KEY_F9:
            app->environment_open_ = !app->environment_open_;
            break;
        case GLFW_KEY_RIGHT:
        case GLFW_KEY_LEFT:
            if (alt && !app->hdri_.entries().empty()) {
                const int count = (int)app->hdri_.entries().size();
                app->hdri_.set_active((app->hdri_.active() + (key == GLFW_KEY_RIGHT ? 1 : count - 1)) % count);
            }
            break;
        case GLFW_KEY_F:
            if (shift) app->start_cad_tool(CadTool::Fillet);
            else if (alt) app->refit();     // alt+F: frame ALL, always
            else app->refit_selection();    // F: frame selection (all if none)
            break;
        case GLFW_KEY_SPACE:
            app->cad_line_focus_ = true;    // the command line takes the keyboard
            break;
        case GLFW_KEY_O:
            if (ctrl) app->open_file_dialog();
            else if (alt) app->start_command(Cmd::SkOffset);
            else app->camera_.set_ortho(!app->camera_.ortho());
            break;
        case GLFW_KEY_Y:
            if (ctrl) app->redo(); // the other redo convention
            break;
        case GLFW_KEY_A:
            if (ctrl) app->select_all();
            else app->start_command(Cmd::SkArc);
            break;
        case GLFW_KEY_L:
            if (shift) app->start_cad_tool(CadTool::Loft);
            else if (!ctrl) app->start_command(Cmd::SkLine);
            break;
        case GLFW_KEY_B:
            if (shift) app->start_cad_tool(CadTool::Box);
            else if (!ctrl) app->start_command(Cmd::SkRect);
            break;
        case GLFW_KEY_K:
            if (!ctrl) app->start_command(Cmd::SkCircle);
            break;
        case GLFW_KEY_T:
            if (!ctrl) app->start_command(alt ? Cmd::SkTrim : Cmd::SkSlot);
            break;
        case GLFW_KEY_E:
            if (!ctrl) app->start_command(Cmd::Extrude);
            break;
        case GLFW_KEY_I:
            if (ctrl) app->invert_selection();
            else if (alt) app->start_command(Cmd::Intersect);
            else app->start_command(Cmd::Inset);
            break;
        case GLFW_KEY_V:
            if (ctrl) app->paste_clipboard();
            else app->start_command(Cmd::Split);
            break;
        case GLFW_KEY_U:
            if (!ctrl) app->start_command(alt ? Cmd::Subtract : Cmd::Union);
            break;
        case GLFW_KEY_X:
            if (!ctrl) app->start_command(Cmd::Chamfer);
            break;
        case GLFW_KEY_D:
            if (alt) app->start_command(Cmd::FrGap);
            else if (!ctrl) app->start_command(Cmd::Hole);
            break;
        case GLFW_KEY_Q:
            if (ctrl) glfwSetWindowShouldClose(w, GLFW_TRUE);
            else app->start_command(Cmd::SkPlane); // pick the work plane
            break;
        // --- frame commands (editor_frame.cpp, ALUFRAME.md) -----------------
        case GLFW_KEY_W:
            if (ctrl) glfwSetWindowShouldClose(w, GLFW_TRUE);
            else if (shift) app->start_cad_tool(CadTool::Sweep);
            else app->start_command(Cmd::FrRail);
            break;
        case GLFW_KEY_J:
            if (!ctrl) app->start_command(Cmd::FrBracket);
            break;
        case GLFW_KEY_N:
            if (!ctrl) app->start_command(Cmd::FrMount);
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

        // --- commands (Rhino nicknames from the Carbon spec) -----------------
        case GLFW_KEY_M:
            if (!ctrl) app->start_command(alt ? Cmd::Mirror : Cmd::Move);
            break;
        case GLFW_KEY_C:
            if (ctrl) app->copy_selection();
            else if (shift) app->start_cad_tool(CadTool::Curve);
            else app->start_command(alt ? Cmd::CircPattern : Cmd::Copy);
            break;
        case GLFW_KEY_R:
            if (shift) app->start_cad_tool(CadTool::Revolve);
            else if (!ctrl) app->start_command(alt ? Cmd::Rotate3D : Cmd::Rotate);
            break;
        case GLFW_KEY_S:
            // ctrl+S: save (picker for new/non-mesh docs); ctrl+shift+S:
            // save as. STEP stays import-only by design — saves are mesh.
            if (ctrl) app->save_document(shift);
            else if (shift) app->start_cad_tool(CadTool::Shell);
            else app->start_command(alt ? Cmd::Scale1D : Cmd::Scale);
            break;
        case GLFW_KEY_P:
            if (!ctrl) app->start_command(alt ? Cmd::LinPattern : Cmd::PushPull);
            break;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER:
            if (app->cmd_ == Cmd::Cad) {
                app->cad_enter();
            } else if (App::is_sketch_cmd(app->cmd_)) {
                app->sketch_enter(); // empty numbuf closes/commits
            } else if (App::is_geom_cmd(app->cmd_)) {
                app->geom_enter(); // empty numbuf is meaningful (e.g. THROUGH)
            } else if (App::is_frame_cmd(app->cmd_)) {
                app->frame_enter();
            } else if (app->cmd_ != Cmd::None) {
                if (!app->numbuf_.empty()) app->apply_numeric();
                else if (app->preview_active_) app->advance_command();
            } else if (app->rh_.active) {
                app->rail_drag_enter(); // a typed length or offset, committed
            } else if (app->sketch_idle()) {
                // a number typed onto the hot entity; in an exact document a
                // bare Enter finishes the sketch into the timeline
                if (!app->sketch_idle_enter() && app->cad_mode_) app->cad_finish_sketch();
            } else {
                app->tree_enter(); // commit a hold, set a typed value, or go into a part
            }
            break;
        case GLFW_KEY_BACKSPACE:
            if (!app->numbuf_.empty()) app->numbuf_.pop_back();
            break;
        case GLFW_KEY_DELETE:
            if (app->sketch_idle() && (app->sk_sel_relation_ || !app->sk_sel_.empty()))
                app->sk_delete_selected();
            else app->delete_selection();
            break;
        case GLFW_KEY_ESCAPE:
            if (app->pending_step_.active()) {
                app->cancel_step_load("STEP LOAD CANCELED");
            } else if (app->transform_active()) {
                // Sketch tools never mutate the document — exit the tool but
                // keep the drawn loops (a second Escape discards them).
                if (App::is_sketch_cmd(app->cmd_)) {
                    app->sketch_pts_.clear();
                    app->sk_spline_pts_.clear();
                    app->sk_spline_snap_.clear();
                    app->sk_arc_tangent_ = false;
                    app->sk_chain_start_ = sketch::kNone;
                    app->sk_chain_after_arc_ = false;
                    app->cancel_command(false);
                } else {
                    app->cancel_command(true);
                }
            } else if (app->marquee_ || app->lmb_down_) {
                app->marquee_ = false;       // abandon an in-flight marquee
                app->marquee_finalize_ = false;
                app->lmb_down_ = false;
            } else if (app->sketch_active_ || !app->sketch_loops_.empty()) {
                // In an open sketch Escape lets go one thing at a time: the
                // typed number, the selection, and only then (asked twice
                // when there is something to lose) the sketch itself.
                if (app->sk_arm_ >= 0) {
                    app->sk_arm_ = -1; // an armed constraint lets go first
                    app->sk_sel_.clear();
                    app->hint_.clear();
                } else if (!app->numbuf_.empty()) {
                    app->numbuf_.clear();
                } else if (!app->sk_sel_.empty() || app->sk_sel_relation_) {
                    app->sk_sel_.clear();
                    app->sk_sel_relation_ = 0;
                    app->hint_.clear();
                } else if (app->sketch_has_content() &&
                           glfwGetTime() - app->sk_escape_armed_ > 4.0) {
                    app->sk_escape_armed_ = glfwGetTime();
                    app->hint_ = app->sk_edit_feature_
                                     ? "ESC AGAIN LEAVES THE FEATURE AS IT WAS"
                                     : "ESC AGAIN DISCARDS THE SKETCH \xC2\xB7 E EXTRUDES IT";
                } else {
                    app->sketch_clear();
                    app->hint_ = "SKETCH DISCARDED";
                }
            } else if (app->tree_escape()) {
                // typed value, hold tool, selection, then one level back out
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
        app->cursor_pos(&mx, &my);
        app->switch_view(app->view_at((float)mx, (float)my));
    }

    const bool shift = (mods & GLFW_MOD_SHIFT) != 0;

    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        app->click_ctrl_ = (mods & GLFW_MOD_CONTROL) != 0;
        if (down) {
            if (app->cmd_ != Cmd::None) {
                app->click_pending_ = true; // commands advance on press
                app->click_shift_ = shift;
            } else {
                double mx = 0, my = 0;
                app->cursor_pos(&mx, &my);
                app->lmb_down_ = true;
                // Arm a gumball probe only when one can actually exist. This
                // keeps an empty-scene or gumball-off click from becoming a
                // permanent "active transform" that blocks Open/Add.
                app->gum_try_ = !app->click_ctrl_ && app->show_gumball_ && !app->workshop_bound_ &&
                                !app->emesh_.empty() && !app->sel_.empty();
                app->rh_try_ = !app->click_ctrl_ && !app->alu_.rails.empty(); // a rail handle?
                app->marquee_ = false;
                app->marquee_a_ = app->marquee_b_ = glm::vec2((float)mx, (float)my);
            }
        } else {
            if (app->rh_.active) {
                app->rh_release_ = true; // a rail handle drag commits on release
            } else if (app->gum_.kind != 0) {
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

    // MX Master thumb buttons: FRONT drags pan, BACK drags orbit.
    if (button == GLFW_MOUSE_BUTTON_4) { // FRONT: pan
        app->panning_ = down;
        if (down) app->pan_depth_pending_ = true;
        app->cursor_pos(&app->last_x_, &app->last_y_);
        return;
    }
    if (button == GLFW_MOUSE_BUTTON_5) { // BACK: orbit
        app->orbiting_ = down;
        app->camera_.set_orbiting(down);
        if (!down) app->panning_ = false;
        app->cursor_pos(&app->last_x_, &app->last_y_);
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
                app->cursor_pos(&mx, &my);
                bool same_spot = std::fabs(mx - app->last_rclick_x_) < 6.0 &&
                                 std::fabs(my - app->last_rclick_y_) < 6.0;
                app->rmb_double_ = now - app->last_rclick_time_ < 0.30 && same_spot;
                if (app->rmb_double_) {
                    app->pivot_pick_pending_ = true;
                    app->ctx_menu_armed_ = false; // it was a double click, not a menu
                }
                app->last_rclick_time_ = now;
                app->last_rclick_x_ = mx;
                app->last_rclick_y_ = my;
                app->rmb_press_t_ = now;
                app->rmb_press_x_ = mx;
                app->rmb_press_y_ = my;
                app->rmb_dragged_ = false;
            }
        } else {
            app->panning_ = false;
            if (app->orbiting_) {
                app->orbiting_ = false;
                app->camera_.set_orbiting(false);
            }
            if (button == GLFW_MOUSE_BUTTON_RIGHT && !shift) {
                double mx = 0, my = 0;
                app->cursor_pos(&mx, &my);
                const bool still = std::hypot(mx - app->rmb_press_x_, my - app->rmb_press_y_) < 5.0;
                if (still && !app->rmb_dragged_ && !app->rmb_double_ &&
                    glfwGetTime() - app->rmb_press_t_ < 0.35) {
                    app->ctx_menu_armed_ = true;
                    app->ctx_menu_t_ = glfwGetTime();
                    app->ctx_menu_x_ = (float)mx;
                    app->ctx_menu_y_ = (float)my;
                }
            }
        }
    }
    app->cursor_pos(&app->last_x_, &app->last_y_);
}

void App::cursor_pos(double* x, double* y) const {
    if (agent_cursor_) {
        *x = agent_cursor_x_;
        *y = agent_cursor_y_;
        return;
    }
    glfwGetCursorPos(window_, x, y);
}

void App::on_cursor_pos(GLFWwindow* w, double x, double y) {
    auto* app = static_cast<App*>(glfwGetWindowUserPointer(w));
    if (app->agent_cursor_ && (x != app->agent_cursor_x_ || y != app->agent_cursor_y_))
        app->agent_cursor_ = false; // a physical pointer move ends the injected session
    double dx = x - app->last_x_;
    double dy = y - app->last_y_;
    app->last_x_ = x;
    app->last_y_ = y;

    if (app->orbiting_) {
        if (std::hypot(x - app->rmb_press_x_, y - app->rmb_press_y_) >= 5.0) app->rmb_dragged_ = true;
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
        app->cursor_pos(&mx, &my);
        app->switch_view(app->view_at((float)mx, (float)my));
    }
    if (app->ui_.wants_mouse()) return;
    app->camera_.dolly((float)yoff);
}

} // namespace photon
