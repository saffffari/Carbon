#include "organization.hpp"

#include "item_catalog.hpp"
#include "materialize.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <set>
#include <sstream>
#include <unordered_set>

namespace photon::rechner {

namespace {

std::string normalized(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    std::string out;
    out.reserve(text.size());
    bool space = true;
    for (unsigned char c : text) {
        if (std::isspace(c)) {
            if (!space) out.push_back(' ');
            space = true;
        } else {
            out.push_back(static_cast<char>(c));
            space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool contains_terms(const std::string& blob, const std::string& query) {
    std::istringstream words(normalized(query));
    std::string word;
    while (words >> word)
        if (blob.find(word) == std::string::npos) return false;
    return true;
}

template <typename Invalid>
void make_cycle_safe(std::map<Id, Id>* parents, Invalid invalid) {
    for (auto& [id, parent] : *parents) {
        if (parent == id || (parent != kInvalidId && !parents->contains(parent))) {
            invalid(id);
            parent = kInvalidId;
        }
    }
    for (const auto& [start, ignored] : *parents) {
        (void)ignored;
        std::map<Id, std::size_t> positions;
        std::vector<Id> path;
        Id current = start;
        while (current != kInvalidId) {
            const auto repeated = positions.find(current);
            if (repeated != positions.end()) {
                std::vector<Id> cycle(path.begin() + static_cast<std::ptrdiff_t>(repeated->second),
                                      path.end());
                for (Id id : cycle) invalid(id);
                const Id breaker = *std::min_element(cycle.begin(), cycle.end());
                (*parents)[breaker] = kInvalidId;
                break;
            }
            positions.emplace(current, path.size());
            path.push_back(current);
            current = parents->at(current);
        }
    }
}

std::string instance_label(const ComponentInstance& instance,
                           const ComponentDefinition* definition) {
    if (!instance.name.empty()) return instance.name;
    if (definition && !definition->name.empty()) return definition->name;
    return instance.definition_key.empty() ? "UNNAMED COMPONENT" : instance.definition_key;
}

std::string instance_secondary(const ComponentInstance& instance,
                               const ComponentDefinition* definition,
                               std::uint32_t issues, SemanticLens lens) {
    std::string out;
    if (definition) {
        if (!definition->supplier_part.supplier.empty()) {
            out = definition->supplier_part.supplier;
            if (!definition->supplier_part.sku.empty()) out += " " + definition->supplier_part.sku;
        } else {
            out = definition->key;
        }
    } else {
        out = instance.definition_key;
    }
    if (lens == SemanticLens::Issues && issues) {
        const std::string summary = organization_issue_summary(issues);
        if (!summary.empty()) out += (out.empty() ? "" : " | ") + summary;
    }
    return out;
}

std::string search_blob(const ComponentInstance& instance,
                        const ComponentDefinition* definition) {
    std::string out = instance.name + " " + instance.definition_key;
    if (definition) {
        out += " " + definition->name + " " + definition->key + " " +
               definition->supplier_part.supplier + " " + definition->supplier_part.sku + " " +
               definition->supplier_part.manufacturer + " " +
               definition->supplier_part.manufacturer_part_no;
        for (const std::string& item : definition->category_path) out += " " + item;
        for (const std::string& item : definition->tags) out += " " + item;
        for (const Attribute& item : definition->attributes)
            out += " " + item.key + " " + item.label + " " + item.text;
    }
    for (const Attribute& item : instance.configuration)
        out += " " + item.key + " " + item.label + " " + item.text;
    return normalized(std::move(out));
}

bool mechanical_kind(ComponentKind kind) {
    return kind != ComponentKind::Electrical && kind != ComponentKind::Light;
}

std::string lens_key(SemanticLens lens) {
    return std::string("lens:") + to_string(lens);
}

std::string instance_key(Id id) { return "instance:" + std::to_string(id); }
std::string collection_key(Id id) { return "collection:" + std::to_string(id); }

} // namespace

OrganizationIndex::OrganizationIndex(const AssemblyDocument& document,
                                     OrganizationOverlay overlay)
    : document_(&document) {
    for (const ComponentDefinition& definition : document.definitions)
        definitions_.try_emplace(definition.key, &definition);
    for (const ComponentInstance& instance : document.instances) {
        instances_.try_emplace(instance.id, &instance);
        ownership_parent_.try_emplace(instance.id, instance.parent_instance);
        definition_instances_[instance.definition_key].push_back(instance.id);
    }
    for (const Collection& collection : document.collections) {
        collections_.try_emplace(collection.id, &collection);
        collection_parent_.try_emplace(collection.id, collection.parent);
    }
    for (auto& [key, ids] : definition_instances_) {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    }

    make_cycle_safe(&ownership_parent_, [&](Id id) {
        issues_[id] |= issue_bit(OrganizationIssue::InvalidOwnership);
    });
    std::set<Id> invalid_collections;
    make_cycle_safe(&collection_parent_, [&](Id id) { invalid_collections.insert(id); });

    for (const auto& [id, parent] : ownership_parent_) ownership_children_[parent].push_back(id);
    for (const auto& [id, parent] : collection_parent_) collection_children_[parent].push_back(id);

    auto instance_order = [&](Id a, Id b) {
        const ComponentInstance& ia = *instances_.at(a);
        const ComponentInstance& ib = *instances_.at(b);
        const ComponentDefinition* da = definitions_.contains(ia.definition_key)
                                            ? definitions_.at(ia.definition_key) : nullptr;
        const ComponentDefinition* db = definitions_.contains(ib.definition_key)
                                            ? definitions_.at(ib.definition_key) : nullptr;
        const std::string ak = normalized(instance_label(ia, da));
        const std::string bk = normalized(instance_label(ib, db));
        return ak != bk ? ak < bk : a < b;
    };
    for (auto& [parent, children] : ownership_children_)
        std::sort(children.begin(), children.end(), instance_order);
    auto collection_order = [&](Id a, Id b) {
        const std::string ak = normalized(collections_.at(a)->name);
        const std::string bk = normalized(collections_.at(b)->name);
        return ak != bk ? ak < bk : a < b;
    };
    for (auto& [parent, children] : collection_children_)
        std::sort(children.begin(), children.end(), collection_order);

    std::function<bool(Id)> collection_visible = [&](Id id) -> bool {
        if (id == kInvalidId) return true;
        if (const auto found = collection_visibility_.find(id);
            found != collection_visibility_.end()) return found->second;
        const Collection* collection = collections_.at(id);
        const bool valid = !invalid_collections.contains(id);
        const bool visible = valid && collection->visible && collection_visible(collection_parent_.at(id));
        collection_visibility_[id] = visible;
        return visible;
    };
    for (const auto& [id, collection] : collections_) (void)collection_visible(id);

    for (const auto& [id, instance] : instances_) {
        const ComponentDefinition* definition = definitions_.contains(instance->definition_key)
                                                    ? definitions_.at(instance->definition_key)
                                                    : nullptr;
        if (!definition) {
            issues_[id] |= issue_bit(OrganizationIssue::MissingDefinition);
        } else if (definition->purchasable) {
            if (definition->supplier_part.supplier.empty() || definition->supplier_part.sku.empty())
                issues_[id] |= issue_bit(OrganizationIssue::SupplierIdentityMissing);
            if (!definition->supplier_part.verified)
                issues_[id] |= issue_bit(OrganizationIssue::SupplierUnverified);
            if (definition->prices.empty()) issues_[id] |= issue_bit(OrganizationIssue::PriceMissing);
            if (definition->geometry.uri.empty() && definition->geometry.sha256.empty() &&
                definition->kind != ComponentKind::Profile)
                issues_[id] |= issue_bit(OrganizationIssue::GeometryMissing);
        }
        if (instance->collection != kInvalidId && !collections_.contains(instance->collection))
            issues_[id] |= issue_bit(OrganizationIssue::InvalidCollection);
        if (instance->collection != kInvalidId && invalid_collections.contains(instance->collection))
            issues_[id] |= issue_bit(OrganizationIssue::InvalidCollection);
        if (definition && (definition->kind == ComponentKind::Electrical ||
                           definition->kind == ComponentKind::Light))
            electrical_membership_[id] = true;
        if (definition && definition->kind == ComponentKind::Motion) motion_membership_[id] = true;
        if (definition && definition->purchasable && instance->include_in_bom)
            procurement_membership_[id] = true;
    }

    for (const Mate& mate : document.mates) {
        if (mate.seated) continue;
        issues_[mate.a.instance] |= issue_bit(OrganizationIssue::MateUnseated);
        issues_[mate.b.instance] |= issue_bit(OrganizationIssue::MateUnseated);
    }
    for (const ElectricalNet& net : document.nets)
        for (const PortRef& terminal : net.terminals) electrical_membership_[terminal.instance] = true;
    for (const Wire& wire : document.wires) {
        electrical_membership_[wire.from.instance] = true;
        electrical_membership_[wire.to.instance] = true;
    }
    for (const PowerSource& source : document.power_sources)
        electrical_membership_[source.instance] = true;
    for (const LightEmitter& light : document.lights)
        electrical_membership_[light.instance] = true;
    for (const KinematicJoint& joint : document.joints) {
        motion_membership_[joint.parent_instance] = true;
        motion_membership_[joint.child_instance] = true;
        if (joint.limit.enabled &&
            (joint.position < joint.limit.lower || joint.position > joint.limit.upper))
            issues_[joint.child_instance] |= issue_bit(OrganizationIssue::JointOutsideLimit);
    }
    for (const ProcurementRecord& record : document.procurement)
        if (record.instance != kInvalidId) procurement_membership_[record.instance] = true;
    for (const LightEvaluation& light : document.evaluate_lights()) {
        if (light.state == LightPowerState::On || light.state == LightPowerState::Off) continue;
        const auto found = std::find_if(document.lights.begin(), document.lights.end(),
                                       [&](const LightEmitter& item) { return item.id == light.emitter; });
        if (found != document.lights.end())
            issues_[found->instance] |= issue_bit(OrganizationIssue::ElectricalFault);
    }
    for (const auto& [id, flags] : overlay.instance_issues) issues_[id] |= flags;

    std::function<bool(Id)> instance_visible = [&](Id id) -> bool {
        if (const auto found = instance_visibility_.find(id);
            found != instance_visibility_.end()) return found->second;
        const ComponentInstance* instance = instances_.at(id);
        bool visible = instance->enabled &&
                       !(issues_[id] & issue_bit(OrganizationIssue::InvalidOwnership));
        const Id parent = ownership_parent_.at(id);
        if (parent != kInvalidId) visible = visible && instance_visible(parent);
        if (instance->collection != kInvalidId) {
            if (!collections_.contains(instance->collection)) visible = false;
            else visible = visible && collection_visibility_.at(instance->collection);
        }
        instance_visibility_[id] = visible;
        return visible;
    };
    for (const auto& [id, instance] : instances_) (void)instance_visible(id);
}

bool OrganizationIndex::collection_effective_visible(Id id) const {
    if (id == kInvalidId) return true;
    const auto found = collection_visibility_.find(id);
    return found != collection_visibility_.end() && found->second;
}

bool OrganizationIndex::instance_effective_visible(Id id) const {
    const auto found = instance_visibility_.find(id);
    return found != instance_visibility_.end() && found->second;
}

std::uint32_t OrganizationIndex::instance_issues(Id id) const {
    const auto found = issues_.find(id);
    return found == issues_.end() ? 0 : found->second;
}

std::vector<Id> OrganizationIndex::instances_for_definition(const std::string& key) const {
    const auto found = definition_instances_.find(key);
    return found == definition_instances_.end() ? std::vector<Id>{} : found->second;
}

std::vector<DefinitionResultMapping>
OrganizationIndex::map_definition_results(std::span<const std::string> keys) const {
    std::vector<DefinitionResultMapping> out;
    out.reserve(keys.size());
    for (std::size_t i = 0; i < keys.size(); ++i)
        out.push_back({i, keys[i], instances_for_definition(keys[i])});
    return out;
}

OrganizationWindow OrganizationIndex::flatten(const OrganizationQuery& query) const {
    OrganizationWindow window;
    window.offset = query.offset;
    window.limit = std::min<std::size_t>(query.limit, 1000);
    window.rows.reserve(window.limit);
    const std::unordered_set<std::string> collapsed(query.collapsed_keys.begin(),
                                                    query.collapsed_keys.end());
    auto emit = [&](OrganizationRow row) {
        row.ordinal = window.total_rows;
        if (window.total_rows >= window.offset && window.rows.size() < window.limit)
            window.rows.push_back(std::move(row));
        ++window.total_rows;
    };

    std::set<std::string> definition_filter(query.filter.definition_keys.begin(),
                                            query.filter.definition_keys.end());
    auto lens_member = [&](Id id, const ComponentDefinition* definition) {
        switch (query.lens) {
            case SemanticLens::Assembly: return true;
            case SemanticLens::Mechanical:
                return definition && mechanical_kind(definition->kind);
            case SemanticLens::Electrical:
                return electrical_membership_.contains(id) && electrical_membership_.at(id);
            case SemanticLens::Motion:
                return motion_membership_.contains(id) && motion_membership_.at(id);
            case SemanticLens::Procurement:
                return procurement_membership_.contains(id) && procurement_membership_.at(id);
            case SemanticLens::Issues: return instance_issues(id) != 0;
        }
        return false;
    };
    auto matches = [&](Id id) {
        const ComponentInstance& instance = *instances_.at(id);
        const ComponentDefinition* definition = definitions_.contains(instance.definition_key)
                                                    ? definitions_.at(instance.definition_key)
                                                    : nullptr;
        if (!lens_member(id, definition)) return false;
        if (query.filter.visible_only && !instance_effective_visible(id)) return false;
        if (!definition_filter.empty() && !definition_filter.contains(instance.definition_key))
            return false;
        if (query.filter.component_kind &&
            (!definition || definition->kind != *query.filter.component_kind))
            return false;
        if (!query.filter.supplier.empty() &&
            (!definition || normalized(definition->supplier_part.supplier) !=
                                normalized(query.filter.supplier)))
            return false;
        if (query.filter.issue_mask_any &&
            !(instance_issues(id) & query.filter.issue_mask_any))
            return false;
        return contains_terms(search_blob(instance, definition), query.filter.text);
    };

    std::set<Id> direct;
    for (const auto& [id, instance] : instances_)
        if (matches(id)) direct.insert(id);

    const std::string root_key = lens_key(query.lens);
    const bool root_expanded = !collapsed.contains(root_key);
    OrganizationRow root;
    root.stable_key = root_key;
    root.kind = OrganizationRowKind::LensRoot;
    root.lens = query.lens;
    root.label = to_string(query.lens);
    root.has_children = !direct.empty();
    root.expanded = root_expanded;
    emit(std::move(root));
    if (!root_expanded || direct.empty()) return window;

    auto make_instance_row = [&](Id id, int depth, bool is_direct, bool has_children) {
        const ComponentInstance& instance = *instances_.at(id);
        const ComponentDefinition* definition = definitions_.contains(instance.definition_key)
                                                    ? definitions_.at(instance.definition_key)
                                                    : nullptr;
        OrganizationRow row;
        row.stable_key = instance_key(id);
        row.kind = OrganizationRowKind::Instance;
        row.lens = query.lens;
        row.depth = depth;
        row.instance_id = id;
        row.collection_id = instance.collection;
        row.definition_key = instance.definition_key;
        row.label = instance_label(instance, definition);
        row.issues = instance_issues(id);
        row.secondary = instance_secondary(instance, definition, row.issues, query.lens);
        row.effective_visible = instance_effective_visible(id);
        row.direct_match = is_direct;
        row.context_only = !is_direct;
        row.has_children = has_children;
        row.expanded = !collapsed.contains(row.stable_key);
        return row;
    };

    if (query.lens == SemanticLens::Assembly) {
        std::set<Id> included = direct;
        for (Id id : direct) {
            Id current = ownership_parent_.at(id);
            while (current != kInvalidId && included.insert(current).second)
                current = ownership_parent_.at(current);
        }
        std::function<void(Id, int)> visit = [&](Id id, int depth) {
            std::vector<Id> children;
            if (const auto found = ownership_children_.find(id);
                found != ownership_children_.end())
                for (Id child : found->second)
                    if (included.contains(child)) children.push_back(child);
            OrganizationRow row = make_instance_row(id, depth, direct.contains(id), !children.empty());
            const bool expanded = row.expanded;
            emit(std::move(row));
            if (expanded)
                for (Id child : children) visit(child, depth + 1);
        };
        const auto roots = ownership_children_.find(kInvalidId);
        if (roots != ownership_children_.end())
            for (Id id : roots->second)
                if (included.contains(id)) visit(id, 1);
        return window;
    }

    std::map<Id, std::vector<Id>> members;
    std::vector<Id> uncollected;
    std::set<Id> included_collections;
    for (Id id : direct) {
        const Id collection = instances_.at(id)->collection;
        if (collection == kInvalidId || !collections_.contains(collection)) {
            uncollected.push_back(id);
            continue;
        }
        members[collection].push_back(id);
        Id current = collection;
        while (current != kInvalidId && included_collections.insert(current).second)
            current = collection_parent_.at(current);
    }
    auto instance_order = [&](Id a, Id b) {
        const ComponentInstance& ia = *instances_.at(a);
        const ComponentInstance& ib = *instances_.at(b);
        const ComponentDefinition* da = definitions_.contains(ia.definition_key)
                                            ? definitions_.at(ia.definition_key) : nullptr;
        const ComponentDefinition* db = definitions_.contains(ib.definition_key)
                                            ? definitions_.at(ib.definition_key) : nullptr;
        const std::string ak = normalized(instance_label(ia, da));
        const std::string bk = normalized(instance_label(ib, db));
        return ak != bk ? ak < bk : a < b;
    };
    for (auto& [collection, ids] : members) std::sort(ids.begin(), ids.end(), instance_order);
    std::sort(uncollected.begin(), uncollected.end(), instance_order);

    std::function<void(Id, int)> visit_collection = [&](Id id, int depth) {
        std::vector<Id> child_collections;
        if (const auto found = collection_children_.find(id);
            found != collection_children_.end())
            for (Id child : found->second)
                if (included_collections.contains(child)) child_collections.push_back(child);
        const std::vector<Id>& direct_members = members[id];
        OrganizationRow row;
        row.stable_key = collection_key(id);
        row.kind = OrganizationRowKind::Collection;
        row.lens = query.lens;
        row.depth = depth;
        row.collection_id = id;
        row.label = collections_.at(id)->name.empty() ? "UNNAMED COLLECTION" : collections_.at(id)->name;
        row.secondary = collections_.at(id)->semantic_role;
        row.effective_visible = collection_effective_visible(id);
        row.has_children = !child_collections.empty() || !direct_members.empty();
        row.expanded = !collapsed.contains(row.stable_key);
        const bool expanded = row.expanded;
        emit(std::move(row));
        if (!expanded) return;
        for (Id child : child_collections) visit_collection(child, depth + 1);
        for (Id instance : direct_members) emit(make_instance_row(instance, depth + 1, true, false));
    };
    const auto collection_roots = collection_children_.find(kInvalidId);
    if (collection_roots != collection_children_.end())
        for (Id id : collection_roots->second)
            if (included_collections.contains(id)) visit_collection(id, 1);
    if (!uncollected.empty()) {
        OrganizationRow group;
        group.stable_key = std::string("lens:") + to_string(query.lens) + ":uncollected";
        group.kind = OrganizationRowKind::Collection;
        group.lens = query.lens;
        group.depth = 1;
        group.label = "UNCOLLECTED";
        group.has_children = true;
        group.expanded = !collapsed.contains(group.stable_key);
        const bool expanded = group.expanded;
        emit(std::move(group));
        if (expanded)
            for (Id id : uncollected) emit(make_instance_row(id, 2, true, false));
    }
    return window;
}

OrganizationOverlay organization_overlay_from_render_plan(const RenderPlan& plan) {
    OrganizationOverlay out;
    for (const RenderInstancePlan& instance : plan.instances) {
        std::uint32_t issue = 0;
        switch (instance.state) {
            case InstanceRenderState::MissingDefinition:
                issue = issue_bit(OrganizationIssue::MissingDefinition); break;
            case InstanceRenderState::InvalidHierarchy:
                issue = issue_bit(OrganizationIssue::InvalidOwnership); break;
            case InstanceRenderState::InvalidCollection:
                issue = issue_bit(OrganizationIssue::InvalidCollection); break;
            case InstanceRenderState::MissingAsset:
                issue = issue_bit(OrganizationIssue::GeometryMissing); break;
            case InstanceRenderState::AssetLoadFailed:
            case InstanceRenderState::InvalidGeometry:
            case InstanceRenderState::InvalidTransform:
            case InstanceRenderState::NonUniformScaleRejected:
                issue = issue_bit(OrganizationIssue::RenderUnavailable); break;
            case InstanceRenderState::Ready:
            case InstanceRenderState::Disabled:
            case InstanceRenderState::Hidden:
            case InstanceRenderState::AssetDeferred: break;
        }
        out.instance_issues[instance.instance_id] |= issue;
    }
    return out;
}

std::vector<DefinitionResultMapping>
map_item_catalog_results(const OrganizationIndex& index,
                         const std::vector<item24::CatalogItem>& rows) {
    std::vector<std::string> keys;
    keys.reserve(rows.size());
    for (const item24::CatalogItem& row : rows) keys.push_back(row.definition_id);
    return index.map_definition_results(keys);
}

const char* to_string(SemanticLens lens) {
    switch (lens) {
        case SemanticLens::Assembly: return "ASSEMBLY";
        case SemanticLens::Mechanical: return "MECHANICAL";
        case SemanticLens::Electrical: return "ELECTRICAL";
        case SemanticLens::Motion: return "MOTION";
        case SemanticLens::Procurement: return "PROCUREMENT";
        case SemanticLens::Issues: return "ISSUES";
    }
    return "UNKNOWN";
}

std::string organization_issue_summary(std::uint32_t issues) {
    struct Label { OrganizationIssue issue; const char* text; };
    static constexpr Label labels[] = {
        {OrganizationIssue::MissingDefinition, "MISSING DEFINITION"},
        {OrganizationIssue::InvalidOwnership, "INVALID OWNERSHIP"},
        {OrganizationIssue::InvalidCollection, "INVALID COLLECTION"},
        {OrganizationIssue::SupplierIdentityMissing, "MISSING SUPPLIER ID"},
        {OrganizationIssue::SupplierUnverified, "UNVERIFIED SUPPLIER"},
        {OrganizationIssue::GeometryMissing, "MISSING GEOMETRY"},
        {OrganizationIssue::PriceMissing, "MISSING PRICE"},
        {OrganizationIssue::MateUnseated, "UNSEATED MATE"},
        {OrganizationIssue::ElectricalFault, "ELECTRICAL ISSUE"},
        {OrganizationIssue::JointOutsideLimit, "JOINT OUTSIDE LIMIT"},
        {OrganizationIssue::RenderUnavailable, "RENDER ASSET UNAVAILABLE"},
    };
    std::string out;
    for (const Label& label : labels) {
        if (!(issues & issue_bit(label.issue))) continue;
        if (!out.empty()) out += ", ";
        out += label.text;
    }
    return out;
}

} // namespace photon::rechner
