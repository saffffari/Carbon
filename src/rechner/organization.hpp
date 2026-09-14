#pragma once
// Deterministic, UI-neutral organization projection for Rechner documents.
//
// ComponentInstance::id is the sole component identity.  The ASSEMBLY lens
// displays its canonical parent_instance ownership tree; other lenses are
// filtered projections of those same IDs and never create duplicate objects.
// Flattening is windowed for virtualized object-tree widgets and remains stable
// when document vectors are reordered.

#include "document.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace photon::item24 { struct CatalogItem; }

namespace photon::rechner {

struct RenderPlan;

enum class SemanticLens : std::uint8_t {
    Assembly,
    Mechanical,
    Electrical,
    Motion,
    Procurement,
    Issues,
};

enum class OrganizationRowKind : std::uint8_t { LensRoot, Collection, Instance };

enum class OrganizationIssue : std::uint32_t {
    None = 0,
    MissingDefinition = 1u << 0,
    InvalidOwnership = 1u << 1,
    InvalidCollection = 1u << 2,
    SupplierIdentityMissing = 1u << 3,
    SupplierUnverified = 1u << 4,
    GeometryMissing = 1u << 5,
    PriceMissing = 1u << 6,
    MateUnseated = 1u << 7,
    ElectricalFault = 1u << 8,
    JointOutsideLimit = 1u << 9,
    RenderUnavailable = 1u << 10,
};

constexpr std::uint32_t issue_bit(OrganizationIssue issue) {
    return static_cast<std::uint32_t>(issue);
}

struct OrganizationOverlay {
    // Additional instance diagnostics from bounded subsystems such as the
    // shared-asset RenderPlan. Values are OrganizationIssue bitmasks.
    std::map<Id, std::uint32_t> instance_issues;
};

struct OrganizationFilter {
    std::string text;
    std::string supplier;
    std::optional<ComponentKind> component_kind;
    // Empty means all. Non-empty maps browser/catalog result definitions to
    // already-placed canonical instances without copying those instances.
    std::vector<std::string> definition_keys;
    std::uint32_t issue_mask_any = 0;
    bool visible_only = false;
};

struct OrganizationQuery {
    SemanticLens lens = SemanticLens::Assembly;
    OrganizationFilter filter;
    // Stable row keys whose children are hidden. Unknown keys are ignored.
    std::vector<std::string> collapsed_keys;
    std::size_t offset = 0;
    std::size_t limit = 100;
};

struct OrganizationRow {
    std::size_t ordinal = 0;
    std::string stable_key;
    OrganizationRowKind kind = OrganizationRowKind::Instance;
    SemanticLens lens = SemanticLens::Assembly;
    int depth = 0;
    Id instance_id = kInvalidId;
    Id collection_id = kInvalidId;
    std::string definition_key;
    std::string label;
    std::string secondary;
    std::uint32_t issues = 0;
    bool effective_visible = true;
    bool direct_match = true;
    bool context_only = false;
    bool has_children = false;
    bool expanded = true;
};

struct OrganizationWindow {
    std::size_t total_rows = 0;
    std::size_t offset = 0;
    std::size_t limit = 0;
    std::vector<OrganizationRow> rows;
};

struct DefinitionResultMapping {
    std::size_t result_index = 0;
    std::string definition_key;
    std::vector<Id> instance_ids; // ascending canonical IDs
};

// Snapshot index: `document` must outlive the index and remain structurally
// unchanged. Rebuild after an assembly commit; pointer previews never mutate it.
class OrganizationIndex {
public:
    explicit OrganizationIndex(const AssemblyDocument& document,
                               OrganizationOverlay overlay = {});

    OrganizationWindow flatten(const OrganizationQuery& query) const;
    bool collection_effective_visible(Id collection_id) const;
    bool instance_effective_visible(Id instance_id) const;
    std::uint32_t instance_issues(Id instance_id) const;
    std::vector<Id> instances_for_definition(const std::string& definition_key) const;
    std::vector<DefinitionResultMapping>
    map_definition_results(std::span<const std::string> definition_keys) const;

private:
    const AssemblyDocument* document_ = nullptr;
    std::map<Id, const ComponentInstance*> instances_;
    std::map<std::string, const ComponentDefinition*> definitions_;
    std::map<Id, const Collection*> collections_;
    std::map<Id, Id> ownership_parent_;   // cycle-safe display projection
    std::map<Id, std::vector<Id>> ownership_children_;
    std::map<Id, Id> collection_parent_;  // cycle-safe display projection
    std::map<Id, std::vector<Id>> collection_children_;
    std::map<Id, bool> collection_visibility_;
    std::map<Id, bool> instance_visibility_;
    std::map<Id, std::uint32_t> issues_;
    std::map<std::string, std::vector<Id>> definition_instances_;
    std::map<Id, bool> electrical_membership_;
    std::map<Id, bool> motion_membership_;
    std::map<Id, bool> procurement_membership_;
};

OrganizationOverlay organization_overlay_from_render_plan(const RenderPlan& plan);

std::vector<DefinitionResultMapping>
map_item_catalog_results(const OrganizationIndex& index,
                         const std::vector<item24::CatalogItem>& rows);

const char* to_string(SemanticLens lens);
std::string organization_issue_summary(std::uint32_t issues);

} // namespace photon::rechner
