// Headless contract tests for shared Rechner render plans and the explicit
// flattened EditMesh compatibility path. No window, renderer, or supplier I/O.
#include "rechner/materialize.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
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
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
        }                                                                        \
    } while (0)

static bool near(double a, double b, double tolerance = 1e-6) {
    return std::abs(a - b) <= tolerance;
}

static EditMesh two_solid_mesh() {
    EditMesh mesh;
    mesh.pos = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0},
                {0, 0, 1}, {1, 0, 1}, {0, 1, 1}};
    mesh.tris = {{0, 1, 2}, {3, 4, 5}};
    mesh.tri_material = {2, 3};
    std::vector<std::uint32_t> faces{10, 11};
    std::vector<std::uint32_t> solids{0, 1};
    mesh.rebuild_topology(30.0f, &faces, &solids);
    return mesh;
}

static ComponentDefinition definition(const char* key, const char* hash,
                                      const char* uri = "asset://part") {
    ComponentDefinition out;
    out.key = key;
    out.name = key;
    out.purchasable = false;
    out.geometry.uri = uri;
    out.geometry.format = "STEP";
    out.geometry.sha256 = hash;
    return out;
}

static ComponentInstance instance(Id id, const char* key) {
    ComponentInstance out;
    out.id = id;
    out.definition_key = key;
    out.name = "INSTANCE " + std::to_string(id);
    return out;
}

static AssemblyDocument fixture() {
    AssemblyDocument doc;
    doc.name = "MATERIALIZATION FIXTURE";
    doc.definitions = {
        definition("part:shared", " ABC ", "asset://shared.step"),
        definition("part:disabled", "ddd", "asset://disabled.step"),
        definition("part:failure", "fff", "asset://failure.step"),
        definition("part:hidden", "zzz", "asset://hidden.step"),
        definition("part:no-geometry", "", ""),
    };

    Collection root;
    root.id = 100;
    root.name = "ROOT";
    doc.collections.push_back(root);
    Collection hidden;
    hidden.id = 101;
    hidden.parent = 100;
    hidden.name = "HIDDEN";
    hidden.visible = false;
    doc.collections.push_back(hidden);

    ComponentInstance child = instance(20, "part:shared");
    child.parent_instance = 10;
    child.collection = 100;
    child.pose.origin = {2, 0, 0};
    ComponentInstance parent = instance(10, "part:shared");
    parent.collection = 100;
    parent.pose.origin = {10, 0, 0};
    parent.pose.orientation = glm::angleAxis(glm::radians(90.0), glm::dvec3(0, 0, 1));

    ComponentInstance disabled_parent = instance(30, "part:disabled");
    disabled_parent.collection = 100;
    disabled_parent.enabled = false;
    ComponentInstance disabled_child = instance(31, "part:disabled");
    disabled_child.collection = 100;
    disabled_child.parent_instance = 30;
    ComponentInstance hidden_instance = instance(40, "part:hidden");
    hidden_instance.collection = 101;
    ComponentInstance missing = instance(50, "part:no-geometry");
    missing.collection = 100;
    // Kept for the BOM only: no geometry, in the hidden collection.
    ComponentInstance unshown = instance(51, "part:no-geometry");
    unshown.collection = 101;
    ComponentInstance failure = instance(60, "part:failure");
    failure.collection = 100;

    // Intentionally unordered: plan order must not depend on document vector order.
    doc.instances = {failure, disabled_child, child, missing, unshown, hidden_instance,
                     parent, disabled_parent};
    return doc;
}

static bool has_diagnostic(const std::vector<RenderDiagnostic>& diagnostics,
                           const char* code, Id instance_id = kInvalidId) {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const auto& diagnostic) {
        return diagnostic.code == code &&
               (instance_id == kInvalidId || diagnostic.instance_id == instance_id);
    });
}

static const RenderInstancePlan* planned(const RenderPlan& plan, Id id) {
    const auto it = std::find_if(plan.instances.begin(), plan.instances.end(),
                                 [&](const auto& item) { return item.instance_id == id; });
    return it == plan.instances.end() ? nullptr : &*it;
}

static void shared_plan_and_flatten_test() {
    AssemblyDocument doc = fixture();
    std::map<std::string, int> loads;
    std::map<std::string, RenderLod> requested_lod;
    GeometryLoader loader = [&](const GeometryLoadRequest& request) {
        ++loads[request.asset_key];
        requested_lod[request.asset_key] = request.lod;
        if (request.asset_key == "sha256:fff")
            return GeometryLoadResult::failure("fixture load failure");
        return GeometryLoadResult::success(two_solid_mesh());
    };
    RenderPlanOptions options;
    options.select_lod = [](const ComponentDefinition&, const ComponentInstance& item) {
        return item.id == 20 ? RenderLod::Full : RenderLod::Proxy;
    };
    const RenderPlan plan = build_render_plan(doc, loader, options);

    CHECK(plan.instances.size() == 8, "every component instance remains represented");
    for (std::size_t i = 1; i < plan.instances.size(); ++i)
        CHECK(plan.instances[i - 1].instance_id < plan.instances[i].instance_id,
              "instance plan order is ascending and deterministic");
    CHECK(plan.assets.size() == 4, "all stable geometry groups, including deferred groups, exist");
    for (std::size_t i = 1; i < plan.assets.size(); ++i)
        CHECK(plan.assets[i - 1].key < plan.assets[i].key,
              "asset plan order is stable-key sorted");

    CHECK(loads["sha256:abc"] == 1,
          "repeated shared geometry invokes loader exactly once");
    CHECK(requested_lod["sha256:abc"] == RenderLod::Full,
          "shared asset loads the highest requested instance LOD");
    CHECK(loads["sha256:ddd"] == 0,
          "disabled-only geometry stays lazily deferred");
    CHECK(loads["sha256:zzz"] == 0,
          "hidden-only geometry stays lazily deferred");
    CHECK(loads["sha256:fff"] == 1, "active failing asset is attempted once");

    const RenderInstancePlan* parent = planned(plan, 10);
    const RenderInstancePlan* child = planned(plan, 20);
    CHECK(parent && child, "nested instances are present");
    CHECK(parent && parent->renderable && child && child->renderable,
          "ready nested instances are renderable");
    CHECK(child && near(child->world_pose.origin.x, 10.0) &&
              near(child->world_pose.origin.y, 2.0),
          "nested pose composes parent rotation and child translation");
    CHECK(child && child->collection_path == std::vector<Id>({100}),
          "semantic collection identity/path is retained");
    CHECK(parent && child && parent->asset_index == child->asset_index,
          "repeated instances reference one shared render asset");

    CHECK(planned(plan, 30)->state == InstanceRenderState::Disabled,
          "directly disabled instance is explicit");
    CHECK(planned(plan, 31)->state == InstanceRenderState::Disabled &&
              !planned(plan, 31)->effective_enabled,
          "disabled parent propagates to nested instance");
    CHECK(planned(plan, 40)->state == InstanceRenderState::Hidden &&
              !planned(plan, 40)->collection_visible,
          "hidden parent collection propagates visibility");
    CHECK(planned(plan, 50)->state == InstanceRenderState::MissingAsset,
          "missing geometry is explicit on the instance");
    CHECK(planned(plan, 60)->state == InstanceRenderState::AssetLoadFailed,
          "loader failure is explicit on the instance");
    CHECK(has_diagnostic(plan.diagnostics, "GEOMETRY_ASSET_MISSING", 50),
          "missing geometry emits a stable diagnostic code");
    CHECK(planned(plan, 51)->state == InstanceRenderState::Hidden &&
              has_diagnostic(plan.diagnostics, "GEOMETRY_ASSET_MISSING", 51),
          "a hidden part without geometry is reported but does not count as missing");
    CHECK(has_diagnostic(plan.diagnostics, "ASSET_UNREADY"),
          "unready loaded asset emits an asset diagnostic");
    CHECK(!plan.complete(), "active missing/failing geometry makes plan incomplete");

    {
        // Two bodies of one part file: same content hash, different fragment.
        GeometryAsset first{"box.carbon-part#F1", "carbon-part", "ABCDEF", false};
        GeometryAsset second{"box.carbon-part#F5", "carbon-part", "abcdef", false};
        GeometryAsset again{"elsewhere/box.carbon-part#F5", "carbon-part", "abcdef", false};
        GeometryAsset whole{"box.step", "step", "abcdef", true};
        CHECK(stable_geometry_asset_key(first) != stable_geometry_asset_key(second),
              "two bodies of one part file are two assets");
        CHECK(stable_geometry_asset_key(second) == stable_geometry_asset_key(again),
              "the same body of the same content is one asset wherever the file sits");
        CHECK(stable_geometry_asset_key(whole) == "sha256:abcdef",
              "a file without a fragment keeps its content-hash identity");
    }
    CHECK(plan.renderable_instance_count() == 2,
          "only enabled, visible, ready instances are renderable");

    const FlattenedAssembly flat = flatten_render_plan(plan);
    CHECK(flat.components.size() == 2, "only two ready instances are flattened");
    CHECK(flat.mesh.tris.size() == 4 && flat.mesh.solid_count == 4,
          "two two-solid instances flatten into four distinct solids");
    CHECK(flat.components[0].instance_id == 10 && flat.components[1].instance_id == 20,
          "flattened component ordering follows stable plan order");
    CHECK(flat.components[0].source_to_flat_solid ==
              std::vector<std::uint32_t>({0, 1}) &&
              flat.components[1].source_to_flat_solid ==
              std::vector<std::uint32_t>({2, 3}),
          "each instance gets a separate stable source-to-flat solid map");
    CHECK(flat.solid_owners.size() == 4 && flat.solid_owners[0].instance_id == 10 &&
              flat.solid_owners[2].instance_id == 20 &&
              flat.solid_owners[3].source_solid == 1,
          "flat solid IDs map directly back to component and source solid");
    CHECK(flat.mesh.pos.size() == 12 && near(flat.mesh.pos[0].x, 10.0) &&
              near(flat.mesh.pos[0].y, 0.0) && near(flat.mesh.pos[6].x, 10.0) &&
              near(flat.mesh.pos[6].y, 2.0),
          "flatten fallback bakes correct parent and nested world transforms");
}

static void deterministic_reordering_test() {
    AssemblyDocument forward = fixture();
    AssemblyDocument reversed = forward;
    std::reverse(reversed.instances.begin(), reversed.instances.end());
    std::reverse(reversed.definitions.begin(), reversed.definitions.end());
    std::reverse(reversed.collections.begin(), reversed.collections.end());
    GeometryLoader loader = [](const GeometryLoadRequest& request) {
        if (request.asset_key == "sha256:fff")
            return GeometryLoadResult::failure("fixture load failure");
        return GeometryLoadResult::success(two_solid_mesh());
    };
    const RenderPlan a = build_render_plan(forward, loader);
    const RenderPlan b = build_render_plan(reversed, loader);
    CHECK(a.instances.size() == b.instances.size() && a.assets.size() == b.assets.size(),
          "reordered documents create equal-size plans");
    for (std::size_t i = 0; i < a.instances.size(); ++i)
        CHECK(a.instances[i].instance_id == b.instances[i].instance_id &&
                  a.instances[i].asset_key == b.instances[i].asset_key &&
                  a.instances[i].state == b.instances[i].state,
              "instance plan identity/state is independent of vector order");
    for (std::size_t i = 0; i < a.assets.size(); ++i)
        CHECK(a.assets[i].key == b.assets[i].key &&
                  a.assets[i].state == b.assets[i].state,
              "asset plan identity/state is independent of vector order");
}

static void nonuniform_policy_test() {
    AssemblyDocument doc;
    doc.definitions.push_back(definition("part:scaled", "scale"));
    doc.instances.push_back(instance(1, "part:scaled"));
    const glm::dmat4 nonuniform(glm::dvec4(2, 0, 0, 0), glm::dvec4(0, 3, 0, 0),
                               glm::dvec4(0, 0, 4, 0), glm::dvec4(1, 2, 3, 1));
    GeometryLoader loader = [&](const GeometryLoadRequest&) {
        return GeometryLoadResult::success(two_solid_mesh(), nonuniform);
    };

    const RenderPlan rejected = build_render_plan(doc, loader);
    CHECK(rejected.instances[0].state == InstanceRenderState::NonUniformScaleRejected &&
              !rejected.instances[0].renderable,
          "non-uniform scale is rejected by the safe shared-instance default");
    CHECK(rejected.assets[0].has_nonuniform_scale,
          "rejected asset records why it is unready");

    RenderPlanOptions bake;
    bake.nonuniform_scale_policy = NonUniformScalePolicy::BakeIntoEditMesh;
    RenderPlan retained;
    const FlattenedAssembly flat = materialize_edit_mesh(doc, loader, bake, &retained);
    CHECK(retained.assets[0].state == AssetLoadState::Ready &&
              retained.assets[0].has_nonuniform_scale,
          "explicit bake policy retains non-uniform metadata and ready geometry");
    CHECK(flat.complete && flat.components.size() == 1,
          "explicit non-uniform fallback materializes successfully");
    CHECK(near(flat.mesh.pos[0].x, 1.0) && near(flat.mesh.pos[0].y, 2.0) &&
              near(flat.mesh.pos[0].z, 3.0) && near(flat.mesh.pos[1].x, 3.0) &&
              near(flat.mesh.pos[2].y, 5.0) && near(flat.mesh.pos[3].z, 7.0),
          "fallback bakes translation and each non-uniform axis exactly");
}

static void material_policy_test() {
    AssemblyDocument doc;
    ComponentDefinition d = definition("part:material-policy", "material-policy");
    d.materials.default_preset = "COPPER";
    d.materials.solid_overrides.push_back({1, "BRASS"});
    doc.definitions.push_back(d);
    doc.instances.push_back(instance(1, d.key.c_str()));
    GeometryLoader loader = [](const GeometryLoadRequest&) {
        return GeometryLoadResult::success(two_solid_mesh());
    };
    const FlattenedAssembly flat = materialize_edit_mesh(doc, loader);
    CHECK(flat.mesh.tri_material == std::vector<std::uint8_t>({4, 5}),
          "component default and per-solid overrides apply Carbon house materials");
}

static void uri_key_and_no_loader_test() {
    GeometryAsset asset;
    asset.uri = "file:///catalog/part.step";
    asset.format = "STEP";
    CHECK(stable_geometry_asset_key(asset) ==
              "uri:file:///catalog/part.step\x1f" "format:step",
          "URI plus normalized format is the stable no-hash fallback");
    asset.sha256 = " AbCd ";
    CHECK(stable_geometry_asset_key(asset) == "sha256:abcd",
          "content hash takes precedence and is normalized");

    AssemblyDocument doc;
    doc.definitions.push_back(definition("part:a", "aaa"));
    doc.instances.push_back(instance(1, "part:a"));
    const RenderPlan plan = build_render_plan(doc, {});
    CHECK(plan.assets[0].state == AssetLoadState::LoadFailed &&
              plan.instances[0].state == InstanceRenderState::AssetLoadFailed,
          "missing loader callback is an explicit unready diagnostic, not a crash");
}

int main() {
    shared_plan_and_flatten_test();
    deterministic_reordering_test();
    nonuniform_policy_test();
    material_policy_test();
    uri_key_and_no_loader_test();
    std::printf("rechner_materialize_test: %d checks, %d failure(s)\n", checks, fails);
    return fails == 0 ? 0 : 1;
}
