#include "model.hpp"

#include <array>
#include <cmath>

namespace photon::rechner {

Pose compose(const Pose& parent, const Pose& local) {
    Pose out;
    out.origin = parent.origin + parent.orientation * local.origin;
    out.orientation = glm::normalize(parent.orientation * local.orientation);
    return out;
}

glm::dvec3 transform_point(const Pose& pose, const glm::dvec3& point) {
    return pose.origin + pose.orientation * point;
}

namespace {

template <typename T>
struct EnumEntry {
    T value;
    const char* name;
};

template <typename T, std::size_t N>
const char* enum_name(T value, const std::array<EnumEntry<T>, N>& entries) {
    for (const auto& entry : entries)
        if (entry.value == value) return entry.name;
    return "unknown";
}

template <typename T, std::size_t N>
bool enum_parse(const std::string& text, const std::array<EnumEntry<T>, N>& entries,
                T* out) {
    for (const auto& entry : entries) {
        if (text == entry.name) {
            *out = entry.value;
            return true;
        }
    }
    return false;
}

constexpr std::array component_kinds{
    EnumEntry{ComponentKind::Profile, "profile"},
    EnumEntry{ComponentKind::Connector, "connector"},
    EnumEntry{ComponentKind::Fastener, "fastener"},
    EnumEntry{ComponentKind::Panel, "panel"},
    EnumEntry{ComponentKind::Electrical, "electrical"},
    EnumEntry{ComponentKind::Light, "light"},
    EnumEntry{ComponentKind::Motion, "motion"},
    EnumEntry{ComponentKind::CableHardware, "cable_hardware"},
    EnumEntry{ComponentKind::Rod, "rod"},
    EnumEntry{ComponentKind::Purchased, "purchased"},
    EnumEntry{ComponentKind::Custom, "custom"},
    EnumEntry{ComponentKind::Assembly, "assembly"},
};

constexpr std::array hold_kinds{
    EnumEntry{HoldKind::Rigid, "rigid"},
    EnumEntry{HoldKind::Revolute, "revolute"},
    EnumEntry{HoldKind::Slider, "slider"},
};

constexpr std::array purchase_units{
    EnumEntry{PurchaseUnit::Each, "each"},
    EnumEntry{PurchaseUnit::Set, "set"},
    EnumEntry{PurchaseUnit::Millimeter, "millimeter"},
    EnumEntry{PurchaseUnit::Meter, "meter"},
};

constexpr std::array port_kinds{
    EnumEntry{PortKind::Generic, "generic"},
    EnumEntry{PortKind::Plane, "plane"},
    EnumEntry{PortKind::Axis, "axis"},
    EnumEntry{PortKind::Point, "point"},
    EnumEntry{PortKind::Slot, "slot"},
    EnumEntry{PortKind::ThreadedHole, "threaded_hole"},
    EnumEntry{PortKind::Fastener, "fastener"},
    EnumEntry{PortKind::Electrical, "electrical"},
    EnumEntry{PortKind::Optical, "optical"},
    EnumEntry{PortKind::TensionAnchor, "tension_anchor"},
    EnumEntry{PortKind::JointAxis, "joint_axis"},
};

constexpr std::array port_genders{
    EnumEntry{PortGender::Neutral, "neutral"},
    EnumEntry{PortGender::Male, "male"},
    EnumEntry{PortGender::Female, "female"},
};

constexpr std::array electrical_roles{
    EnumEntry{ElectricalRole::Passive, "passive"},
    EnumEntry{ElectricalRole::Positive, "positive"},
    EnumEntry{ElectricalRole::Negative, "negative"},
    EnumEntry{ElectricalRole::Power, "power"},
    EnumEntry{ElectricalRole::Ground, "ground"},
    EnumEntry{ElectricalRole::Signal, "signal"},
    EnumEntry{ElectricalRole::Data, "data"},
    EnumEntry{ElectricalRole::Shield, "shield"},
};

constexpr std::array pin_directions{
    EnumEntry{PinDirection::Passive, "passive"},
    EnumEntry{PinDirection::Input, "input"},
    EnumEntry{PinDirection::Output, "output"},
    EnumEntry{PinDirection::Bidirectional, "bidirectional"},
    EnumEntry{PinDirection::PowerInput, "power_input"},
    EnumEntry{PinDirection::PowerOutput, "power_output"},
};

constexpr std::array mate_kinds{
    EnumEntry{MateKind::Coincident, "coincident"},
    EnumEntry{MateKind::Concentric, "concentric"},
    EnumEntry{MateKind::Insert, "insert"},
    EnumEntry{MateKind::Slot, "slot"},
    EnumEntry{MateKind::Fastened, "fastened"},
    EnumEntry{MateKind::CableAnchor, "cable_anchor"},
    EnumEntry{MateKind::ElectricalConnection, "electrical_connection"},
};

constexpr std::array joint_kinds{
    EnumEntry{JointKind::Fixed, "fixed"},
    EnumEntry{JointKind::Revolute, "revolute"},
    EnumEntry{JointKind::Prismatic, "prismatic"},
    EnumEntry{JointKind::Cylindrical, "cylindrical"},
    EnumEntry{JointKind::Ball, "ball"},
    EnumEntry{JointKind::Planar, "planar"},
};

constexpr std::array route_kinds{
    EnumEntry{RouteKind::ElectricalWire, "electrical_wire"},
    EnumEntry{RouteKind::SculpturalWire, "sculptural_wire"},
    EnumEntry{RouteKind::RigidRod, "rigid_rod"},
    EnumEntry{RouteKind::CableGuide, "cable_guide"},
};

constexpr std::array procurement_statuses{
    EnumEntry{ProcurementStatus::Planned, "planned"},
    EnumEntry{ProcurementStatus::Quoted, "quoted"},
    EnumEntry{ProcurementStatus::Ordered, "ordered"},
    EnumEntry{ProcurementStatus::Shipped, "shipped"},
    EnumEntry{ProcurementStatus::Delivered, "delivered"},
    EnumEntry{ProcurementStatus::Cancelled, "cancelled"},
};

} // namespace

const char* to_string(ComponentKind v) { return enum_name(v, component_kinds); }
const char* to_string(PurchaseUnit v) { return enum_name(v, purchase_units); }
const char* to_string(PortKind v) { return enum_name(v, port_kinds); }
const char* to_string(PortGender v) { return enum_name(v, port_genders); }
const char* to_string(ElectricalRole v) { return enum_name(v, electrical_roles); }
const char* to_string(PinDirection v) { return enum_name(v, pin_directions); }
const char* to_string(MateKind v) { return enum_name(v, mate_kinds); }
const char* to_string(JointKind v) { return enum_name(v, joint_kinds); }
const char* to_string(HoldKind v) { return enum_name(v, hold_kinds); }
const char* to_string(RouteKind v) { return enum_name(v, route_kinds); }
const char* to_string(ProcurementStatus v) { return enum_name(v, procurement_statuses); }

bool parse_component_kind(const std::string& s, ComponentKind* v) {
    return enum_parse(s, component_kinds, v);
}
bool parse_purchase_unit(const std::string& s, PurchaseUnit* v) {
    return enum_parse(s, purchase_units, v);
}
bool parse_port_kind(const std::string& s, PortKind* v) {
    return enum_parse(s, port_kinds, v);
}
bool parse_port_gender(const std::string& s, PortGender* v) {
    return enum_parse(s, port_genders, v);
}
bool parse_electrical_role(const std::string& s, ElectricalRole* v) {
    return enum_parse(s, electrical_roles, v);
}
bool parse_pin_direction(const std::string& s, PinDirection* v) {
    return enum_parse(s, pin_directions, v);
}
bool parse_mate_kind(const std::string& s, MateKind* v) {
    return enum_parse(s, mate_kinds, v);
}
bool parse_hold_kind(const std::string& s, HoldKind* v) {
    return enum_parse(s, hold_kinds, v);
}
bool parse_joint_kind(const std::string& s, JointKind* v) {
    return enum_parse(s, joint_kinds, v);
}
bool parse_route_kind(const std::string& s, RouteKind* v) {
    return enum_parse(s, route_kinds, v);
}
bool parse_procurement_status(const std::string& s, ProcurementStatus* v) {
    return enum_parse(s, procurement_statuses, v);
}

} // namespace photon::rechner
