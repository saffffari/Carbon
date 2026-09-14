// Headless tests for the Rechner semantic object tree. No Carbon/Blender
// launch, renderer, database mutation, or supplier network access.
#include "rechner/organization.hpp"

#include "item_catalog.hpp"
#include "rechner/materialize.hpp"

#include <algorithm>
#include <cstdio>
#include <set>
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

static ComponentDefinition definition(const char* key, const char* name,
                                      ComponentKind kind, bool purchasable = true) {
    ComponentDefinition out;
    out.key = key;
    out.name = name;
    out.kind = kind;
    out.purchasable = purchasable;
    if (purchasable) {
        out.supplier_part.supplier = key[0] == 'a' ? "amazon" : "item24";
        out.supplier_part.sku = key;
        out.supplier_part.verified = true;
        PriceSnapshot price;
        price.supplier = out.supplier_part.supplier;
        price.sku = key;
        price.unit_price = 1.0;
        price.currency = "USD";
        price.captured_at_utc = "2026-08-10T12:00:00Z";
        out.prices.push_back(std::move(price));
    }
    if (kind != ComponentKind::Profile) {
        out.geometry.uri = std::string("asset://") + key;
        out.geometry.sha256 = std::string("hash-") + key;
    }
    return out;
}

static ComponentInstance instance(Id id, const char* key, const char* name,
                                  Id collection, Id parent = kInvalidId) {
    ComponentInstance out;
    out.id = id;
    out.definition_key = key;
    out.name = name;
    out.collection = collection;
    out.parent_instance = parent;
    return out;
}

static AssemblyDocument fixture() {
    AssemblyDocument doc;
    ComponentDefinition frame = definition("item24:frame", "ITEM FRAME",
                                            ComponentKind::Profile);
    ComponentDefinition bracket = definition("item24:bracket", "ITEM BRACKET",
                                              ComponentKind::Connector);
    ComponentDefinition light = definition("item24:light", "LED LIGHT",
                                            ComponentKind::Light);
    PortDefinition positive; positive.key = "v+"; positive.kind = PortKind::Electrical;
    PortDefinition ground; ground.key = "gnd"; ground.kind = PortKind::Electrical;
    light.ports = {positive, ground};
    light.pins = {{"v+", "1", "POSITIVE", "+12V", ElectricalRole::Positive},
                  {"gnd", "2", "GROUND", "GND", ElectricalRole::Ground}};
    LightSpec light_spec;
    light_spec.positive_port = "v+";
    light_spec.negative_port = "gnd";
    light_spec.nominal_voltage = 12.0;
    light.light = light_spec;
    ComponentDefinition servo = definition("item24:servo", "TILT SERVO",
                                            ComponentKind::Motion);
    ComponentDefinition battery = definition("amazon:battery", "BATTERY PACK",
                                              ComponentKind::Electrical);
    battery.supplier_part.verified = false;
    battery.geometry = {};
    battery.prices.clear();
    ComponentDefinition hidden = definition("custom:hidden", "HIDDEN USER PART",
                                             ComponentKind::Custom, false);
    doc.definitions = {servo, battery, hidden, light, bracket, frame};

    Collection root{100, 0, "PROJECT", "project"};
    Collection mechanical{110, 100, "MECHANICAL", "mechanical"};
    Collection electrical{120, 100, "ELECTRICAL", "electrical"};
    Collection hidden_parent{130, 100, "HIDDEN", "construction"};
    hidden_parent.visible = false;
    Collection hidden_child{131, 130, "HIDDEN CHILD", "construction"};
    doc.collections = {hidden_child, electrical, root, hidden_parent, mechanical};

    ComponentInstance frame_i = instance(10, "item24:frame", "FRAME", 110);
    ComponentInstance bracket_i = instance(20, "item24:bracket", "BRACKET", 110, 10);
    ComponentInstance light_i = instance(30, "item24:light", "LED BAR", 120, 10);
    ComponentInstance servo_i = instance(40, "item24:servo", "SERVO", 110, 10);
    ComponentInstance battery_i = instance(50, "amazon:battery", "BATTERY", 120);
    ComponentInstance hidden_i = instance(60, "custom:hidden", "HIDDEN PART", 131, 10);
    // Deliberately unordered: tree order must not follow vector order.
    doc.instances = {hidden_i, battery_i, servo_i, bracket_i, frame_i, light_i};

    Mate mate;
    mate.id = 1000;
    mate.a = {10, "frame"};
    mate.b = {20, "bracket"};
    mate.seated = false;
    doc.mates.push_back(mate);
    LightEmitter emitter;
    emitter.id = 1001;
    emitter.instance = 30;
    emitter.positive = {30, "v+"};
    emitter.negative = {30, "gnd"};
    doc.lights.push_back(emitter); // intentionally unwired
    KinematicJoint joint;
    joint.id = 1002;
    joint.parent_instance = 10;
    joint.child_instance = 40;
    joint.kind = JointKind::Revolute;
    joint.limit = {true, -45.0, 45.0};
    joint.position = 90.0;
    doc.joints.push_back(joint);
    ProcurementRecord order;
    order.id = 1003;
    order.definition_key = "amazon:battery";
    order.instance = 50;
    order.quantity = 1.0;
    order.status = ProcurementStatus::Ordered;
    doc.procurement.push_back(order);
    doc.next_id = 1004;
    return doc;
}

static std::vector<std::string> keys(const OrganizationWindow& window) {
    std::vector<std::string> out;
    for (const OrganizationRow& row : window.rows) out.push_back(row.stable_key);
    return out;
}

static std::vector<Id> instance_rows(const OrganizationWindow& window) {
    std::vector<Id> out;
    for (const OrganizationRow& row : window.rows)
        if (row.kind == OrganizationRowKind::Instance) out.push_back(row.instance_id);
    return out;
}

static bool contains(const std::vector<Id>& values, Id id) {
    return std::find(values.begin(), values.end(), id) != values.end();
}

int main() {
    AssemblyDocument doc = fixture();
    RenderPlan render;
    RenderInstancePlan failed;
    failed.instance_id = 20;
    failed.state = InstanceRenderState::AssetLoadFailed;
    render.instances.push_back(failed);
    const OrganizationOverlay overlay = organization_overlay_from_render_plan(render);
    OrganizationIndex index(doc, overlay);

    CHECK(index.instances_for_definition("item24:frame") == std::vector<Id>({10}),
          "definition lookup returns canonical instance IDs");
    CHECK(index.instance_effective_visible(10), "visible instance is visible");
    CHECK(!index.collection_effective_visible(130) &&
              !index.collection_effective_visible(131) &&
              !index.instance_effective_visible(60),
          "collection visibility propagates through descendants to instances");
    CHECK((index.instance_issues(10) & issue_bit(OrganizationIssue::MateUnseated)) &&
              (index.instance_issues(20) & issue_bit(OrganizationIssue::MateUnseated)),
          "unseated mate maps to both canonical component identities");
    CHECK(index.instance_issues(20) & issue_bit(OrganizationIssue::RenderUnavailable),
          "materialization diagnostics overlay without changing identity");
    CHECK(index.instance_issues(30) & issue_bit(OrganizationIssue::ElectricalFault),
          "unwired powered-light record reaches ISSUES lens");
    CHECK(index.instance_issues(40) & issue_bit(OrganizationIssue::JointOutsideLimit),
          "joint limit issue maps to moving component");
    CHECK((index.instance_issues(50) & issue_bit(OrganizationIssue::SupplierUnverified)) &&
              (index.instance_issues(50) & issue_bit(OrganizationIssue::GeometryMissing)) &&
              (index.instance_issues(50) & issue_bit(OrganizationIssue::PriceMissing)),
          "procurement truth gaps remain explicit and queryable");

    OrganizationQuery query;
    query.lens = SemanticLens::Assembly;
    query.limit = 100;
    const OrganizationWindow assembly = index.flatten(query);
    CHECK(assembly.total_rows == 7 && assembly.rows.size() == 7,
          "ASSEMBLY has one root row plus each instance exactly once");
    const std::vector<Id> assembly_ids = instance_rows(assembly);
    CHECK(std::set<Id>(assembly_ids.begin(), assembly_ids.end()).size() == doc.instances.size(),
          "hierarchical ownership never duplicates canonical instances");
    CHECK(keys(assembly) == std::vector<std::string>({
              "lens:ASSEMBLY", "instance:50", "instance:10", "instance:20",
              "instance:60", "instance:30", "instance:40"}),
          "ownership rows sort by label then stable ID, independent of insertion order");

    AssemblyDocument reversed = doc;
    std::reverse(reversed.instances.begin(), reversed.instances.end());
    std::reverse(reversed.definitions.begin(), reversed.definitions.end());
    std::reverse(reversed.collections.begin(), reversed.collections.end());
    OrganizationIndex reordered(reversed, overlay);
    CHECK(keys(reordered.flatten(query)) == keys(assembly),
          "tree row identity/order is invariant to document vector order");

    query.filter.text = "led light";
    const OrganizationWindow searched = index.flatten(query);
    CHECK(keys(searched) == std::vector<std::string>({
              "lens:ASSEMBLY", "instance:10", "instance:30"}),
          "search preserves the ownership ancestor as context");
    CHECK(searched.rows[1].context_only && !searched.rows[1].direct_match &&
              searched.rows[2].direct_match,
          "search distinguishes context paths from direct results");
    query.filter = {};

    query.lens = SemanticLens::Mechanical;
    const OrganizationWindow mechanical = index.flatten(query);
    const std::vector<Id> mechanical_ids = instance_rows(mechanical);
    CHECK(contains(mechanical_ids, 10) && contains(mechanical_ids, 20) &&
              contains(mechanical_ids, 40) && contains(mechanical_ids, 60) &&
              !contains(mechanical_ids, 30) && !contains(mechanical_ids, 50),
          "MECHANICAL is a semantic projection of the same instance IDs");
    query.filter.visible_only = true;
    CHECK(!contains(instance_rows(index.flatten(query)), 60),
          "visible-only filtering honors inherited collection visibility");
    query.filter = {};

    query.lens = SemanticLens::Electrical;
    const std::vector<Id> electrical_ids = instance_rows(index.flatten(query));
    CHECK(electrical_ids == std::vector<Id>({50, 30}),
          "ELECTRICAL derives membership from definitions and connectivity");
    query.lens = SemanticLens::Motion;
    const std::vector<Id> motion_ids = instance_rows(index.flatten(query));
    CHECK(contains(motion_ids, 10) && contains(motion_ids, 40) && motion_ids.size() == 2,
          "MOTION includes both sides of the joint without copying ownership");
    query.lens = SemanticLens::Procurement;
    const std::vector<Id> procurement_ids = instance_rows(index.flatten(query));
    CHECK(contains(procurement_ids, 50) && !contains(procurement_ids, 60),
          "PROCUREMENT contains orderable/BOM instances, not custom geometry");
    query.lens = SemanticLens::Issues;
    const std::vector<Id> issue_ids = instance_rows(index.flatten(query));
    CHECK(contains(issue_ids, 10) && contains(issue_ids, 20) && contains(issue_ids, 30) &&
              contains(issue_ids, 40) && contains(issue_ids, 50),
          "ISSUES is a deterministic diagnostic lens over canonical instances");

    query.lens = SemanticLens::Assembly;
    query.collapsed_keys = {"instance:10"};
    CHECK(keys(index.flatten(query)) == std::vector<std::string>({
              "lens:ASSEMBLY", "instance:50", "instance:10"}),
          "collapsing ownership row hides its subtree with stable keys");
    query.collapsed_keys = {"lens:ASSEMBLY"};
    CHECK(index.flatten(query).total_rows == 1, "collapsing lens root is bounded and stable");
    query.collapsed_keys.clear();

    const OrganizationWindow full = index.flatten(query);
    std::vector<std::string> paged;
    for (std::size_t offset = 0; offset < full.total_rows; offset += 2) {
        query.offset = offset;
        query.limit = 2;
        const OrganizationWindow page = index.flatten(query);
        CHECK(page.total_rows == full.total_rows, "virtual pages retain stable total row count");
        for (const OrganizationRow& row : page.rows) {
            CHECK(row.ordinal >= offset && row.ordinal < offset + 2,
                  "virtual row ordinal matches its requested window");
            paged.push_back(row.stable_key);
        }
    }
    CHECK(paged == keys(full), "adjacent virtual windows reconstruct the same flattened tree");
    query.offset = 0;
    query.limit = 5000;
    CHECK(index.flatten(query).limit == 1000, "virtualization hard-caps requested row memory");

    query.limit = 100;
    query.filter.definition_keys = {"item24:light", "item24:bracket"};
    CHECK(instance_rows(index.flatten(query)) == std::vector<Id>({10, 20, 30}),
          "catalog definition filter maps results through one ancestor context path");

    const std::vector<std::string> definitions = {
        "item24:light", "not-placed", "item24:light"};
    const auto mapped = index.map_definition_results(definitions);
    CHECK(mapped.size() == 3 && mapped[0].instance_ids == std::vector<Id>({30}) &&
              mapped[1].instance_ids.empty() && mapped[2].instance_ids == mapped[0].instance_ids,
          "definition result mapping preserves result order and sorted instance IDs");
    std::vector<item24::CatalogItem> catalog_rows(2);
    catalog_rows[0].definition_id = "item24:bracket";
    catalog_rows[1].definition_id = "item24:light";
    const auto item_mapped = map_item_catalog_results(index, catalog_rows);
    CHECK(item_mapped[0].result_index == 0 && item_mapped[0].instance_ids == std::vector<Id>({20}) &&
              item_mapped[1].instance_ids == std::vector<Id>({30}),
          "item browser rows map directly to placed canonical instances");

    AssemblyDocument cyclic = doc;
    for (Collection& collection : cyclic.collections) {
        if (collection.id == 130) collection.parent = 131;
        if (collection.id == 131) collection.parent = 130;
    }
    OrganizationIndex cycle_index(cyclic);
    CHECK(!cycle_index.instance_effective_visible(60) &&
              (cycle_index.instance_issues(60) & issue_bit(OrganizationIssue::InvalidCollection)),
          "collection cycles fail closed without hiding the record from ISSUES");
    query = {};
    const OrganizationWindow cycle_rows = cycle_index.flatten(query);
    const std::vector<Id> cycle_instance_rows = instance_rows(cycle_rows);
    CHECK(std::set<Id>(cycle_instance_rows.begin(), cycle_instance_rows.end()).size() ==
              cyclic.instances.size(),
          "cycle-safe ownership projection still emits every instance once");

    CHECK(organization_issue_summary(issue_bit(OrganizationIssue::GeometryMissing) |
                                     issue_bit(OrganizationIssue::PriceMissing)) ==
              "MISSING GEOMETRY, MISSING PRICE",
          "issue labels have stable UI ordering");

    AssemblyDocument large;
    large.definitions.push_back(definition("custom:virtual", "VIRTUAL PART",
                                           ComponentKind::Custom, false));
    for (Id id = 5000; id >= 1; --id)
        large.instances.push_back(instance(id, "custom:virtual", "PART", 0));
    OrganizationIndex large_index(large);
    OrganizationQuery virtual_query;
    virtual_query.offset = 2500;
    virtual_query.limit = 64;
    const OrganizationWindow virtual_page = large_index.flatten(virtual_query);
    CHECK(virtual_page.total_rows == 5001 && virtual_page.rows.size() == 64,
          "large object tree returns only the requested bounded row window");
    CHECK(virtual_page.rows.front().ordinal == 2500 &&
              virtual_page.rows.front().instance_id == 2500,
          "large-tree virtual row identity remains stable under reversed input order");

    std::printf("rechner_organization_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
