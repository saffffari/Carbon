#pragma once

#include "rechner/workshop_audit.hpp"
#include "rechner/materialize.hpp"
#include "alu/doc.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>

namespace photon {

// A lazy, explicit inspection window for the richer workshop document. The
// model viewport remains owned by App; opening a report never replaces it.
class Workshop {
public:
    bool visible = false;
    ~Workshop();
    void draw(const alu::AluDoc* frame = nullptr, const alu::AluCatalog* catalog = nullptr);
    bool load(const std::string& path, std::string* error = nullptr);
    // The window's status line, and whether a viewport load is still running:
    // automation reads these instead of guessing why nothing was published.
    const std::string& status() const { return status_; }
    bool viewport_pending() const { return static_cast<bool>(viewport_job_); }
    bool snapshot_frame(const alu::AluDoc&, const alu::AluCatalog&, std::string* error = nullptr);
    bool save_copy(const std::string& path, std::string* error = nullptr) const;
    const rechner::WorkshopReport& report() const { return report_; }
    const rechner::AssemblyDocument& document() const { return document_; }
    alu::JValue document_json() const { return document_.to_json(); }
    std::uint64_t record_revision() const { return record_revision_; }
    // The .carbon-assembly these records were loaded from ("" for a snapshot).
    std::string source_path() const { return loaded_ ? std::string(open_path_.data()) : std::string(); }
    bool replace_document(const alu::JValue& document, std::uint64_t expected_revision,
                          std::string* error = nullptr);
    // Explicit handoff only. Root App owns publication, source preservation
    // and revision checks, and must invalidate this binding on geometry edits.
    bool take_viewport(rechner::FlattenedAssembly* result);
    void show_in_viewport() { request_viewport(); }
    rechner::Id solid_instance(std::uint32_t solid) const;
    void select_solid(std::uint32_t solid);
    void invalidate_viewport();
    bool draw_instance_inspector(std::uint32_t solid);
    bool take_light_update(std::vector<glm::vec3>* emission);
    bool set_light(rechner::Id instance, bool enabled,
                   std::optional<std::uint32_t> source_solid = {}, std::string* error = nullptr);
    bool undo_record_change();
    bool redo_record_change();

    // Component-tree edits (DESIGN.md "One tree") change poses, parents and
    // links only: the displayed mesh stays the same parts, so the app moves
    // the geometry itself and the view stays bound. The app validates the
    // candidate and owns undo for these edits.
    void commit_tree(rechner::AssemblyDocument document);
    struct Binding {
        rechner::AssemblyDocument document;
        std::vector<rechner::SolidOwner> owners;
    };
    Binding binding() const { return {document_, viewport_owners_}; }
    void restore_binding(const Binding& binding);
private:
    rechner::AssemblyDocument document_;
    rechner::WorkshopReport report_;
    std::array<char, 4096> open_path_{};
    std::array<char, 4096> output_path_{};
    std::string status_;
    rechner::Id selected_ = rechner::kInvalidId;
    bool loaded_ = false;
    std::string asset_directory_;
    struct ViewportJob;
    std::shared_ptr<ViewportJob> viewport_job_;
    std::vector<rechner::SolidOwner> viewport_owners_;
    bool light_update_ = false;
    struct RecordRevision {
        rechner::AssemblyDocument document;
        bool invalidates_geometry = false;
    };
    std::vector<RecordRevision> record_undo_, record_redo_;
    std::uint64_t record_revision_ = 0;
    void request_viewport();
    std::vector<glm::vec3> viewport_emission() const;
    void set_output_path(const std::string& path);
    void draw_components();
    void draw_connections();
    void draw_bom();
    void draw_issues();
};
} // namespace photon
