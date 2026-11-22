#pragma once
// Supplier-neutral, lightweight assembly records for the Rechner system.
//
// These records own design intent.  Imported CAD meshes, routed geometry,
// rendered light emitters, and joint previews are derived caches.  The model
// deliberately records mates and joints without becoming a general constraint
// solver: tools may seat/re-seat a component, then store the resulting Pose.

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace photon::rechner {

using Id = std::uint64_t;
constexpr Id kInvalidId = 0;

// All canonical assembly dimensions are millimeters and double precision.
struct Pose {
    glm::dvec3 origin{0.0};
    glm::dquat orientation{1.0, 0.0, 0.0, 0.0}; // local -> parent
};

Pose compose(const Pose& parent, const Pose& local);
glm::dvec3 transform_point(const Pose& pose, const glm::dvec3& point);

enum class ComponentKind {
    Profile,
    Connector,
    Fastener,
    Panel,
    Electrical,
    Light,
    Motion,
    CableHardware,
    Rod,
    Purchased,
    Custom,
    // A group of components: it carries its children and has no geometry,
    // supplier or price of its own (DESIGN.md "One tree").
    Assembly,
};

enum class PurchaseUnit { Each, Set, Millimeter, Meter };

enum class PortKind {
    Generic,
    Plane,
    Axis,
    Point,
    Slot,
    ThreadedHole,
    Fastener,
    Electrical,
    Optical,
    TensionAnchor,
    JointAxis,
};

enum class PortGender { Neutral, Male, Female };

enum class ElectricalRole {
    Passive,
    Positive,
    Negative,
    Power,
    Ground,
    Signal,
    Data,
    Shield,
};

enum class PinDirection { Passive, Input, Output, Bidirectional, PowerInput, PowerOutput };

enum class MateKind {
    Coincident,
    Concentric,
    Insert,
    Slot,
    Fastened,
    CableAnchor,
    ElectricalConnection,
};

enum class JointKind { Fixed, Revolute, Prismatic, Cylindrical, Ball, Planar };

enum class RouteKind { ElectricalWire, SculpturalWire, RigidRod, CableGuide };

enum class ProcurementStatus {
    Planned,
    Quoted,
    Ordered,
    Shipped,
    Delivered,
    Cancelled,
};

struct Attribute {
    std::string key;
    std::string label;
    std::string text;
    double number = 0.0;
    std::string unit;
    bool has_number = false;
};

struct SupplierPart {
    std::string supplier;             // item24, mcmaster, amazon, ...
    std::string sku;                  // supplier order/article number
    std::string manufacturer;
    std::string manufacturer_part_no;
    std::string product_url;
    std::string cad_url;
    std::string catalog_revision;
    std::string provenance;           // official bulk catalog, user entry, ...
    std::string last_verified_utc;    // ISO-8601 text; empty = never checked
    bool verified = false;
};

struct GeometryAsset {
    std::string uri;                  // local path or content-addressed URI
    std::string format;               // step, stl, obj, ...
    std::string sha256;
    bool exact_cad = false;            // true only for retained exact CAD
};

struct PriceSnapshot {
    std::string supplier;
    std::string sku;
    double unit_price = 0.0;
    std::string currency;
    double minimum_quantity = 1.0;
    std::string availability;
    std::string captured_at_utc;
    std::string source_url;
};

struct PortDefinition {
    std::string key;
    std::string label;
    PortKind kind = PortKind::Generic;
    Pose local_pose;
    std::string interface_key;        // e.g. item-line8-slot, m6, jst-xh
    PortGender gender = PortGender::Neutral;
    std::string thread;
    double diameter_mm = 0.0;
};

// Electrical pins are explicitly tied to a 3D port.  A component can thus
// drive both the wiring diagram and the model-space route from one identity.
struct ElectricalPin {
    std::string port_key;
    std::string pin;
    std::string label;
    std::string signal;
    ElectricalRole role = ElectricalRole::Passive;
    double max_voltage = 0.0;
    double max_current_a = 0.0;
    PinDirection direction = PinDirection::Passive;
    std::vector<std::string> aliases;
    std::vector<std::string> capabilities;
    double logic_voltage = 0.0;
    bool required = false;
    bool five_volt_tolerant = false;
};

struct SolidMaterialOverride {
    std::uint32_t source_solid = 0;
    std::string preset;
};

struct ComponentMaterialPolicy {
    std::string default_preset;
    std::vector<SolidMaterialOverride> solid_overrides;
};

struct LightSpec {
    std::string positive_port;
    std::string negative_port;
    double nominal_voltage = 0.0;
    double power_w = 0.0;
    double lumens = 0.0;
    double color_temperature_k = 0.0;
    glm::dvec3 rgb{1.0};
};

// A definition is a catalog snapshot.  Instances never own duplicate meshes;
// all instances of a definition share GeometryAsset-derived render data.
struct ComponentDefinition {
    std::string key;                  // stable namespaced key, not display text
    std::string name;
    ComponentKind kind = ComponentKind::Purchased;
    std::vector<std::string> category_path;
    std::vector<std::string> tags;
    SupplierPart supplier_part;
    GeometryAsset geometry;
    std::vector<Attribute> attributes;
    std::vector<PortDefinition> ports;
    std::vector<ElectricalPin> pins;
    ComponentMaterialPolicy materials;
    std::optional<LightSpec> light;
    PurchaseUnit purchase_unit = PurchaseUnit::Each;
    double mass_kg = 0.0;
    bool purchasable = true;
    std::vector<PriceSnapshot> prices;
};

struct Collection {
    Id id = kInvalidId;
    Id parent = kInvalidId;
    std::string name;
    std::string semantic_role;        // frame, enclosure, power, lighting, ...
    bool visible = true;
    bool locked = false;
};

// How a component is held inside its parent (DESIGN.md "One tree"). The tree
// is a kinematic tree: one parent, one typed link, nothing to solve.
enum class HoldKind { Rigid, Revolute, Slider };

struct Hold {
    HoldKind kind = HoldKind::Rigid;
    // Revolute and Slider only. `origin` and `axis` are in the PARENT's
    // coordinates and stay put when the component moves; `position` is
    // degrees or millimetres from where the link was declared. The instance
    // pose always holds the current placement, so nothing else has to know.
    glm::dvec3 origin{0.0};
    glm::dvec3 axis{0.0, 0.0, 1.0};
    double position = 0.0;
    bool limited = false;
    double lower = 0.0;
    double upper = 0.0;
};

struct ComponentInstance {
    Id id = kInvalidId;
    std::string definition_key;
    Id parent_instance = kInvalidId;  // the component tree: carried by this one
    Id collection = kInvalidId;       // orthogonal semantic organization
    Pose pose;                        // local to the parent
    std::string name;
    std::vector<Attribute> configuration;
    double quantity = 1.0;
    double cut_length_mm = 0.0;       // profiles/cut stock; 0 = not applicable
    bool enabled = true;
    bool include_in_bom = true;
    Hold hold;                        // how it may move inside the parent
                                      // (last: older code fills the rest by position)
};

struct PortRef {
    Id instance = kInvalidId;
    std::string port;

    friend bool operator==(const PortRef&, const PortRef&) = default;
};

struct Mate {
    Id id = kInvalidId;
    std::string name;
    MateKind kind = MateKind::Coincident;
    PortRef a;
    PortRef b;
    double offset_mm = 0.0;
    double angle_deg = 0.0;
    bool flip = false;
    bool seated = true;
};

struct ElectricalNet {
    Id id = kInvalidId;
    std::string name;
    std::string signal;
    std::string color;
    std::vector<PortRef> terminals;
};

struct RoutePoint {
    glm::dvec3 position{0.0};
    double bend_radius_mm = 0.0;
    bool locked = false;
};

// World-space when host_instance == 0, otherwise local to that instance.
struct RoutedPath {
    Id id = kInvalidId;
    Id host_instance = kInvalidId;
    std::string name;
    RouteKind kind = RouteKind::ElectricalWire;
    std::vector<RoutePoint> points;
    std::string material_definition;  // purchasable wire/rod/cable stock
    std::string color;
    double diameter_mm = 0.0;
    double minimum_bend_radius_mm = 0.0;
    double cut_allowance_mm = 0.0;
    bool orthogonal = false;          // rectilinear X/Y/Z path invariant
};

struct Wire {
    Id id = kInvalidId;
    std::string name;
    Id net = kInvalidId;
    PortRef from;
    PortRef to;
    Id route = kInvalidId;
    std::string wire_definition;      // overrides route stock when non-empty
    std::string gauge;
    std::string color;
    double slack_mm = 0.0;
};

struct PowerSource {
    Id id = kInvalidId;
    Id instance = kInvalidId;
    PortRef positive;
    PortRef negative;
    double voltage = 0.0;
    double max_current_a = 0.0;
    bool enabled = true;
};

// The emitter belongs to a physical light instance; terminals may be on that
// instance or on a separate driver component.
struct LightEmitter {
    Id id = kInvalidId;
    Id instance = kInvalidId;
    PortRef positive;
    PortRef negative;
    double nominal_voltage = 0.0;     // 0 = inherit ComponentDefinition light
    double intensity_scale = 1.0;
    bool enabled = true;
};

struct JointLimit {
    bool enabled = false;
    double lower = 0.0;               // degrees or mm, by JointKind
    double upper = 0.0;
};

struct KinematicJoint {
    Id id = kInvalidId;
    std::string name;
    JointKind kind = JointKind::Fixed;
    Id parent_instance = kInvalidId;
    Id child_instance = kInvalidId;
    std::string parent_port;
    std::string child_port;
    glm::dvec3 axis{0.0, 0.0, 1.0};  // parent-port local coordinates
    JointLimit limit;
    double position = 0.0;
    bool enabled = true;
};

struct TensionCable {
    Id id = kInvalidId;
    std::string name;
    PortRef start;
    PortRef finish;
    Id route = kInvalidId;            // optional guides; 0 = direct anchor line
    std::string cable_definition;
    std::string start_hardware_definition;
    std::string finish_hardware_definition;
    double diameter_mm = 0.0;
    double pretension_n = 0.0;
    double minimum_break_load_n = 0.0;
    double cut_allowance_mm = 0.0;
    bool structural = false;          // false = aesthetic, still real hardware
};

struct ProcurementRecord {
    Id id = kInvalidId;
    std::string definition_key;
    Id instance = kInvalidId;
    std::string supplier;
    std::string sku;
    std::string product_url;
    double quantity = 0.0;
    ProcurementStatus status = ProcurementStatus::Planned;
    std::string quote_or_order_no;
    std::string ordered_at_utc;
    std::string expected_delivery;
    std::string delivered_at_utc;
    std::string tracking;
    double unit_price = 0.0;
    std::string currency;
    std::string notes;
};

// Enum names are stable on-disk values, not localized display strings.
const char* to_string(ComponentKind value);
const char* to_string(HoldKind value);
const char* to_string(PurchaseUnit value);
const char* to_string(PortKind value);
const char* to_string(PortGender value);
const char* to_string(ElectricalRole value);
const char* to_string(PinDirection value);
const char* to_string(MateKind value);
const char* to_string(JointKind value);
const char* to_string(RouteKind value);
const char* to_string(ProcurementStatus value);

bool parse_component_kind(const std::string& text, ComponentKind* out);
bool parse_hold_kind(const std::string& text, HoldKind* out);
bool parse_purchase_unit(const std::string& text, PurchaseUnit* out);
bool parse_port_kind(const std::string& text, PortKind* out);
bool parse_port_gender(const std::string& text, PortGender* out);
bool parse_electrical_role(const std::string& text, ElectricalRole* out);
bool parse_pin_direction(const std::string& text, PinDirection* out);
bool parse_mate_kind(const std::string& text, MateKind* out);
bool parse_joint_kind(const std::string& text, JointKind* out);
bool parse_route_kind(const std::string& text, RouteKind* out);
bool parse_procurement_status(const std::string& text, ProcurementStatus* out);

} // namespace photon::rechner
