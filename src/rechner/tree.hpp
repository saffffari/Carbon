#pragma once
// The component tree (DESIGN.md "One tree", docs/WORKSHOP.md "Component tree").
//
// One tree, one meaning: a child is carried by its parent. How a component is
// held inside its parent is one word on the component itself (Hold: rigid,
// revolute, slider), so the tree is a kinematic tree and nothing is solved.
// Changing a link's position moves that component and, because poses are
// local to the parent, everything under it.
//
// This file is pure record logic over an AssemblyDocument: no UI, no mesh.
// Every edit either changes the document and returns true, or leaves it
// exactly as it was and says why.
#include "document.hpp"

#include <set>
#include <string>
#include <vector>

namespace photon::rechner {

Pose inverse(const Pose& pose);

const char* hold_word(HoldKind kind); // "RIGID", "REVOLUTE", "SLIDER"
const char* hold_unit(HoldKind kind); // "", "DEG", "MM"

// --- reading the tree --------------------------------------------------------
// Direct children of `parent` in document order. parent == 0 is the assembly.
std::vector<Id> tree_children(const AssemblyDocument& doc, Id parent);
// `node` and everything under it (node == 0: every instance).
std::vector<Id> tree_subtree(const AssemblyDocument& doc, Id node);
// Is `node` the component `ancestor` or somewhere under it? ancestor == 0 is
// the assembly and contains everything.
bool tree_inside(const AssemblyDocument& doc, Id node, Id ancestor);
// From the outermost component down to `node` itself.
std::vector<Id> tree_path(const AssemblyDocument& doc, Id node);
// The direct child of `active` that is `node` or contains it; 0 when `node`
// is not inside `active`. This is what a viewport click selects.
Id tree_step_toward(const AssemblyDocument& doc, Id active, Id node);
// A group has children and nothing of its own to draw.
bool tree_is_group(const AssemblyDocument& doc, Id node);
// The component's name as a row shows it.
std::string tree_label(const AssemblyDocument& doc, Id node);

struct TreeRow {
    Id instance = kInvalidId;  // the component, or the first member of a stack
    std::vector<Id> members;   // one id, or every member of a stack
    std::string stack_key;     // not empty: this row is a stack (closed or its header)
    int depth = 0;
    std::string label;         // "DIFFUSER", "SEAM BRACKET x 12"
    bool group = false;
    bool has_children = false; // a stack header counts its members
    bool open = false;
    bool enabled = true;
    HoldKind hold = HoldKind::Rigid;
    double position = 0.0;
    bool limited = false;
    double lower = 0.0;
    double upper = 0.0;
};

struct TreeView {
    std::set<Id> open;                 // components shown with their children
    std::set<std::string> open_stacks; // stacks shown member by member
    int stack_at = 3;                  // this many alike siblings make a stack
};

// The rows to draw, top to bottom. Siblings of the same definition that are
// all held rigid collapse into one stack row; opening it lists them.
std::vector<TreeRow> tree_rows(const AssemblyDocument& doc, const TreeView& view);

// --- links ---------------------------------------------------------------------
// The link's origin and axis in world coordinates. False for a rigid one.
bool tree_hold_world(const AssemblyDocument& doc, Id node, glm::dvec3* origin, glm::dvec3* axis);

// Declare how `node` is held inside its parent, where it is now: nothing
// moves. For Revolute and Slider the origin and axis are given in world
// coordinates; the position starts at 0 and any limits are dropped.
bool tree_hold(AssemblyDocument* doc, Id node, HoldKind kind, const glm::dvec3& origin_world,
               const glm::dvec3& axis_world, std::string* error = nullptr);
// Turn or slide the component to `position` (degrees or millimetres). A value
// outside the recorded limits is refused, never clamped.
bool tree_set_position(AssemblyDocument* doc, Id node, double position,
                       std::string* error = nullptr);
bool tree_set_limit(AssemblyDocument* doc, Id node, bool limited, double lower, double upper,
                    std::string* error = nullptr);
// Carry `node` by `new_parent` instead (0: the assembly). Nothing moves in
// space. Refused when it would make a component carry its own holder.
bool tree_reparent(AssemblyDocument* doc, Id node, Id new_parent, std::string* error = nullptr);
// Put a rigid component somewhere else, given as a world pose. A component
// that turns or slides is placed by its link, so this refuses it.
bool tree_place(AssemblyDocument* doc, Id node, const Pose& world, std::string* error = nullptr);

} // namespace photon::rechner
