#include "app.hpp"

#include "materials.hpp"
#include "step_cache.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <utility>

namespace photon {

namespace {

bool restore_step_cache_only(const std::string& path, EditMesh* out,
                             std::string* error) {
    StepCacheReport report;
    return load_step_cached_with(
        path, out, error, &report, StepCacheOptions{},
        [](const std::string&, EditMesh*, std::string* miss_error) {
            if (miss_error) *miss_error = "derived STEP cache miss";
            return false;
        });
}

std::string upper_filename(const std::string& path) {
    std::string name = std::filesystem::path(path).filename().string();
    for (char& ch : name) ch = static_cast<char>(std::toupper((unsigned char)ch));
    return name;
}

} // namespace

bool App::begin_step_load(PendingStepLoad request) {
    cancel_step_load();
    request.geometry_revision = geometry_rev_;
    request.phase = PendingStepLoad::Phase::CacheProbe;
    pending_step_ = std::move(request);

    std::string error;
    if (!step_decode_.start(pending_step_.path, restore_step_cache_only, &error)) {
        pending_step_.phase = PendingStepLoad::Phase::Worker;
        if (!step_process_.start(pending_step_.path, &error)) {
            std::fprintf(stderr, "[carbon] STEP worker unavailable: %s\n",
                         error.c_str());
            pending_step_ = {};
            hint_ = "STEP WORKER UNAVAILABLE · SEE LOG";
            return false;
        }
    }
    const std::string label = pending_step_.kind == PendingStepLoad::Kind::InsertItem
                                  ? pending_step_.item_part_number
                                  : upper_filename(pending_step_.path);
    hint_ = "OPENING " + label + " · CHECKING CACHE · ESC CANCELS";
    return true;
}

void App::cancel_step_load(const std::string& status) {
    step_process_.cancel();
    step_decode_.cancel();
    step_process_.reset();
    step_decode_.reset();
    pending_step_ = {};
    if (!status.empty()) hint_ = status;
}

void App::poll_step_load() {
    if (!pending_step_.active()) {
        // Reap any recently killed child without blocking.
        step_process_.poll();
        return;
    }
    if (!step_publish_allowed(pending_step_.geometry_revision, geometry_rev_,
                              transform_active())) {
        cancel_step_load("STEP LOAD CANCELED · DOCUMENT CHANGED");
        return;
    }

    const std::string label = pending_step_.kind == PendingStepLoad::Kind::InsertItem
                                  ? (pending_step_.item_part_number.empty()
                                         ? pending_step_.item_name
                                         : pending_step_.item_part_number)
                                  : upper_filename(pending_step_.path);
    const char* verb = pending_step_.kind == PendingStepLoad::Kind::InsertItem
                           ? "LOADING ITEM "
                       : pending_step_.append_to_frame ? "IMPORTING "
                                                       : "OPENING ";
    char elapsed[32];

    if (pending_step_.phase == PendingStepLoad::Phase::CacheProbe ||
        pending_step_.phase == PendingStepLoad::Phase::CacheRestore) {
        const StepImportState state = step_decode_.state();
        if (state == StepImportState::Running) {
            std::snprintf(elapsed, sizeof elapsed, "%.1F S",
                          step_decode_.elapsed_ms() / 1000.0);
            hint_ = std::string(verb) + label +
                    (pending_step_.phase == PendingStepLoad::Phase::CacheProbe
                         ? " · CHECKING CACHE "
                         : " · PREPARING VIEW ") +
                    elapsed + " · ESC CANCELS";
            return;
        }
        if (state == StepImportState::Succeeded) {
            PreparedStepMesh prepared;
            if (!step_decode_.take(&prepared)) {
                cancel_step_load("STEP CACHE RESTORE FAILED · SEE LOG");
                return;
            }
            PendingStepLoad request = std::move(pending_step_);
            pending_step_ = {};
            step_process_.reset();
            if (request.kind == PendingStepLoad::Kind::InsertItem)
                finish_inserted_item(std::move(prepared.edit), request);
            else if (request.append_to_frame)
                finish_loaded_file(request.path, std::move(prepared.edit), true);
            else
                finish_prepared_file(request.path, std::move(prepared));
            return;
        }
        if (pending_step_.phase == PendingStepLoad::Phase::CacheRestore) {
            std::fprintf(stderr,
                         "[carbon] STEP cache disappeared or became invalid after worker completion\n");
            cancel_step_load("STEP CACHE RESTORE FAILED · SEE LOG");
            return;
        }

        // A cache miss is expected on the first open. Only the foreign CAD
        // parser now starts, isolated in its own process.
        step_decode_.reset();
        std::string error;
        if (!step_process_.start(pending_step_.path, &error)) {
            std::fprintf(stderr, "[carbon] STEP worker unavailable: %s\n",
                         error.c_str());
            cancel_step_load("STEP WORKER UNAVAILABLE · SEE LOG");
            return;
        }
        pending_step_.phase = PendingStepLoad::Phase::Worker;
    }

    step_process_.poll();
    const StepImportState process_state = step_process_.state();
    if (process_state == StepImportState::Running) {
        std::snprintf(elapsed, sizeof elapsed, "%.1F S",
                      step_process_.elapsed_ms() / 1000.0);
        hint_ = std::string(verb) + label + " · TESSELLATING " + elapsed +
                " · ESC CANCELS";
        return;
    }
    if (process_state == StepImportState::Succeeded) {
        step_process_.reset();
        std::string error;
        if (!step_decode_.start(pending_step_.path, restore_step_cache_only, &error)) {
            std::fprintf(stderr, "[carbon] STEP cache decoder unavailable: %s\n",
                         error.c_str());
            cancel_step_load("STEP CACHE RESTORE FAILED · SEE LOG");
            return;
        }
        pending_step_.phase = PendingStepLoad::Phase::CacheRestore;
        return;
    }
    if (process_state == StepImportState::Failed) {
        const int exit_code = step_process_.exit_code();
        const int signal = step_process_.term_signal();
        const std::string diagnostic = step_process_.diagnostic();
        if (!diagnostic.empty())
            std::fprintf(stderr, "%s", diagnostic.c_str());
        if (signal)
            std::fprintf(stderr, "[carbon] STEP worker terminated by signal %d\n",
                         signal);
        cancel_step_load(
            exit_code == kStepWorkerTransferUnavailable
                ? "STEP READ OK · CACHE TRANSFER UNAVAILABLE · SEE LOG"
                : "STEP LOAD FAILED · SEE LOG");
        return;
    }
}

void App::finish_inserted_item(EditMesh loaded,
                               const PendingStepLoad& request) {
    if (loaded.empty()) {
        hint_ = "ITEM CAD LOAD FAILED: EMPTY GEOMETRY";
        return;
    }
    // An exact document takes the vendor STEP as an exact Import feature: the
    // part can be moved, cut, filleted and exported like anything drawn here.
    if (cad_mode_) {
        cad::ImportF im;
        std::string err;
        if (!cad::import_file(request.path, &im, &err)) {
            hint_ = "ITEM CAD: " + err;
            return;
        }
        cad::Document d = cad_doc_;
        cad::Feature f{0, "", false, im};
        if (!request.item_name.empty()) {
            std::string name;
            for (char ch : request.item_name)
                if (std::isalnum((unsigned char)ch)) name.push_back(ch);
            if (!name.empty()) f.name = name.substr(0, 32);
        }
        if (request.place) { // dropped: set down where it was dropped
            cad_insert_import(im, f.name.empty() ? std::string("Part") : f.name, request.place_at, nullptr);
            return;
        }
        const uint32_t id = d.add(std::move(f));
        if (cad_commit(std::move(d), "INSERTED " + (request.item_name.empty() ? std::string("ITEM") : request.item_name), id)) {
            edit_mode_ = sel_kind_ = EditMode::Object;
            for (uint32_t i = 0; i < (uint32_t)cad_ev_.model.bodies().size(); ++i)
                if (cad_ev_.model.bodies()[i].key.feature == id) sel_.push_back(i);
            if (request.begin_move && !sel_.empty()) start_command(Cmd::Move);
        }
        return;
    }
    if (request.place) place_on(&loaded, request.place_at);
    backup_ = emesh_;
    push_undo();
    const std::uint32_t first_solid = emesh_.solid_count;
    if (emesh_.empty()) emesh_ = std::move(loaded);
    else emesh_.append(loaded);
    for (std::uint32_t solid = first_solid; solid < emesh_.solid_count; ++solid)
        import_src_.push_back({solid, request.path});
    alu_register_import(first_solid, request.path);
    for (std::uint32_t solid = first_solid; solid < emesh_.solid_count; ++solid) {
        BlenderEntityMetadata meta;
        meta.solid_id = solid;
        meta.name = request.item_name.empty() ? "ITEM COMPONENT" : request.item_name;
        meta.kind = request.item_category.empty() ? "item24-part"
                                                  : request.item_category;
        meta.supplier = request.item_supplier.empty() ? "item24"
                                                      : request.item_supplier;
        meta.catalog_key = request.item_definition_id;
        meta.article_no = request.item_part_number;
        meta.source_path = request.path;
        meta.article_verified = false;
        catalog_import_meta_.push_back(std::move(meta));
    }
    sel_.clear();
    for (std::uint32_t solid = first_solid; solid < emesh_.solid_count; ++solid)
        sel_.push_back(solid);
    sel_kind_ = EditMode::Object;
    edit_mode_ = EditMode::Object;
    hover_ = -1;
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
    hint_ = "INSERTED ITEM " +
            (request.item_part_number.empty() ? request.item_name
                                              : request.item_part_number) +
            " · SELECTED FOR PLACEMENT";
    if (request.begin_move) start_command(Cmd::Move);
}

void App::finish_loaded_file(const std::string& path, EditMesh loaded,
                             bool append_to_frame) {
    if (append_to_frame) {
        backup_ = emesh_;
        push_undo();
        const std::uint32_t first_solid = emesh_.solid_count;
        if (emesh_.empty()) emesh_ = std::move(loaded);
        else emesh_.append(loaded);
        for (std::uint32_t solid = first_solid; solid < emesh_.solid_count; ++solid)
            import_src_.push_back({solid, path});
        alu_register_import(first_solid, path);
        sel_.clear();
        for (std::uint32_t solid = first_solid; solid < emesh_.solid_count; ++solid)
            sel_.push_back(solid);
        sel_kind_ = EditMode::Object;
        edit_mode_ = EditMode::Object;
        hover_ = -1;
        scene_radius_ = std::max(emesh_.radius(), 1e-4f);
        camera_.set_scene_scale(scene_radius_);
        rebuild_grid();
        rebuild_render_data();
        hint_ = "IMPORTED · N MOUNTS IT ON A SLOT";
        return;
    }

    // Kept for the synchronous automation fallback. Interactive STEP opens use
    // finish_prepared_file so CPU render/snap derivation remains off-thread.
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
    hint_.clear();
    dirty_ = false;
    emesh_ = std::move(loaded);
    if (mat_all_ >= 0) {
        std::vector<std::uint32_t> all(emesh_.solid_count);
        for (std::uint32_t solid = 0; solid < emesh_.solid_count; ++solid)
            all[solid] = solid;
        emesh_.set_material_solids(all, static_cast<std::uint8_t>(mat_all_));
    }
    rebuild_render_data();
    current_path_ = path;
    file_name_ = upper_filename(path);
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    refit();
}

void App::finish_prepared_file(const std::string& path,
                               PreparedStepMesh prepared) {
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
    solid_hidden_.assign(prepared.edit.solid_count, 0);
    solid_locked_.assign(prepared.edit.solid_count, 0);
    hint_.clear();
    dirty_ = false;

    emesh_ = std::move(prepared.edit);
    mesh_ = std::move(prepared.render);
    render_tri_src_ = std::move(prepared.render_tri_src);
    vert_src_ = std::move(prepared.vert_src);
    vert_solid_ = std::move(prepared.vert_solid);
    feature_verts_ = std::move(prepared.feature_verts);
    snap_ = std::move(prepared.snap);
    mesh_renderer_.upload(ctx_, mesh_);
    rebuild_solid_runs();
    lines_.upload(ctx_, prepared.feature_lines);

    double luminance = 0.0;
    const std::size_t count = std::min<std::size_t>(emesh_.tris.size(), 4096);
    for (std::size_t i = 0; i < count; ++i) {
        const glm::vec3& albedo =
            kMaterials[std::min<int>(emesh_.tri_material[i], kMaterialCount - 1)]
                .albedo;
        luminance += 0.2126 * albedo.x + 0.7152 * albedo.y + 0.0722 * albedo.z;
    }
    light_object_ = count == 0 || luminance / static_cast<double>(count) > 0.45;
    ++geometry_rev_;
    rt_geometry_rev_ = ~0ull;

    current_path_ = path;
    file_name_ = upper_filename(path);
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    refit();
    if (view_layout_ > 1) {
        const int layout = view_layout_;
        view_layout_ = 1;
        set_view_layout(layout);
    }
    if (std::getenv("SIXP_SELECT0")) {
        sel_.assign(1, 0);
        sel_kind_ = EditMode::Object;
    }
    std::printf("[carbon] %s: %zu verts / %zu tris -> %zu faces, %u solids\n",
                path.c_str(), emesh_.pos.size(), emesh_.tris.size(),
                emesh_.faces.size(), emesh_.solid_count);
}

} // namespace photon
