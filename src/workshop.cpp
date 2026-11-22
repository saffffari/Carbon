#include "workshop.hpp"
#include "rechner/route_display.hpp"
#include "rechner/alu_adapter.hpp"
#include "rechner/electronics.hpp"
#include "rechner/procurement.hpp"
#include "sketch/part_json.hpp"
#include "mesh_loader.hpp"
#include "rich_loader.hpp"
#include "step_loader.hpp"
#include "step_import_job.hpp"
#include "step_cache.hpp"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>

namespace photon {
namespace {
using namespace rechner;
bool publish_new(const std::string& path,
                 const std::function<bool(const std::string&, std::string*)>& writer,
                 std::string* error) {
    if (path.empty()) { if (error) *error = "Choose an output path."; return false; }
    std::error_code ec;
    if (std::filesystem::exists(path, ec) || ec) {
        if (error) *error = "Output exists or is inaccessible. Choose a new filename.";
        return false;
    }
    static std::atomic<unsigned> sequence{0};
    const std::string tmp = path + ".carbon-tmp-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
        std::to_string(sequence.fetch_add(1));
    if (!writer(tmp, error)) { std::filesystem::remove(tmp, ec); return false; }
    // Hard-link publication fails if another writer creates the output first.
    // The temporary is a sibling, so publication stays on one filesystem.
    std::filesystem::create_hard_link(tmp, path, ec);
    const bool ok = !ec;
    if (!ok && error) *error = "Cannot publish output: " + ec.message();
    std::filesystem::remove(tmp, ec);
    return ok;
}
void value(const char* label, const std::string& text) {
    ImGui::TextDisabled("%s", label);
    ImGui::SameLine();
    ImGui::TextWrapped("%s", text.empty() ? "UNKNOWN" : text.c_str());
}
void copy_link(const char* label, const std::string& text) {
    if (text.empty()) return;
    if (ImGui::SmallButton(label)) ImGui::SetClipboardText(text.c_str());
    ImGui::SameLine();
    ImGui::TextWrapped("%s", text.c_str());
}
std::string endpoint(const AssemblyDocument& document, const PortRef& port) {
    const auto* instance = document.instance(port.instance);
    return (instance && !instance->name.empty() ? instance->name : std::to_string(port.instance)) +
           " / " + port.port;
}
void issue_row(const std::string& code, const std::string& path, const std::string& message,
               bool error) {
    ImGui::PushStyleColor(ImGuiCol_Text, error ? ImVec4(1,.43f,.37f,1) : ImVec4(.94f,.75f,.42f,1));
    ImGui::TextWrapped("%s — %s", code.c_str(), path.c_str());
    ImGui::PopStyleColor();
    ImGui::TextWrapped("%s", message.c_str());
    ImGui::Separator();
}
} // namespace

struct Workshop::ViewportJob {
    std::atomic<bool> cancelled{false};
    std::atomic<bool> done{false};
    rechner::FlattenedAssembly result;
    std::string error;
};

Workshop::~Workshop() {
    if (viewport_job_) viewport_job_->cancelled.store(true);
}

void Workshop::invalidate_viewport() {
    if (viewport_job_) viewport_job_->cancelled.store(true);
    viewport_job_.reset();
    viewport_owners_.clear();
    light_update_ = false;
}

void Workshop::commit_tree(rechner::AssemblyDocument document) {
    document_ = std::move(document);
    report_ = rechner::audit_workshop(document_);
    ++record_revision_;
    // The window's own record undo would step across this edit without
    // moving the geometry; the app's undo owns tree edits.
    record_undo_.clear();
    record_redo_.clear();
    light_update_ = true;
}

void Workshop::restore_binding(const Binding& binding) {
    document_ = binding.document;
    report_ = rechner::audit_workshop(document_);
    viewport_owners_ = binding.owners;
    ++record_revision_;
    record_undo_.clear();
    record_redo_.clear();
    loaded_ = true;
    light_update_ = true;
}

void Workshop::set_output_path(const std::string& path) {
    std::snprintf(output_path_.data(), output_path_.size(), "%s", path.c_str());
}
bool Workshop::load(const std::string& path, std::string* error) {
    rechner::AssemblyDocument loaded;
    if (!rechner::AssemblyDocument::load(path, &loaded, error)) return false;
    auto report = rechner::audit_workshop(loaded);
    invalidate_viewport();
    record_undo_.clear(); record_redo_.clear();
    document_ = std::move(loaded);
    ++record_revision_;
    report_ = std::move(report);
    loaded_ = true;
    asset_directory_ = std::filesystem::absolute(path).parent_path().string();
    selected_ = document_.instances.empty() ? 0 : document_.instances.front().id;
    std::snprintf(open_path_.data(), open_path_.size(), "%s", path.c_str());
    set_output_path(path + ".copy.carbon-assembly");
    status_ = "Loaded workshop records. Viewport geometry is unchanged.";
    return true;
}
bool Workshop::snapshot_frame(const alu::AluDoc& frame, const alu::AluCatalog& catalog,
                              std::string* error) {
    if (frame.empty()) { if (error) *error = "The active Frame document has no components."; return false; }
    auto document = rechner::from_aluframe(frame, catalog);
    document.name = "Carbon frame workshop snapshot";
    auto report = rechner::audit_workshop(document);
    invalidate_viewport();
    record_undo_.clear(); record_redo_.clear();
    document_ = std::move(document);
    ++record_revision_;
    report_ = std::move(report);
    loaded_ = true;
    asset_directory_.clear();
    selected_ = document_.instances.empty() ? 0 : document_.instances.front().id;
    set_output_path("carbon-workshop.carbon-assembly");
    status_ = "Frame snapshot for BOM and sourcing review. Legacy mounts need placement verification.";
    return true;
}
bool Workshop::save_copy(const std::string& path, std::string* error) const {
    if (!loaded_) { if (error) *error = "Load or snapshot a workshop document first."; return false; }
    return publish_new(path, [&](const std::string& tmp, std::string* err) {
        return document_.save(tmp, err);
    }, error);
}

bool Workshop::replace_document(const alu::JValue& value, std::uint64_t expected_revision,
                               std::string* error) {
    if (expected_revision != record_revision_) {
        if (error) *error = "Workshop revision changed. Read the current document before applying this edit.";
        return false;
    }
    rechner::AssemblyDocument candidate;
    if (!rechner::AssemblyDocument::from_json(value, &candidate, error)) return false;
    auto report = rechner::audit_workshop(candidate);
    if (alu::json_write(candidate.to_json()) == alu::json_write(document_.to_json())) return true;
    record_undo_.push_back({document_, true});
    if (record_undo_.size() > 32) record_undo_.erase(record_undo_.begin());
    record_redo_.clear();
    invalidate_viewport();
    document_ = std::move(candidate);
    report_ = std::move(report);
    ++record_revision_;
    loaded_ = true;
    selected_ = document_.instances.empty() ? 0 : document_.instances.front().id;
    light_update_ = true; // restore old displayed mesh's base materials; no stale emitter binding
    status_ = "Workshop records updated. Existing viewport kept; Show in viewport publishes revised geometry. Review electrical and manufacturing issues.";
    return true;
}

void Workshop::request_viewport() {
    if (!loaded_ || viewport_job_) return;
    if (!report_.document.ok()) {
        status_ = "Resolve invalid workshop records before loading geometry.";
        return;
    }
    auto state = std::make_shared<ViewportJob>();
    viewport_job_ = state;
    auto document = document_;
    auto directory = asset_directory_;
    status_ = "Loading component geometry in the background...";
    std::thread([state, document=std::move(document), directory=std::move(directory)] {
        try {
            const auto loader = [&](const rechner::GeometryLoadRequest& request) {
                using rechner::GeometryLoadResult;
                if (state->cancelled.load()) return GeometryLoadResult::failure("Cancelled");
                if (request.geometry.uri.starts_with("builtin://electronics/"))
                    return rechner::load_builtin_electronics_geometry(request);
                std::string uri = request.geometry.uri;
                if (uri.starts_with("file://")) uri.erase(0, 7);
                if (uri.find("://") != std::string::npos)
                    return GeometryLoadResult::failure("Only recorded local CAD assets can be loaded.");
                // "part.carbon-part#F3": the body feature 3 of that part creates.
                std::string fragment;
                if (const size_t hash = uri.rfind('#'); hash != std::string::npos) {
                    fragment = uri.substr(hash + 1);
                    uri.erase(hash);
                }
                std::filesystem::path path(uri);
                if (path.is_relative() && !directory.empty()) path = std::filesystem::path(directory) / path;
                if (path.is_relative())
                    return GeometryLoadResult::failure("Relative CAD path has no saved project directory.");
                std::string error;
                if (!request.geometry.sha256.empty()) {
                    std::string digest;
                    if (!rechner::file_sha256(path, &digest, &error)) return GeometryLoadResult::failure(error);
                    if (digest != request.geometry.sha256)
                        return GeometryLoadResult::failure("Source CAD hash differs from the recorded snapshot.");
                }
                EditMesh mesh;
                if (path.extension() == ".carbon-part") {
                    // A sketch-feature document is replayed, not parsed as a mesh.
                    uint32_t feature = 0;
                    if (!fragment.empty()) {
                        char* tail = nullptr;
                        const unsigned long id =
                            fragment[0] == 'F' ? std::strtoul(fragment.c_str() + 1, &tail, 10) : 0;
                        if (!id || !tail || *tail || id > 0xfffffffeul)
                            return GeometryLoadResult::failure("Part reference must end in #F<feature id>.");
                        feature = (uint32_t)id;
                    }
                    sketch::Part part;
                    if (!sketch::load_part(path.string(), &part, &error) ||
                        !sketch::part_mesh(part, feature, &mesh, &error))
                        return GeometryLoadResult::failure(error);
                    return GeometryLoadResult::success(std::move(mesh));
                }
                if (file_is_step(path.string())) {
                    StepImportJob job;
                    if (!job.start(path.string(), &error)) return GeometryLoadResult::failure(error);
                    while (job.running()) {
                        if (state->cancelled.load()) { job.cancel(); return GeometryLoadResult::failure("Cancelled"); }
                        job.poll();
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                    if (job.state() != StepImportState::Succeeded)
                        return GeometryLoadResult::failure(job.diagnostic());
                    // The subprocess created the cache. Never parse vendor CAD
                    // inside the application if transfer is unavailable.
                    const auto unavailable = [](const std::string&, EditMesh*, std::string* e) {
                        if (e) *e = "STEP worker cache transfer unavailable; source was not re-parsed in the app.";
                        return false;
                    };
                    if (!load_step_cached_with(path.string(), &mesh, &error, nullptr, {}, unavailable))
                        return GeometryLoadResult::failure(error);
                } else if (file_is_rich(path.string())) {
                    if (!load_rich(path.string(), &mesh, &error)) return GeometryLoadResult::failure(error);
                } else {
                    const auto imported = load_mesh(path.string(), &error);
                    if (imported.empty()) return GeometryLoadResult::failure(error);
                    mesh = EditMesh::from_mesh(imported);
                }
                return GeometryLoadResult::success(std::move(mesh));
            };
            state->result = rechner::materialize_edit_mesh(document, loader);
            rechner::append_route_display(document, &state->result);
            if (state->result.mesh.tris.empty()) state->error = "No component has loadable geometry.";
            else if (!state->result.complete) state->error = "Some component geometry is missing or invalid; no partial assembly was published.";
        } catch (const std::exception& error) {
            state->error = error.what();
        }
        state->done.store(true);
    }).detach();
}

bool Workshop::take_viewport(rechner::FlattenedAssembly* result) {
    if (!result || !viewport_job_ || !viewport_job_->done.load()) return false;
    auto state = std::move(viewport_job_);
    viewport_job_.reset();
    if (state->cancelled.load()) return false;
    if (!state->error.empty()) {
        status_ = state->error;
        for (const auto& d : state->result.diagnostics)
            if (d.severity == rechner::RenderDiagnosticSeverity::Error) {
                status_ += " " + d.message;
                if (status_.size() > 1200) break;
            }
        return false;
    }
    viewport_owners_ = state->result.solid_owners;
    *result = std::move(state->result);
    light_update_ = true;
    status_ = "Workshop components and valid recorded route tubes are ready for viewport publication.";
    for (const auto& d : result->diagnostics) if (d.code.rfind("ROUTE_DISPLAY", 0) == 0) {
        status_ += " Route limits: " + d.message;
        if (status_.size() > 1200) break;
    }
    return true;
}

rechner::Id Workshop::solid_instance(std::uint32_t solid) const {
    return solid < viewport_owners_.size() && viewport_owners_[solid].valid
        ? viewport_owners_[solid].instance_id : rechner::kInvalidId;
}

void Workshop::select_solid(std::uint32_t solid) {
    const auto instance = solid_instance(solid);
    if (instance) selected_ = instance;
}

std::vector<glm::vec3> Workshop::viewport_emission() const {
    return rechner::workshop_emission(document_, report_.electrical, viewport_owners_);
}

bool Workshop::take_light_update(std::vector<glm::vec3>* emission) {
    if (!emission || !light_update_) return false;
    *emission = viewport_emission();
    light_update_ = false;
    return true;
}

bool Workshop::set_light(rechner::Id id, bool enabled,
                         std::optional<std::uint32_t> source_solid, std::string* error) {
    const auto* instance = document_.instance(id);
    const auto* definition = instance ? document_.definition(instance->definition_key) : nullptr;
    if (!definition) { if (error) *error = "Workshop component does not exist."; return false; }
    if (std::none_of(document_.lights.begin(), document_.lights.end(),
                    [&](const auto& light) { return light.instance == id; })) {
        if (error) *error = "Component has no recorded light emitter and power-terminal binding.";
        return false;
    }
    if (source_solid && std::none_of(viewport_owners_.begin(), viewport_owners_.end(), [&](const auto& owner) {
            return owner.valid && owner.instance_id == id && owner.source_solid == *source_solid;
        })) {
        if (error) *error = "Show the component in the viewport before binding a verified source solid.";
        return false;
    }
    auto apply = [&](rechner::AssemblyDocument& document) {
        bool changed = false;
        for (auto& light : document.lights) if (light.instance == id) {
            changed |= light.enabled != enabled;
            light.enabled = enabled;
        }
        if (source_solid) {
            auto* target = document.definition(instance->definition_key);
            auto found = std::find_if(target->attributes.begin(), target->attributes.end(),
                [](const auto& a) { return a.key == "emissive_source_solid"; });
            if (found == target->attributes.end()) {
                rechner::Attribute a; a.key = "emissive_source_solid"; a.label = "EMITTING SOURCE SOLID";
                a.has_number = true; a.number = *source_solid; target->attributes.push_back(std::move(a));
                changed = true;
            } else {
                changed |= !found->has_number || found->number != static_cast<double>(*source_solid);
                found->has_number = true; found->number = *source_solid;
            }
        }
        return changed;
    };
    auto candidate = document_;
    if (!apply(candidate)) return true;
    const auto valid = candidate.validate();
    if (!valid.ok()) { if (error) *error = valid.summary(); return false; }
    record_undo_.push_back({document_, false});
    if (record_undo_.size() > 32) record_undo_.erase(record_undo_.begin());
    record_redo_.clear();
    apply(document_);
    ++record_revision_;
    report_ = rechner::audit_workshop(document_);
    light_update_ = true;
    return true;
}

bool Workshop::undo_record_change() {
    if (record_undo_.empty()) return false;
    const bool invalidate = record_undo_.back().invalidates_geometry;
    record_redo_.push_back({std::move(document_), invalidate});
    document_ = std::move(record_undo_.back().document); record_undo_.pop_back();
    if (invalidate) invalidate_viewport();
    ++record_revision_;
    report_ = rechner::audit_workshop(document_); light_update_ = true;
    return true;
}
bool Workshop::redo_record_change() {
    if (record_redo_.empty()) return false;
    const bool invalidate = record_redo_.back().invalidates_geometry;
    record_undo_.push_back({std::move(document_), invalidate});
    document_ = std::move(record_redo_.back().document); record_redo_.pop_back();
    if (invalidate) invalidate_viewport();
    ++record_revision_;
    report_ = rechner::audit_workshop(document_); light_update_ = true;
    return true;
}

bool Workshop::draw_instance_inspector(std::uint32_t solid) {
    if (solid < viewport_owners_.size() && viewport_owners_[solid].route_id) {
        const auto& owner = viewport_owners_[solid];
        const auto* route = document_.route(owner.route_id);
        ImGui::SeparatorText(owner.bundle_envelope ? "CABLE BUNDLE ENVELOPE" : "ROUTED CABLE");
        if (route) value("NAME", route->name);
        value("RECORDED COLOR", owner.route_color);
        ImGui::Text("OUTER DIAMETER %.3f mm", owner.diameter_mm);
        ImGui::Text("ROUNDED CENTERLINE %.3f mm", owner.centerline_length_mm);
        if (route) if (const auto* stock = document_.definition(route->material_definition))
            copy_link("COPY CABLE PURCHASE LINK", stock->supplier_part.product_url);
        for (auto id : owner.wire_ids) for (const auto& wire : document_.wires) if (wire.id == id) {
            ImGui::TextWrapped("%s: %llu:%s -> %llu:%s", wire.name.c_str(),
                (unsigned long long)wire.from.instance, wire.from.port.c_str(),
                (unsigned long long)wire.to.instance, wire.to.port.c_str());
            value("GAUGE", wire.gauge);
        }
        ImGui::TextWrapped(owner.bundle_envelope ?
            "Bundle envelope only. Conductor packing and pin fan-outs are unresolved." :
            "Recorded route preview. Obstacle clearance and cable manufacturing have not been verified.");
        return false;
    }
    const auto id = solid_instance(solid);
    auto* instance = document_.instance(id);
    auto* definition = instance ? document_.definition(instance->definition_key) : nullptr;
    if (!definition) return false;
    selected_ = id;
    ImGui::SeparatorText("WORKSHOP COMPONENT");
    value("NAME", instance->name); value("PART", definition->supplier_part.sku);
    copy_link("COPY PURCHASE LINK", definition->supplier_part.product_url);
    bool changed = false;
    bool has_emitter = false;
    for (auto& emitter : document_.lights) if (emitter.instance == id) {
        has_emitter = true;
        ImGui::PushID(static_cast<int>(emitter.id));
        bool on = emitter.enabled;
        if (ImGui::Checkbox("LIGHT / DISPLAY ON", &on))
            changed |= set_light(id, on, {}, &status_);
        const auto* state = report_.electrical.light(emitter.id);
        if (state) value("ELECTRICAL", state->detail);
        ImGui::PopID();
    }
    if (has_emitter) {
        const auto source_solid = viewport_owners_[solid].source_solid;
        auto attribute = std::find_if(definition->attributes.begin(), definition->attributes.end(),
            [](const auto& a) { return a.key == "emissive_source_solid"; });
        bool selected_emitter = attribute != definition->attributes.end() && attribute->has_number &&
            attribute->number == static_cast<double>(source_solid);
        if (ImGui::Checkbox("THIS SOLID IS THE EMITTING SURFACE", &selected_emitter)) {
            record_undo_.push_back({document_, false});
            if (record_undo_.size() > 32) record_undo_.erase(record_undo_.begin());
            record_redo_.clear();
            ++record_revision_;
            if (selected_emitter) {
                rechner::Attribute a;
                a.key = "emissive_source_solid"; a.label = "EMITTING SOURCE SOLID";
                a.has_number = true; a.number = source_solid;
                if (attribute == definition->attributes.end()) definition->attributes.push_back(std::move(a));
                else *attribute = std::move(a);
            } else if (attribute != definition->attributes.end()) definition->attributes.erase(attribute);
            changed = true;
        }
        ImGui::TextWrapped("Emission follows the recorded powered state. Save a workshop copy to retain this setting.");
    }
    if (changed) { report_ = rechner::audit_workshop(document_); light_update_ = true; }
    return changed;
}

void Workshop::draw(const alu::AluDoc* frame, const alu::AluCatalog* catalog) {
    if (!visible) return;
    ImGui::SetNextWindowSize(ImVec2(880, 650), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("WORKSHOP — COMPONENTS / WIRING / BOM", &visible)) { ImGui::End(); return; }
    ImGui::TextWrapped("Inspect source records, pins, routed conductors and purchasing evidence.");
    ImGui::SetNextItemWidth(-90);
    ImGui::InputTextWithHint("##workshop-open", "Path to a .carbon-assembly document", open_path_.data(), open_path_.size());
    ImGui::SameLine();
    if (ImGui::Button("OPEN")) {
        std::string error;
        if (!load(open_path_.data(), &error)) status_ = error;
    }
    ImGui::BeginDisabled(!frame || !catalog || frame->empty());
    if (ImGui::Button("SNAPSHOT CURRENT FRAME")) {
        std::string error;
        if (!snapshot_frame(*frame, *catalog, &error)) status_ = error;
    }
    ImGui::EndDisabled();
    if (!status_.empty()) ImGui::TextWrapped("%s", status_.c_str());
    if (!loaded_) { ImGui::End(); return; }
    ImGui::Separator();
    ImGui::Text("%zu COMPONENTS   %zu NETS   %zu ROUTES   %zu MATES", document_.instances.size(),
                document_.nets.size(), document_.routes.size(), document_.mates.size());
    ImGui::BeginDisabled(viewport_job_ != nullptr);
    if (ImGui::Button("SHOW IN VIEWPORT")) request_viewport();
    ImGui::EndDisabled();
    if (viewport_job_) {
        ImGui::SameLine();
        if (ImGui::Button("CANCEL GEOMETRY LOAD")) {
            viewport_job_->cancelled.store(true);
            viewport_job_.reset();
            status_ = "Workshop geometry load cancelled.";
        }
    }
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##workshop-output", "New output path (existing files are preserved)",
                            output_path_.data(), output_path_.size());
    if (ImGui::Button("SAVE COPY")) {
        std::string error;
        status_ = save_copy(output_path_.data(), &error) ? "Saved new workshop document." : error;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(record_undo_.empty());
    if (ImGui::Button("UNDO LIGHT")) undo_record_change();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(record_redo_.empty());
    if (ImGui::Button("REDO LIGHT")) redo_record_change();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("EXPORT BOM CSV")) {
        std::string error;
        const auto path = std::string(output_path_.data()) + ".bom.csv";
        const bool ok = publish_new(path, [&](const std::string& tmp, std::string* e) {
            return rechner::write_rfq_csv(tmp, report_.bom, {}, e);
        }, &error);
        status_ = ok ? "Wrote " + path : error;
    }
    ImGui::SameLine();
    if (ImGui::Button("EXPORT BUILD REVIEW")) {
        std::string error;
        const auto path = std::string(output_path_.data()) + ".review.md";
        const bool ok = publish_new(path, [&](const std::string& tmp, std::string* e) {
            std::ofstream file(tmp);
            file << rechner::workshop_report_markdown(document_, report_);
            file.close();
            if (file.fail() && e) *e = "Could not write the build review.";
            return !file.fail();
        }, &error);
        status_ = ok ? "Wrote " + path : error;
    }
    ImGui::Separator();
    if (ImGui::BeginTabBar("##workshop-tabs")) {
        if (ImGui::BeginTabItem("COMPONENTS / PINS")) { draw_components(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("NETS / ROUTES / JOINTS")) { draw_connections(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("BOM / PRICES")) { draw_bom(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("ISSUES")) { draw_issues(); ImGui::EndTabItem(); }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void Workshop::draw_components() {
    ImGui::BeginChild("##workshop-component-list", ImVec2(245, 0), ImGuiChildFlags_Borders);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(document_.instances.size()));
    while (clipper.Step()) for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
        const auto& instance = document_.instances[static_cast<std::size_t>(index)];
        const auto* definition = document_.definition(instance.definition_key);
        const auto name = instance.name.empty() ? (definition ? definition->name : instance.definition_key) : instance.name;
        ImGui::PushID(index);
        if (ImGui::Selectable(name.c_str(), selected_ == instance.id)) selected_ = instance.id;
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##workshop-component-detail", ImVec2(0, 0));
    const auto* instance = document_.instance(selected_);
    const auto* d = instance ? document_.definition(instance->definition_key) : nullptr;
    if (d) {
        value("COMPONENT", d->name); value("SUPPLIER", d->supplier_part.supplier);
        const bool light_component = d->kind == rechner::ComponentKind::Light || d->light.has_value() ||
            std::any_of(document_.lights.begin(), document_.lights.end(),
                [&](const auto& light) { return light.instance == instance->id; });
        if (light_component) {
            bool enabled = instance->enabled;
            if (ImGui::Checkbox("COMPONENT ENABLED", &enabled)) {
                record_undo_.push_back({document_, false});
                if (record_undo_.size() > 32) record_undo_.erase(record_undo_.begin());
                record_redo_.clear();
                ++record_revision_;
                document_.instance(selected_)->enabled = enabled;
                report_ = rechner::audit_workshop(document_);
                light_update_ = true;
            }
            for (auto& light : document_.lights) if (light.instance == instance->id) {
                ImGui::PushID(static_cast<int>(light.id));
                bool on = light.enabled;
                if (ImGui::Checkbox("LIGHT ON", &on)) set_light(selected_, on, {}, &status_);
                const auto* state = report_.electrical.light(light.id);
                if (state) value("POWER STATE", state->detail);
                ImGui::PopID();
            }
            ImGui::TextDisabled("Emission requires recorded power and an explicit emitting surface.");
        }
        value("ARTICLE", d->supplier_part.sku);
        copy_link("COPY PURCHASE LINK", d->supplier_part.product_url);
        value("SOURCE", d->supplier_part.provenance);
        value("CAD", d->geometry.uri);
        value("SHA256", d->geometry.sha256);
        ImGui::TextWrapped("%s", d->geometry.exact_cad ? "Retained exact CAD source; display geometry may be tessellated." : "Mesh, proxy or unverified CAD provenance.");
        if (instance->cut_length_mm > 0) ImGui::Text("CUT %.3f mm", instance->cut_length_mm);
        for (const auto& a : d->attributes) {
            if (a.has_number) ImGui::TextWrapped("%s: %.6g %s", a.label.c_str(), a.number, a.unit.c_str());
            else value(a.label.empty() ? a.key.c_str() : a.label.c_str(), a.text);
        }
        ImGui::SeparatorText("PINS — LOCAL mm");
        if (d->pins.empty()) ImGui::TextDisabled("No pin definitions recorded.");
        for (const auto& p : d->pins) {
            if (!ImGui::TreeNode((p.pin + "##" + p.port_key).c_str(), "%s  %s  [%s]", p.pin.c_str(), p.signal.c_str(), rechner::to_string(p.direction))) continue;
            if (p.max_voltage > 0) ImGui::Text("LIMIT %.3f V", p.max_voltage);
            else ImGui::TextDisabled("Voltage limit unknown");
            if (p.logic_voltage > 0) ImGui::Text("LOGIC %.3f V", p.logic_voltage);
            const auto* port = document_.port({instance->id, p.port_key});
            if (port) ImGui::Text("XYZ %.3f  %.3f  %.3f", port->local_pose.origin.x, port->local_pose.origin.y, port->local_pose.origin.z);
            ImGui::Text("%s", p.required ? "Required" : "Optional unless a power-role rule requires it");
            for (const auto& net : document_.nets) for (const auto& terminal : net.terminals)
                if (terminal == rechner::PortRef{instance->id, p.port_key}) value("NET", net.name);
            ImGui::TreePop();
        }
    }
    ImGui::EndChild();
}
void Workshop::draw_connections() {
    ImGui::BeginChild("##workshop-connections");
    for (const auto& net : document_.nets) {
        if (!ImGui::TreeNode(("net" + std::to_string(net.id)).c_str(), "NET %s — %zu endpoints", net.name.c_str(), net.terminals.size())) continue;
        value("SIGNAL", net.signal);
        for (const auto& port : net.terminals) ImGui::BulletText("%s", endpoint(document_, port).c_str());
        ImGui::TreePop();
    }
    for (const auto& route : document_.routes) {
        if (!ImGui::TreeNode(("route" + std::to_string(route.id)).c_str(), "ROUTE %s — %.2f mm", route.name.c_str(), rechner::route_length_mm(route))) continue;
        ImGui::Text("OUTER DIAMETER %.3f mm  MIN BEND %.3f mm", route.diameter_mm, route.minimum_bend_radius_mm);
        value("STOCK", route.material_definition);
        ImGui::Text("%s / %zu control points", route.orthogonal ? "ORTHOGONAL" : "FREE ROUTE", route.points.size());
        for (const auto& wire : document_.wires) if (wire.route == route.id)
            ImGui::BulletText("%s: %s -> %s / %s / slack %.2f mm", wire.name.c_str(), endpoint(document_, wire.from).c_str(), endpoint(document_, wire.to).c_str(), wire.gauge.c_str(), wire.slack_mm);
        for (const auto& p : route.points) ImGui::TextDisabled("%.3f  %.3f  %.3f / bend %.3f mm", p.position.x, p.position.y, p.position.z, p.bend_radius_mm);
        ImGui::TreePop();
    }
    for (const auto& mate : document_.mates)
        ImGui::BulletText("MATE %s: %s -> %s [%s]", rechner::to_string(mate.kind), endpoint(document_, mate.a).c_str(), endpoint(document_, mate.b).c_str(), mate.seated ? "seated" : "unseated");
    for (const auto& joint : document_.joints)
        ImGui::BulletText("JOINT %s: %s [%s]", joint.name.c_str(), rechner::to_string(joint.kind), joint.enabled ? "enabled" : "disabled");
    if (document_.nets.empty() && document_.routes.empty() && document_.mates.empty() && document_.joints.empty())
        ImGui::TextWrapped("No electrical connections, routes or joints are recorded in this snapshot.");
    ImGui::EndChild();
}
void Workshop::draw_bom() {
    ImGui::TextWrapped("Dated estimates only. Unknown prices are excluded from totals.");
    for (const auto& total : report_.bom.totals) ImGui::Text("KNOWN TOTAL %.2f %s", total.amount, total.currency.c_str());
    ImGui::BeginChild("##workshop-bom");
    for (std::size_t index = 0; index < report_.bom.lines.size(); ++index) {
        const auto& line = report_.bom.lines[index];
        ImGui::PushID(static_cast<int>(index));
        ImGui::TextWrapped("%s / %s / %s", line.supplier.c_str(), line.sku.c_str(), line.description.c_str());
        ImGui::Text("%.4g %s", line.purchase_quantity, rechner::to_string(line.purchase_unit));
        if (line.cut_length_mm > 0) { ImGui::SameLine(); ImGui::Text("/ CUT %.2f mm", line.cut_length_mm); }
        if (line.price_known) ImGui::Text("%.2f %s / unit = %.2f  observed %s", line.unit_price, line.currency.c_str(), line.line_total, line.price_captured_at_utc.c_str());
        else ImGui::TextDisabled("PRICE UNKNOWN");
        copy_link("COPY PURCHASE LINK", line.product_url);
        ImGui::Separator(); ImGui::PopID();
    }
    ImGui::EndChild();
}
void Workshop::draw_issues() {
    ImGui::TextWrapped("Checks compare recorded ratings and intent. Datasheet extraction, wire collision, bundle packing and fabrication acceptance require further verification.");
    ImGui::BeginChild("##workshop-issues");
    for (const auto& issue : report_.document.issues) issue_row(issue.code, issue.path, issue.message, issue.severity == rechner::IssueSeverity::Error);
    for (const auto& issue : report_.electrical.diagnostics) issue_row(issue.code, issue.path, issue.message, issue.severity == rechner::ElectricalDiagnosticSeverity::Error);
    for (const auto& issue : report_.issues) issue_row(issue.code, issue.path, issue.message, issue.severity == rechner::IssueSeverity::Error);
    for (const auto& issue : report_.bom.issues) issue_row("BOM", "", issue, false);
    ImGui::EndChild();
}
} // namespace photon
