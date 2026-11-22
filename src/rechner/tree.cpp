#include "tree.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace photon::rechner {

namespace {

bool fail(std::string* error, const std::string& why) {
    if (error) *error = why;
    return false;
}

ComponentInstance* find(AssemblyDocument* doc, Id id) {
    for (ComponentInstance& item : doc->instances)
        if (item.id == id) return &item;
    return nullptr;
}

// World pose of the frame a component's pose is local to.
bool parent_world(const AssemblyDocument& doc, Id parent, Pose* out, std::string* error) {
    *out = Pose{};
    if (parent == kInvalidId) return true;
    return doc.world_pose(parent, out, error);
}

std::string number(double value) {
    char text[48];
    std::snprintf(text, sizeof text, "%.6g", value);
    return text;
}

// "SEAM BRACKET BOTTOM-LEFT y170", "SEAM BRACKET TOP-RIGHT y280" -> "SEAM BRACKET".
std::string common_stem(const std::vector<std::string>& names) {
    if (names.empty()) return {};
    std::string stem = names.front();
    for (const std::string& name : names) {
        size_t n = 0;
        while (n < stem.size() && n < name.size() && stem[n] == name[n]) ++n;
        stem.resize(n);
    }
    // Cut back to a whole word unless every name is the stem itself.
    const bool whole = std::all_of(names.begin(), names.end(), [&](const std::string& name) {
        return name.size() == stem.size() || name[stem.size()] == ' ';
    });
    if (!whole) {
        const size_t space = stem.find_last_of(' ');
        stem.resize(space == std::string::npos ? 0 : space);
    }
    while (!stem.empty() && (stem.back() == ' ' || stem.back() == '-' || stem.back() == '_'))
        stem.pop_back();
    return stem;
}

} // namespace

Pose inverse(const Pose& pose) {
    Pose out;
    out.orientation = glm::conjugate(pose.orientation);
    out.origin = -(out.orientation * pose.origin);
    return out;
}

const char* hold_word(HoldKind kind) {
    switch (kind) {
        case HoldKind::Rigid: return "RIGID";
        case HoldKind::Revolute: return "REVOLUTE";
        case HoldKind::Slider: return "SLIDER";
    }
    return "RIGID";
}

const char* hold_unit(HoldKind kind) {
    switch (kind) {
        case HoldKind::Rigid: return "";
        case HoldKind::Revolute: return "DEG";
        case HoldKind::Slider: return "MM";
    }
    return "";
}

std::vector<Id> tree_children(const AssemblyDocument& doc, Id parent) {
    std::vector<Id> out;
    for (const ComponentInstance& item : doc.instances)
        if (item.parent_instance == parent) out.push_back(item.id);
    return out;
}

std::vector<Id> tree_subtree(const AssemblyDocument& doc, Id node) {
    std::vector<Id> out;
    if (node != kInvalidId) {
        if (!doc.instance(node)) return out;
        out.push_back(node);
    }
    // Breadth first; a malformed cycle cannot loop because ids are visited once.
    std::set<Id> seen(out.begin(), out.end());
    std::vector<Id> frontier{node};
    while (!frontier.empty()) {
        std::vector<Id> next;
        for (const ComponentInstance& item : doc.instances) {
            if (seen.contains(item.id)) continue;
            if (std::find(frontier.begin(), frontier.end(), item.parent_instance) == frontier.end())
                continue;
            seen.insert(item.id);
            out.push_back(item.id);
            next.push_back(item.id);
        }
        frontier = std::move(next);
    }
    return out;
}

bool tree_inside(const AssemblyDocument& doc, Id node, Id ancestor) {
    if (ancestor == kInvalidId) return doc.instance(node) != nullptr;
    std::set<Id> seen;
    for (Id at = node; at != kInvalidId;) {
        if (at == ancestor) return true;
        if (!seen.insert(at).second) return false;
        const ComponentInstance* item = doc.instance(at);
        if (!item) return false;
        at = item->parent_instance;
    }
    return false;
}

std::vector<Id> tree_path(const AssemblyDocument& doc, Id node) {
    std::vector<Id> out;
    std::set<Id> seen;
    for (Id at = node; at != kInvalidId;) {
        const ComponentInstance* item = doc.instance(at);
        if (!item || !seen.insert(at).second) break;
        out.push_back(at);
        at = item->parent_instance;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

Id tree_step_toward(const AssemblyDocument& doc, Id active, Id node) {
    std::set<Id> seen;
    for (Id at = node; at != kInvalidId;) {
        const ComponentInstance* item = doc.instance(at);
        if (!item || !seen.insert(at).second) return kInvalidId;
        if (item->parent_instance == active) return at;
        at = item->parent_instance;
    }
    return kInvalidId;
}

bool tree_is_group(const AssemblyDocument& doc, Id node) {
    const ComponentInstance* item = doc.instance(node);
    if (!item) return false;
    const ComponentDefinition* definition = doc.definition(item->definition_key);
    return definition && definition->geometry.uri.empty() &&
           std::any_of(doc.instances.begin(), doc.instances.end(),
                       [&](const ComponentInstance& other) { return other.parent_instance == node; });
}

std::string tree_label(const AssemblyDocument& doc, Id node) {
    const ComponentInstance* item = doc.instance(node);
    if (!item) return {};
    if (!item->name.empty()) return item->name;
    const ComponentDefinition* definition = doc.definition(item->definition_key);
    if (definition && !definition->name.empty()) return definition->name;
    return "COMPONENT " + std::to_string(node);
}

std::vector<TreeRow> tree_rows(const AssemblyDocument& doc, const TreeView& view) {
    // parent -> children, in document order.
    std::map<Id, std::vector<const ComponentInstance*>> below;
    for (const ComponentInstance& item : doc.instances) below[item.parent_instance].push_back(&item);

    std::vector<TreeRow> rows;
    std::set<Id> walking; // guards a malformed cycle
    const auto single = [&](const ComponentInstance& item, int depth) {
        TreeRow row;
        row.instance = item.id;
        row.members = {item.id};
        row.depth = depth;
        row.label = tree_label(doc, item.id);
        row.has_children = below.contains(item.id);
        row.group = tree_is_group(doc, item.id);
        row.open = row.has_children && view.open.contains(item.id);
        row.enabled = item.enabled;
        row.hold = item.hold.kind;
        row.position = item.hold.position;
        row.limited = item.hold.limited;
        row.lower = item.hold.lower;
        row.upper = item.hold.upper;
        return row;
    };
    const auto walk = [&](const auto& self, Id parent, int depth) -> void {
        const auto found = below.find(parent);
        if (found == below.end()) return;
        const std::vector<const ComponentInstance*>& siblings = found->second;
        // Alike siblings: same definition, all held rigid.
        std::map<std::string, std::vector<const ComponentInstance*>> alike;
        for (const ComponentInstance* item : siblings)
            if (item->hold.kind == HoldKind::Rigid) alike[item->definition_key].push_back(item);
        std::set<Id> stacked;
        for (const ComponentInstance* item : siblings) {
            if (stacked.contains(item->id)) continue;
            const auto group = alike.find(item->definition_key);
            const bool stack = item->hold.kind == HoldKind::Rigid && group != alike.end() &&
                               (int)group->second.size() >= std::max(2, view.stack_at);
            if (!stack) {
                TreeRow row = single(*item, depth);
                const bool descend = row.open && walking.insert(item->id).second;
                rows.push_back(std::move(row));
                if (descend) {
                    self(self, item->id, depth + 1);
                    walking.erase(item->id);
                }
                continue;
            }
            TreeRow row;
            row.instance = item->id;
            row.depth = depth;
            row.stack_key = std::to_string(parent) + "/" + item->definition_key;
            std::vector<std::string> names;
            for (const ComponentInstance* member : group->second) {
                row.members.push_back(member->id);
                stacked.insert(member->id);
                names.push_back(tree_label(doc, member->id));
                row.enabled = row.enabled && member->enabled;
            }
            std::string stem = common_stem(names);
            if (stem.size() < 3) {
                const ComponentDefinition* definition = doc.definition(item->definition_key);
                stem = definition && !definition->name.empty() ? definition->name : names.front();
            }
            row.label = stem + " x " + std::to_string(row.members.size());
            row.has_children = true;
            row.open = view.open_stacks.contains(row.stack_key);
            const bool open = row.open;
            const std::vector<const ComponentInstance*> members = group->second;
            rows.push_back(std::move(row));
            if (!open) continue;
            for (const ComponentInstance* member : members) {
                TreeRow inner = single(*member, depth + 1);
                const bool descend = inner.open && walking.insert(member->id).second;
                rows.push_back(std::move(inner));
                if (descend) {
                    self(self, member->id, depth + 2);
                    walking.erase(member->id);
                }
            }
        }
    };
    walk(walk, kInvalidId, 0);
    return rows;
}

bool tree_hold_world(const AssemblyDocument& doc, Id node, glm::dvec3* origin, glm::dvec3* axis) {
    const ComponentInstance* item = doc.instance(node);
    if (!item || item->hold.kind == HoldKind::Rigid) return false;
    Pose parent;
    if (!parent_world(doc, item->parent_instance, &parent, nullptr)) return false;
    if (origin) *origin = transform_point(parent, item->hold.origin);
    if (axis) *axis = glm::normalize(parent.orientation * item->hold.axis);
    return true;
}

bool tree_hold(AssemblyDocument* doc, Id node, HoldKind kind, const glm::dvec3& origin_world,
               const glm::dvec3& axis_world, std::string* error) {
    ComponentInstance* item = doc ? find(doc, node) : nullptr;
    if (!item) return fail(error, "NO SUCH COMPONENT");
    if (kind == HoldKind::Rigid) {
        item->hold = Hold{};
        return true;
    }
    const double length = glm::length(axis_world);
    if (!std::isfinite(length) || length < 1e-9 || !std::isfinite(origin_world.x) ||
        !std::isfinite(origin_world.y) || !std::isfinite(origin_world.z))
        return fail(error, "THE LINK NEEDS A POINT AND A DIRECTION");
    Pose parent;
    std::string why;
    if (!parent_world(*doc, item->parent_instance, &parent, &why)) return fail(error, why);
    const Pose to_parent = inverse(parent);
    Hold hold;
    hold.kind = kind;
    hold.origin = transform_point(to_parent, origin_world);
    hold.axis = glm::normalize(to_parent.orientation * (axis_world / length));
    item->hold = hold;
    return true;
}

bool tree_set_position(AssemblyDocument* doc, Id node, double position, std::string* error) {
    ComponentInstance* item = doc ? find(doc, node) : nullptr;
    if (!item) return fail(error, "NO SUCH COMPONENT");
    Hold& hold = item->hold;
    if (hold.kind == HoldKind::Rigid) return fail(error, "IT IS HELD RIGID");
    if (!std::isfinite(position)) return fail(error, "NOT A NUMBER");
    if (hold.limited && (position < hold.lower - 1e-9 || position > hold.upper + 1e-9))
        return fail(error, "OUTSIDE ITS LIMITS " + number(hold.lower) + " TO " + number(hold.upper));
    const double delta = position - hold.position;
    const glm::dvec3 axis = glm::normalize(hold.axis);
    if (hold.kind == HoldKind::Slider) {
        item->pose.origin += axis * delta;
    } else {
        const glm::dquat turn = glm::angleAxis(glm::radians(delta), axis);
        item->pose.origin = hold.origin + turn * (item->pose.origin - hold.origin);
        item->pose.orientation = glm::normalize(turn * item->pose.orientation);
    }
    hold.position = position;
    return true;
}

bool tree_set_limit(AssemblyDocument* doc, Id node, bool limited, double lower, double upper,
                    std::string* error) {
    ComponentInstance* item = doc ? find(doc, node) : nullptr;
    if (!item) return fail(error, "NO SUCH COMPONENT");
    Hold& hold = item->hold;
    if (hold.kind == HoldKind::Rigid) return fail(error, "IT IS HELD RIGID");
    if (!limited) {
        hold.limited = false;
        hold.lower = hold.upper = 0.0;
        return true;
    }
    if (!std::isfinite(lower) || !std::isfinite(upper) || lower > upper)
        return fail(error, "LIMITS NEED A LOWER AND AN UPPER VALUE");
    if (hold.position < lower - 1e-9 || hold.position > upper + 1e-9)
        return fail(error, "IT SITS AT " + number(hold.position) + ", OUTSIDE THAT RANGE");
    hold.limited = true;
    hold.lower = lower;
    hold.upper = upper;
    return true;
}

bool tree_reparent(AssemblyDocument* doc, Id node, Id new_parent, std::string* error) {
    ComponentInstance* item = doc ? find(doc, node) : nullptr;
    if (!item) return fail(error, "NO SUCH COMPONENT");
    if (new_parent != kInvalidId && !doc->instance(new_parent))
        return fail(error, "NO SUCH HOLDER");
    if (new_parent == node || (new_parent != kInvalidId && tree_inside(*doc, new_parent, node)))
        return fail(error, "A PART CANNOT BE HELD BY SOMETHING IT CARRIES");
    if (item->parent_instance == new_parent) return true;
    std::string why;
    Pose world, old_parent, target;
    if (!doc->world_pose(node, &world, &why) ||
        !parent_world(*doc, item->parent_instance, &old_parent, &why) ||
        !parent_world(*doc, new_parent, &target, &why))
        return fail(error, why);
    const Pose to_target = inverse(target);
    if (item->hold.kind != HoldKind::Rigid) {
        // The link stays where it is in space; only its home frame changes.
        const glm::dvec3 origin = transform_point(old_parent, item->hold.origin);
        const glm::dvec3 axis = old_parent.orientation * item->hold.axis;
        item->hold.origin = transform_point(to_target, origin);
        item->hold.axis = glm::normalize(to_target.orientation * axis);
    }
    item->pose = compose(to_target, world);
    item->pose.orientation = glm::normalize(item->pose.orientation);
    item->parent_instance = new_parent;
    return true;
}

bool tree_place(AssemblyDocument* doc, Id node, const Pose& world, std::string* error) {
    ComponentInstance* item = doc ? find(doc, node) : nullptr;
    if (!item) return fail(error, "NO SUCH COMPONENT");
    if (item->hold.kind != HoldKind::Rigid)
        return fail(error, std::string("IT IS A ") + hold_word(item->hold.kind) +
                               ": TYPE A VALUE, OR HOLD IT RIGID TO PLACE IT");
    Pose parent;
    std::string why;
    if (!parent_world(*doc, item->parent_instance, &parent, &why)) return fail(error, why);
    item->pose = compose(inverse(parent), world);
    item->pose.orientation = glm::normalize(item->pose.orientation);
    return true;
}

} // namespace photon::rechner
