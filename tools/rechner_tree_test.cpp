// Headless self-test of the component tree (DESIGN.md "One tree"): reading the
// tree, stacks, typed links evaluated as a kinematic tree, reparenting that
// moves nothing, and the record round trip.
#include "rechner/materialize.hpp"
#include "rechner/tree.hpp"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace photon;
using namespace photon::rechner;

static int checks = 0, fails = 0;
#define CHECK(cond, msg)                                                         \
    do {                                                                         \
        ++checks;                                                                \
        if (!(cond)) {                                                           \
            ++fails;                                                             \
            std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__);          \
        }                                                                        \
    } while (0)

static bool near(const glm::dvec3& a, const glm::dvec3& b, double tol = 1e-9) {
    return glm::length(a - b) <= tol;
}

static ComponentDefinition part(const char* key, const char* name) {
    ComponentDefinition out;
    out.key = key;
    out.name = name;
    out.purchasable = false;
    out.geometry.uri = std::string("asset://") + key;
    out.geometry.format = "step";
    out.geometry.sha256 = key;
    return out;
}

static ComponentInstance place(Id id, const char* key, const char* name, Id parent,
                               const glm::dvec3& origin = glm::dvec3(0.0)) {
    ComponentInstance out;
    out.id = id;
    out.definition_key = key;
    out.name = name;
    out.parent_instance = parent;
    out.pose.origin = origin;
    return out;
}

// BOX
//   SHELL (group)            1
//     PLATE                  2
//       FOOT 1..4            3,4,5,6
//     BRACKET A..C           7,8,9   (each carries SCREW: 17,18,19)
//   ENGINE (group)           10  at (0, 100, 0)
//     DIFFUSER               11  at (5, 0, 0) inside the engine
//       INSERT               12
//     LID                    13
static AssemblyDocument fixture() {
    AssemblyDocument doc;
    doc.name = "BOX";
    ComponentDefinition group;
    group.key = "group";
    group.name = "GROUP";
    group.kind = ComponentKind::Assembly;
    group.purchasable = false;
    doc.definitions = {group, part("plate", "PLATE"), part("foot", "RUBBER FOOT"),
                       part("bracket", "CORNER BRACKET"), part("screw", "SCREW"),
                       part("diffuser", "DIFFUSER"), part("insert", "INSERT"), part("lid", "LID")};
    doc.instances = {
        place(1, "group", "SHELL", 0),
        place(2, "plate", "PLATE", 1),
        place(3, "foot", "FOOT 1", 2, {10, 10, 0}),
        place(4, "foot", "FOOT 2", 2, {90, 10, 0}),
        place(5, "foot", "FOOT 3", 2, {10, 90, 0}),
        place(6, "foot", "FOOT 4", 2, {90, 90, 0}),
        place(7, "bracket", "BRACKET LEFT y170", 1),
        place(8, "bracket", "BRACKET LEFT y225", 1),
        place(9, "bracket", "BRACKET RIGHT y170", 1),
        place(10, "group", "ENGINE", 0, {0, 100, 0}),
        place(11, "diffuser", "DIFFUSER", 10, {5, 0, 0}),
        place(12, "insert", "INSERT", 11, {1, 2, 3}),
        place(13, "lid", "LID", 10, {0, 0, 50}),
        place(17, "screw", "SCREW a", 7),
        place(18, "screw", "SCREW b", 8),
        place(19, "screw", "SCREW c", 9),
    };
    doc.next_id = 100;
    return doc;
}

static glm::dvec3 world_origin(const AssemblyDocument& doc, Id id) {
    Pose pose;
    doc.world_pose(id, &pose);
    return pose.origin;
}

static void reading_test() {
    const AssemblyDocument doc = fixture();
    CHECK(doc.validate().ok(), "the fixture is a valid document");
    CHECK(tree_children(doc, 0) == std::vector<Id>({1, 10}), "the assembly's children, in document order");
    CHECK(tree_children(doc, 2) == std::vector<Id>({3, 4, 5, 6}), "a part carries its feet");
    CHECK(tree_subtree(doc, 10) == std::vector<Id>({10, 11, 13, 12}), "a subtree is the node and everything under it");
    CHECK(tree_subtree(doc, 0).size() == doc.instances.size(), "the assembly's subtree is every component");
    CHECK(tree_inside(doc, 12, 10) && tree_inside(doc, 12, 12) && !tree_inside(doc, 12, 1) &&
              tree_inside(doc, 12, 0),
          "inside means the node itself or anything above it; the assembly holds everything");
    CHECK(tree_path(doc, 12) == std::vector<Id>({10, 11, 12}), "the path runs from the outermost component down");
    CHECK(tree_step_toward(doc, 0, 12) == 10 && tree_step_toward(doc, 10, 12) == 11 &&
              tree_step_toward(doc, 11, 12) == 12 && tree_step_toward(doc, 1, 12) == 0,
          "a click selects the active component's own child that contains the part");
    CHECK(tree_is_group(doc, 1) && !tree_is_group(doc, 2) && !tree_is_group(doc, 12),
          "a group has children and no geometry of its own");
    CHECK(tree_label(doc, 11) == "DIFFUSER", "a row reads the component's name");
}

static void rows_test() {
    const AssemblyDocument doc = fixture();
    TreeView view;
    std::vector<TreeRow> rows = tree_rows(doc, view);
    CHECK(rows.size() == 2 && rows[0].label == "SHELL" && rows[1].label == "ENGINE" &&
              rows[0].has_children && !rows[0].open && rows[0].group,
          "closed, the tree is the assembly's own children");

    view.open = {1, 2};
    rows = tree_rows(doc, view);
    // SHELL / PLATE / FOOT x 4 / BRACKET x 3 / ENGINE
    CHECK(rows.size() == 5 && rows[1].label == "PLATE" && rows[1].depth == 1, "an open row lists its children one level in");
    CHECK(rows[2].label == "FOOT x 4" && rows[2].members.size() == 4 && !rows[2].stack_key.empty() &&
              rows[2].depth == 2 && !rows[2].open,
          "four alike feet collapse into one stack named by what their names share");
    CHECK(rows[3].label == "BRACKET x 3" && rows[3].depth == 1 && rows[3].has_children,
          "stacks keep document order and work for parts that carry something");

    view.open_stacks.insert(rows[3].stack_key);
    view.open.insert(7);
    rows = tree_rows(doc, view);
    CHECK(rows.size() == 9 && rows[4].label == "BRACKET LEFT y170" && rows[4].depth == 2 &&
              rows[5].label == "SCREW a" && rows[5].depth == 3 && rows[6].label == "BRACKET LEFT y225",
          "an open stack lists its members, and a member opens like any row");

    view.stack_at = 5;
    rows = tree_rows(doc, view);
    CHECK(rows[2].label == "FOOT 1" && rows[2].stack_key.empty(), "fewer alike siblings than the threshold stay single rows");

    // A part that can move never hides in a stack.
    AssemblyDocument moving = fixture();
    CHECK(tree_hold(&moving, 4, HoldKind::Slider, {0, 0, 0}, {0, 0, 1}), "declare a slider");
    view = TreeView{};
    view.open = {1, 2};
    rows = tree_rows(moving, view);
    CHECK(rows.size() == 6 && rows[2].label == "FOOT x 3" && rows[3].label == "FOOT 2" &&
              rows[3].hold == HoldKind::Slider,
          "a sibling held differently stands outside the stack with its word");
}

static void link_test() {
    AssemblyDocument doc = fixture();
    const glm::dvec3 before = world_origin(doc, 13);

    // As built: declaring a link moves nothing.
    std::string why;
    CHECK(tree_hold(&doc, 10, HoldKind::Slider, {7, 100, 3}, {0, -2, 0}, &why), "slider on the engine, along -Y");
    CHECK(near(world_origin(doc, 13), before) && doc.instance(10)->hold.position == 0.0,
          "declaring a link leaves every part where it is, at position 0");
    glm::dvec3 origin, axis;
    CHECK(tree_hold_world(doc, 10, &origin, &axis) && near(origin, {7, 100, 3}) && near(axis, {0, -1, 0}),
          "the link remembers its point and a unit direction");
    CHECK(!tree_hold_world(doc, 11, &origin, &axis), "a rigid part has no axis to show");

    // Slide: the component and everything it carries move; nothing else does.
    CHECK(tree_set_position(&doc, 10, 40.0, &why), "slide 40 mm");
    CHECK(near(world_origin(doc, 10), {0, 60, 0}) && near(world_origin(doc, 11), {5, 60, 0}) &&
              near(world_origin(doc, 12), {6, 62, 3}) && near(world_origin(doc, 2), {0, 0, 0}),
          "the slider carries its children and leaves its siblings alone");
    CHECK(tree_set_position(&doc, 10, 10.0) && near(world_origin(doc, 10), {0, 90, 0}),
          "a position is absolute: 10 after 40 is 10 from where the link was declared");

    // Limits refuse; they never clamp.
    CHECK(!tree_set_limit(&doc, 10, true, 20.0, 160.0, &why) && !why.empty(),
          "limits that exclude the current position are refused");
    CHECK(tree_set_limit(&doc, 10, true, 0.0, 160.0), "limits around the current position are accepted");
    const AssemblyDocument held = doc;
    CHECK(!tree_set_position(&doc, 10, 200.0, &why) && why.find("LIMITS") != std::string::npos &&
              near(world_origin(doc, 10), world_origin(held, 10)) && doc.instance(10)->hold.position == 10.0,
          "a value outside the limits changes nothing and says so");
    CHECK(tree_set_position(&doc, 10, 160.0) && near(world_origin(doc, 10), {0, -60, 0}), "the upper limit itself is allowed");
    CHECK(!tree_set_position(&doc, 11, 5.0, &why) && why == "IT IS HELD RIGID", "a rigid part has no value to set");

    // Revolute: a lid turning about the X axis through a hinge point.
    AssemblyDocument hinge = fixture();
    CHECK(tree_hold(&hinge, 13, HoldKind::Revolute, {0, 100, 50}, {1, 0, 0}), "hinge the lid about X");
    ComponentInstance probe = place(14, "insert", "PROBE", 13, {0, 10, 0});
    hinge.instances.push_back(probe);
    CHECK(near(world_origin(hinge, 14), {0, 110, 50}), "probe starts 10 mm out from the hinge");
    CHECK(tree_set_position(&hinge, 13, 90.0), "turn the lid 90 degrees");
    CHECK(near(world_origin(hinge, 13), {0, 100, 50}) && near(world_origin(hinge, 14), {0, 100, 60}, 1e-9),
          "a point on the axis stays; a point off it swings round");
    CHECK(tree_set_position(&hinge, 13, 0.0) && near(world_origin(hinge, 14), {0, 110, 50}, 1e-9),
          "back at 0 the part is back where it was declared");
    Pose lid;
    hinge.world_pose(13, &lid);
    CHECK(std::abs(glm::length(lid.orientation) - 1.0) < 1e-12, "orientations stay unit length");

    CHECK(!tree_hold(&doc, 11, HoldKind::Revolute, {0, 0, 0}, {0, 0, 0}, &why), "a link without a direction is refused");
    CHECK(tree_hold(&doc, 10, HoldKind::Rigid, {}, {}) && doc.instance(10)->hold.kind == HoldKind::Rigid &&
              near(world_origin(doc, 10), {0, -60, 0}),
          "made rigid again, the part stays where it had slid to");
}

static void reparent_test() {
    AssemblyDocument doc = fixture();
    doc.instances[9].pose.orientation = glm::angleAxis(glm::radians(90.0), glm::dvec3(0, 0, 1)); // ENGINE turned
    CHECK(tree_hold(&doc, 13, HoldKind::Slider, {1, 2, 3}, {0, 0, 1}), "lid slides along world Z");
    const glm::dvec3 lid = world_origin(doc, 13), insert = world_origin(doc, 12);
    glm::dvec3 origin, axis;

    std::string why;
    CHECK(tree_reparent(&doc, 13, 2, &why), "carry the lid by the plate instead");
    CHECK(doc.instance(13)->parent_instance == 2 && near(world_origin(doc, 13), lid, 1e-9),
          "reparenting moves nothing in space");
    CHECK(tree_hold_world(doc, 13, &origin, &axis) && near(origin, {1, 2, 3}, 1e-9) && near(axis, {0, 0, 1}, 1e-9),
          "the link keeps its place in space under the new holder");
    CHECK(tree_set_position(&doc, 13, 5.0) && near(world_origin(doc, 13), lid + glm::dvec3(0, 0, 5), 1e-9),
          "and still slides along the same line");

    CHECK(!tree_reparent(&doc, 10, 12, &why) && !tree_reparent(&doc, 10, 10, &why) &&
              doc.instance(10)->parent_instance == 0,
          "a part cannot be held by itself or by something it carries");
    CHECK(tree_reparent(&doc, 12, 0) && doc.instance(12)->parent_instance == 0 &&
              near(world_origin(doc, 12), insert, 1e-9),
          "a part can be handed to the assembly itself");
    CHECK(!tree_reparent(&doc, 12, 999, &why), "an unknown holder is refused");

    // Placing: rigid parts only.
    Pose target;
    target.origin = {50, 60, 70};
    CHECK(tree_place(&doc, 11, target) && near(world_origin(doc, 11), {50, 60, 70}, 1e-9),
          "a rigid part can be put somewhere else, given in world coordinates");
    CHECK(!tree_place(&doc, 13, target, &why) && why.find("SLIDER") != std::string::npos,
          "a part that slides is placed by its link, not by hand");
}

static void record_test() {
    AssemblyDocument doc = fixture();
    const std::string plain = alu::json_write(doc.to_json());
    CHECK(plain.find("\"hold\"") == std::string::npos, "an all-rigid document writes no hold records");

    tree_hold(&doc, 10, HoldKind::Slider, {7, 100, 3}, {0, -1, 0});
    tree_set_limit(&doc, 10, true, -160.0, 0.0);
    tree_set_position(&doc, 10, -25.5);
    AssemblyDocument back;
    std::string why;
    CHECK(AssemblyDocument::from_json(doc.to_json(), &back, &why), "a document with a link reads back");
    const Hold& h = back.instance(10)->hold;
    CHECK(h.kind == HoldKind::Slider && h.position == -25.5 && h.limited && h.lower == -160.0 &&
              h.upper == 0.0 && near(h.origin, {7, 100, 3}) && near(h.axis, {0, -1, 0}),
          "kind, origin, axis, position and limits survive the round trip exactly");
    CHECK(alu::json_write(back.to_json()) == alu::json_write(doc.to_json()), "and it writes the same bytes again");
    CHECK(back.validate().ok(), "the document with a link is valid");

    AssemblyDocument bad = doc;
    bad.instances[9].hold.axis = {0, 0, 0};
    CHECK(!bad.validate().ok(), "a link with no direction is a validation error");
    bad = doc;
    bad.instances[9].hold.lower = 5.0;
    bad.instances[9].hold.upper = 1.0;
    CHECK(!bad.validate().ok(), "limits the wrong way round are a validation error");

    // A group draws nothing and holds nothing back.
    const GeometryLoader loader = [](const GeometryLoadRequest&) {
        EditMesh mesh;
        mesh.pos = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
        mesh.tris = {{0, 1, 2}};
        mesh.tri_material = {0};
        mesh.tri_solid = {0};
        mesh.solid_count = 1;
        return GeometryLoadResult::success(std::move(mesh));
    };
    const RenderPlan plan = build_render_plan(doc, loader);
    bool group_quiet = true;
    for (const RenderInstancePlan& item : plan.instances)
        if (item.instance_id == 1 || item.instance_id == 10)
            group_quiet = group_quiet && item.state == InstanceRenderState::Hidden && !item.renderable;
    for (const RenderDiagnostic& d : plan.diagnostics)
        if (d.code == "GEOMETRY_ASSET_MISSING") group_quiet = false;
    CHECK(group_quiet && plan.complete(), "groups are not missing geometry and do not hold the view back");
    // The slid engine's children land where the records say.
    bool placed = false;
    for (const RenderInstancePlan& item : plan.instances)
        if (item.instance_id == 11) placed = near(item.world_pose.origin, {5, 125.5, 0}, 1e-9);
    CHECK(placed, "the render plan composes the slid parent into its children");
}

int main() {
    reading_test();
    rows_test();
    link_test();
    reparent_test();
    record_test();
    std::printf("rechner_tree_test: %d checks, %d failure(s)\n", checks, fails);
    return fails == 0 ? 0 : 1;
}
