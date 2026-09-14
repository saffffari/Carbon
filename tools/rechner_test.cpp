// Headless contract test for the supplier-neutral Rechner assembly core:
// hierarchy, ports/mates, 3D electrical nets and lights, kinematics, routed
// orthogonal wire/rod paths, tension cables, procurement/BOM, persistence,
// intentional validation failures, and legacy .aluframe migration.
#include "rechner/alu_adapter.hpp"
#include "rechner/bom.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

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

static bool near(double a, double b, double tolerance = 1e-9) {
    return std::abs(a - b) <= tolerance;
}

static PortDefinition port(const char* key, PortKind kind,
                           const glm::dvec3& origin = glm::dvec3(0.0)) {
    PortDefinition out;
    out.key = key;
    out.label = key;
    out.kind = kind;
    out.local_pose.origin = origin;
    return out;
}

static ComponentDefinition part(const char* key, const char* name, ComponentKind kind,
                                const char* supplier, const char* sku,
                                PurchaseUnit unit, double price, const char* currency) {
    ComponentDefinition out;
    out.key = key;
    out.name = name;
    out.kind = kind;
    out.supplier_part.supplier = supplier;
    out.supplier_part.sku = sku;
    out.supplier_part.product_url = std::string("https://example.invalid/") + sku;
    out.supplier_part.provenance = "headless test fixture";
    out.supplier_part.verified = true;
    out.purchase_unit = unit;
    if (price > 0.0) {
        PriceSnapshot snapshot;
        snapshot.supplier = supplier;
        snapshot.sku = sku;
        snapshot.unit_price = price;
        snapshot.currency = currency;
        snapshot.captured_at_utc = "2026-08-10T12:00:00Z";
        snapshot.source_url = out.supplier_part.product_url;
        out.prices.push_back(std::move(snapshot));
    }
    return out;
}

static AssemblyDocument fixture() {
    AssemblyDocument doc;
    doc.name = "DESK SATELLITE";
    doc.catalog_revision = "test-2026-08-10";

    ComponentDefinition profile = part("item24:profile-8-4040", "PROFILE 8 40X40",
        ComponentKind::Profile, "item24", "0.0.026.03", PurchaseUnit::Meter, 20.0, "EUR");
    profile.ports = {port("anchor", PortKind::TensionAnchor),
                     port("axis", PortKind::JointAxis)};
    doc.definitions.push_back(std::move(profile));

    ComponentDefinition psu = part("amazon:psu-12v", "12 V POWER SUPPLY",
        ComponentKind::Electrical, "amazon", "B0PSU", PurchaseUnit::Each, 18.0, "USD");
    psu.ports = {port("v+", PortKind::Electrical), port("gnd", PortKind::Electrical)};
    psu.pins = {{"v+", "1", "12 V", "+12V", ElectricalRole::Positive, 15.0, 2.0},
                {"gnd", "2", "GROUND", "GND", ElectricalRole::Ground, 15.0, 2.0}};
    psu.pins[0].direction = PinDirection::PowerOutput;
    psu.pins[0].capabilities = {"power-rail"};
    psu.pins[0].logic_voltage = 12.0;
    psu.pins[0].required = true;
    psu.materials.default_preset = "ANODIZED";
    psu.materials.solid_overrides.push_back({1, "BRASS"});
    doc.definitions.push_back(std::move(psu));

    ComponentDefinition light = part("amazon:led-bar", "12 V LED BAR", ComponentKind::Light,
        "amazon", "B0LIGHT", PurchaseUnit::Each, 12.0, "USD");
    light.ports = {port("v+", PortKind::Electrical), port("gnd", PortKind::Electrical)};
    light.pins = {{"v+", "1", "POSITIVE", "+12V", ElectricalRole::Positive, 13.2, 1.0},
                  {"gnd", "2", "GROUND", "GND", ElectricalRole::Ground, 13.2, 1.0}};
    LightSpec light_spec;
    light_spec.positive_port = "v+";
    light_spec.negative_port = "gnd";
    light_spec.nominal_voltage = 12.0;
    light_spec.power_w = 5.0;
    light_spec.lumens = 400.0;
    light.light = light_spec;
    doc.definitions.push_back(std::move(light));

    doc.definitions.push_back(part("amazon:wire-red", "22 AWG SOLID RED",
        ComponentKind::Electrical, "amazon", "B0WIRE", PurchaseUnit::Meter, 1.5, "USD"));
    doc.definitions.push_back(part("mcmaster:cable", "1 MM STAINLESS CABLE",
        ComponentKind::Rod, "mcmaster", "3461T11", PurchaseUnit::Meter, 3.0, "USD"));
    doc.definitions.push_back(part("mcmaster:eyelet", "MINI CABLE EYELET",
        ComponentKind::CableHardware, "mcmaster", "EYELET-1", PurchaseUnit::Each, 0.5, "USD"));
    doc.definitions.push_back(part("mcmaster:brass-rod", "1.6 MM BRASS ROD",
        ComponentKind::Rod, "mcmaster", "BRASS-16", PurchaseUnit::Meter, 4.0, "USD"));

    Collection structure{doc.take_id(), 0, "STRUCTURE", "frame"};
    doc.collections.push_back(structure);
    Collection electrical{doc.take_id(), 0, "ELECTRICAL", "electrical"};
    doc.collections.push_back(electrical);

    ComponentInstance rail_a;
    rail_a.id = doc.take_id(); rail_a.definition_key = "item24:profile-8-4040";
    rail_a.collection = structure.id; rail_a.name = "LEFT POST"; rail_a.cut_length_mm = 480.0;
    doc.instances.push_back(rail_a);
    ComponentInstance rail_b = rail_a;
    rail_b.id = doc.take_id(); rail_b.name = "RIGHT POST"; rail_b.pose.origin = {100.0, 0.0, 0.0};
    doc.instances.push_back(rail_b);
    ComponentInstance supply;
    supply.id = doc.take_id(); supply.definition_key = "amazon:psu-12v";
    supply.collection = electrical.id; supply.pose.origin = {0.0, 10.0, 0.0};
    doc.instances.push_back(supply);
    ComponentInstance lamp;
    lamp.id = doc.take_id(); lamp.definition_key = "amazon:led-bar";
    lamp.collection = electrical.id; lamp.parent_instance = rail_b.id;
    lamp.pose.origin = {0.0, 20.0, 30.0};
    doc.instances.push_back(lamp);

    Mate mate;
    mate.id = doc.take_id(); mate.name = "AESTHETIC STAY"; mate.kind = MateKind::CableAnchor;
    mate.a = {rail_a.id, "anchor"}; mate.b = {rail_b.id, "anchor"};
    doc.mates.push_back(mate);

    ElectricalNet positive;
    positive.id = doc.take_id(); positive.name = "+12V";
    positive.terminals = {{supply.id, "v+"}, {lamp.id, "v+"}};
    doc.nets.push_back(positive);
    ElectricalNet ground;
    ground.id = doc.take_id(); ground.name = "GND";
    ground.terminals = {{supply.id, "gnd"}, {lamp.id, "gnd"}};
    doc.nets.push_back(ground);

    RoutedPath red;
    red.id = doc.take_id(); red.name = "RED RECTILINEAR"; red.kind = RouteKind::ElectricalWire;
    red.material_definition = "amazon:wire-red"; red.color = "#ff0000";
    red.orthogonal = true; red.cut_allowance_mm = 5.0;
    red.points = {{{0, 0, 0}, 2.0, true}, {{10, 0, 0}, 2.0, false},
                  {{10, 20, 0}, 2.0, true}};
    doc.routes.push_back(red);
    RoutedPath black = red;
    black.id = doc.take_id(); black.name = "BLACK RECTILINEAR"; black.color = "#111111";
    black.points = {{{0, 0, 2}, 2.0, true}, {{12, 0, 2}, 2.0, false},
                    {{12, 20, 2}, 2.0, true}};
    doc.routes.push_back(black);

    Wire positive_wire;
    positive_wire.id = doc.take_id(); positive_wire.name = "+12V WIRE";
    positive_wire.net = positive.id; positive_wire.from = positive.terminals[0];
    positive_wire.to = positive.terminals[1]; positive_wire.route = red.id;
    positive_wire.wire_definition = "amazon:wire-red"; positive_wire.gauge = "22 AWG";
    positive_wire.color = "red"; positive_wire.slack_mm = 5.0;
    doc.wires.push_back(positive_wire);
    Wire ground_wire = positive_wire;
    ground_wire.id = doc.take_id(); ground_wire.name = "GROUND WIRE"; ground_wire.net = ground.id;
    ground_wire.from = ground.terminals[0]; ground_wire.to = ground.terminals[1];
    ground_wire.route = black.id; ground_wire.color = "black";
    doc.wires.push_back(ground_wire);

    PowerSource source;
    source.id = doc.take_id(); source.instance = supply.id;
    source.positive = {supply.id, "v+"}; source.negative = {supply.id, "gnd"};
    source.voltage = 12.0; source.max_current_a = 2.0;
    doc.power_sources.push_back(source);
    LightEmitter emitter;
    emitter.id = doc.take_id(); emitter.instance = lamp.id;
    emitter.positive = {lamp.id, "v+"}; emitter.negative = {lamp.id, "gnd"};
    doc.lights.push_back(emitter);

    KinematicJoint hinge;
    hinge.id = doc.take_id(); hinge.name = "LAMP TILT"; hinge.kind = JointKind::Revolute;
    hinge.parent_instance = rail_b.id; hinge.child_instance = lamp.id; hinge.parent_port = "axis";
    hinge.axis = {0, 1, 0}; hinge.limit = {true, -30.0, 60.0}; hinge.position = 15.0;
    doc.joints.push_back(hinge);

    TensionCable cable;
    cable.id = doc.take_id(); cable.name = "MINI STAY";
    cable.start = {rail_a.id, "anchor"}; cable.finish = {rail_b.id, "anchor"};
    cable.cable_definition = "mcmaster:cable";
    cable.start_hardware_definition = "mcmaster:eyelet";
    cable.finish_hardware_definition = "mcmaster:eyelet";
    cable.diameter_mm = 1.0; cable.pretension_n = 5.0; cable.cut_allowance_mm = 10.0;
    doc.tension_cables.push_back(cable);

    RoutedPath brass;
    brass.id = doc.take_id(); brass.name = "SATELLITE ANTENNA";
    brass.kind = RouteKind::RigidRod; brass.material_definition = "mcmaster:brass-rod";
    brass.orthogonal = true; brass.diameter_mm = 1.6; brass.cut_allowance_mm = 3.0;
    brass.points = {{{0, 0, 0}, 3.0, true}, {{0, 0, 25}, 3.0, false},
                    {{18, 0, 25}, 3.0, true}};
    doc.routes.push_back(brass);

    ProcurementRecord order;
    order.id = doc.take_id(); order.definition_key = "amazon:led-bar"; order.instance = lamp.id;
    order.supplier = "amazon"; order.sku = "B0LIGHT"; order.quantity = 1.0;
    order.status = ProcurementStatus::Shipped; order.expected_delivery = "2026-08-12";
    order.tracking = "TEST-TRACKING"; order.unit_price = 12.0; order.currency = "USD";
    doc.procurement.push_back(order);
    return doc;
}

static bool has_issue(const ValidationResult& result, const char* code) {
    for (const ValidationIssue& issue : result.issues)
        if (issue.code == code) return true;
    return false;
}

int main() {
    AssemblyDocument doc = fixture();
    const ValidationResult valid = doc.validate();
    CHECK(valid.ok(), valid.summary().c_str());
    CHECK(doc.definitions.size() == 7, "supplier-neutral definitions retained once");
    CHECK(doc.instances.size() == 4, "lightweight component instances retained");

    Pose lamp_world;
    CHECK(doc.world_pose(doc.instances[3].id, &lamp_world), "nested instance world pose resolves");
    CHECK(lamp_world.origin == glm::dvec3(100.0, 20.0, 30.0), "parent pose composes exactly");
    Pose lamp_pin;
    CHECK(doc.port_world_pose({doc.instances[3].id, "v+"}, &lamp_pin), "3D pin pose resolves");
    CHECK(lamp_pin.origin == lamp_world.origin, "pin and model share one coordinate system");

    const std::vector<LightEvaluation> lights = doc.evaluate_lights();
    CHECK(lights.size() == 1 && lights[0].state == LightPowerState::On,
          "wired 12 V source powers 12 V model light");
    CHECK(near(lights[0].applied_voltage, 12.0), "light voltage evaluates");

    CHECK(near(route_length_mm(doc.routes[0]), 30.0), "rectilinear route length");
    std::string err;
    CHECK(near(tension_cable_length_mm(doc, doc.tension_cables[0], &err), 110.0),
          "direct tension cable uses 3D anchor span plus allowance");

    const BomReport bom = make_bom(doc);
    const BomLine* profile_line = nullptr;
    const BomLine* cable_line = nullptr;
    const BomLine* light_line = nullptr;
    int eyelet_lines = 0;
    for (const BomLine& line : bom.lines) {
        if (line.definition_key == "item24:profile-8-4040") profile_line = &line;
        if (line.definition_key == "mcmaster:cable") cable_line = &line;
        if (line.definition_key == "amazon:led-bar") light_line = &line;
        if (line.definition_key == "mcmaster:eyelet") ++eyelet_lines;
    }
    CHECK(profile_line && near(profile_line->piece_quantity, 2.0) &&
              near(profile_line->required_length_mm, 960.0) &&
              near(profile_line->purchase_quantity, 0.96),
          "equal profile cuts aggregate as pieces and required stock");
    CHECK(cable_line && near(cable_line->required_length_mm, 110.0),
          "real tension cable stock reaches BOM");
    CHECK(eyelet_lines == 1, "matching cable terminations aggregate");
    CHECK(light_line && near(light_line->ordered_quantity, 1.0) &&
              light_line->expected_delivery == "2026-08-12",
          "procurement and delivery state reaches BOM");
    CHECK(!bom.totals.empty(), "multi-supplier price snapshots produce totals");

    const char* path = "/tmp/rechner_test.carbon-assembly";
    CHECK(doc.save(path, &err), err.c_str());
    AssemblyDocument back;
    CHECK(AssemblyDocument::load(path, &back, &err), err.c_str());
    CHECK(back.name == doc.name && back.next_id == doc.next_id, "document identity round-trips");
    CHECK(back.routes.size() == doc.routes.size() && back.wires.size() == doc.wires.size() &&
              back.tension_cables.size() == doc.tension_cables.size(),
          "route, wire, and cable records round-trip");
    CHECK(back.procurement[0].tracking == "TEST-TRACKING", "procurement tracking round-trips");
    const ComponentDefinition* saved_psu = back.definition("amazon:psu-12v");
    CHECK(saved_psu && saved_psu->materials.default_preset == "ANODIZED" &&
              saved_psu->materials.solid_overrides.size() == 1 &&
              saved_psu->materials.solid_overrides[0].preset == "BRASS",
          "house material policy round-trips");
    CHECK(saved_psu && saved_psu->pins[0].direction == PinDirection::PowerOutput &&
              saved_psu->pins[0].capabilities == std::vector<std::string>({"power-rail"}) &&
              saved_psu->pins[0].required,
          "rich electrical pin metadata round-trips");
    const char* quote = "/tmp/rechner_test_quote.csv";
    CHECK(write_quote_csv(quote, make_bom(back), &err), err.c_str());
    std::FILE* quote_file = std::fopen(quote, "rb");
    char head[96] = {};
    if (quote_file) { (void)!std::fread(head, 1, sizeof head - 1, quote_file); std::fclose(quote_file); }
    CHECK(std::strstr(head, "supplier;sku;description") != nullptr, "quote CSV has stable header");

    const char* item_rfq = "/tmp/rechner_test_item24_rfq.csv";
    RfqOptions item_rfq_options;
    item_rfq_options.supplier = "item24";
    CHECK(write_rfq_csv(item_rfq, make_bom(back), item_rfq_options, &err), err.c_str());
    std::FILE* rfq_file = std::fopen(item_rfq, "rb");
    char rfq_body[512] = {};
    if (rfq_file) {
        (void)!std::fread(rfq_body, 1, sizeof rfq_body - 1, rfq_file);
        std::fclose(rfq_file);
    }
    CHECK(std::strstr(rfq_body, "item24;") != nullptr,
          "supplier-filtered RFQ keeps item24 lines");
    CHECK(std::strstr(rfq_body, "amazon;") == nullptr,
          "supplier-filtered RFQ excludes other suppliers");
    std::remove(path); std::remove(quote); std::remove(item_rfq);

    AssemblyDocument bad = doc;
    bad.routes[0].points[1].position = {10, 10, 0};
    ValidationResult bad_result = bad.validate();
    CHECK(!bad_result.ok() && has_issue(bad_result, "ROUTE_NOT_ORTHOGONAL"),
          "diagonal segment rejected in an orthogonal route");
    bad = doc;
    bad.instances[1].id = bad.instances[0].id;
    bad_result = bad.validate();
    CHECK(!bad_result.ok() && has_issue(bad_result, "ID_DUPLICATE"), "duplicate IDs rejected");
    bad = doc;
    bad.wires[0].net = bad.nets[1].id;
    bad_result = bad.validate();
    CHECK(!bad_result.ok() && has_issue(bad_result, "WIRE_TERMINAL_NOT_IN_NET"),
          "wire endpoints must belong to their schematic net");
    bad = doc;
    bad.tension_cables[0].structural = true;
    bad_result = bad.validate();
    CHECK(!bad_result.ok() && has_issue(bad_result, "STRUCTURAL_CABLE_UNRATED"),
          "structural cable cannot silently omit its rating");

    alu::AluCatalog catalog;
    CHECK(alu::AluCatalog::load(alu::default_catalog_path(), &catalog, &err), err.c_str());
    alu::AluDoc legacy;
    alu::AluRail rail;
    rail.id = legacy.take_id(); rail.profile = "item-8-4040"; rail.length_mm = 480.0;
    rail.place.origin = {1.0, 2.0, 3.0}; rail.place.axis = {1.0, 0.0, 0.0};
    legacy.rails.push_back(rail);
    AssemblyDocument migrated = from_aluframe(legacy, catalog);
    CHECK(migrated.validate().ok(), "legacy Aluframe migrates to a valid Rechner document");
    CHECK(migrated.instances.size() == 1 && near(migrated.instances[0].cut_length_mm, 480.0),
          "legacy rail remains parametric cut stock");
    CHECK(migrated.definition("item24:item-8-4040") != nullptr,
          "legacy catalog key becomes a namespaced supplier definition");

    legacy.rails[0].name = "Hidden cut rail";
    legacy.rails[0].visible = false;
    alu::AluPart part;
    part.id = legacy.take_id(); part.name = "Controller panel";
    part.geometry = "project-assets/panel.ply"; part.source = "vendor/controller.step";
    part.group = "Electronics"; part.visible = false;
    legacy.parts.push_back(part);
    migrated = from_aluframe(legacy, catalog);
    CHECK(migrated.validate().ok() && migrated.instances.size() == 2,
          "version-2 free parts are retained in workshop snapshots");
    CHECK(migrated.instances[0].name == "Hidden cut rail" && migrated.instances[0].enabled,
          "rail name retained; visibility does not disable purchased quantities");
    const auto* free_part = migrated.definition("legacy:free-part:" + std::to_string(part.id));
    CHECK(free_part && free_part->geometry.uri == part.geometry && !free_part->geometry.exact_cad,
          "free-part mesh geometry and honest provenance retained");
    CHECK(migrated.instances[1].name == "Controller panel" && migrated.instances[1].enabled,
          "free-part identity retained independently of visibility");

    std::printf("rechner_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
