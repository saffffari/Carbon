#include "geom/op_json.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace photon::geom {
namespace {
using J = alu::JValue;
struct Invalid : std::runtime_error {
    using std::runtime_error::runtime_error;
};
const J &require(const J &j, const char *key) {
    const auto *value = j.get(key);
    if (!value)
        throw Invalid(std::string("Missing ") + key);
    return *value;
}
double number(const J &j) {
    if (j.kind != J::Kind::Number || !std::isfinite(j.number))
        throw Invalid("Expected finite number");
    return j.number;
}
uint32_t integer(const J &j) {
    double n = number(j);
    if (n < 0 || n > 0xfffffffeu || std::floor(n) != n)
        throw Invalid("Expected unsigned entity ID");
    return uint32_t(n);
}
glm::dvec3 vector(const J &j, double scale = 1) {
    if (!j.is_array() || j.array.size() != 3)
        throw Invalid("Expected three coordinates");
    return {number(j.array[0]) * scale, number(j.array[1]) * scale, number(j.array[2]) * scale};
}
std::vector<uint32_t> ids(const J &j, const char *key) {
    const J &array = require(j, key);
    if (!array.is_array() || array.array.empty() || array.array.size() > 10000)
        throw Invalid(std::string(key) + " must be 1..10000 entity IDs");
    std::vector<uint32_t> values;
    std::set<uint32_t> seen;
    for (const auto &item : array.array) {
        const auto id = integer(item);
        if (!seen.insert(id).second)
            throw Invalid("Duplicate entity ID");
        values.push_back(id);
    }
    return values;
}
PlaneFrame frame(const J &j, double scale) {
    const auto origin = vector(require(j, "origin"), scale);
    const auto normal = vector(require(j, "normal"));
    if (glm::length(normal) < 1e-12)
        throw Invalid("Plane normal must be nonzero");
    auto result = PlaneFrame::from_normal(origin, normal);
    if (const auto *x = j.get("x_axis")) {
        auto axis = vector(*x);
        if (glm::length(axis) < 1e-12)
            throw Invalid("Plane x axis must be nonzero");
        axis = glm::normalize(axis);
        if (std::abs(glm::dot(axis, result.z)) > 1e-8)
            throw Invalid("Plane x axis must be perpendicular to normal");
        result.x = axis;
        result.y = glm::cross(result.z, axis);
    }
    return result;
}
Profile profile(const J &j, double scale) {
    const auto &loops = require(j, "loops");
    if (!loops.is_array() || loops.array.empty() || loops.array.size() > 256)
        throw Invalid("Expected 1..256 profile loops");
    Profile result;
    size_t count = 0;
    for (const auto &loop : loops.array) {
        if (!loop.is_array() || loop.array.size() < 3 || (count += loop.array.size()) > 16384)
            throw Invalid("Profile loops need at least three points; limit is 16384 points");
        std::vector<glm::dvec2> points;
        for (const auto &point : loop.array) {
            if (!point.is_array() || point.array.size() != 2)
                throw Invalid("Expected two profile coordinates");
            points.emplace_back(number(point.array[0]) * scale, number(point.array[1]) * scale);
        }
        result.loops.push_back(std::move(points));
    }
    return result;
}
bool flag(const J &j, const char *key, bool fallback) {
    const auto *value = j.get(key);
    if (!value)
        return fallback;
    if (value->kind != J::Kind::Bool)
        throw Invalid(std::string(key) + " must be boolean");
    return value->boolean;
}
} // namespace
bool parse_operation(const J &j, GeometryOp *out, std::string *error) {
    try {
        if (!out || !j.is_object())
            throw Invalid("Operation must be an object");
        std::set<std::string> keys;
        for (const auto &key : j.keys)
            if (!keys.insert(key).second)
                throw Invalid("Duplicate operation field");
        const std::string units = j.str("units");
        double scale = 1;
        if (units == "mm")
            scale = 1;
        else if (units == "in")
            scale = 25.4;
        else if (units == "m")
            scale = 1000;
        else
            throw Invalid("Explicit units required: mm, in, or m");
        const auto type = j.str("type");
        std::set<std::string> allowed{"type", "units"};
        auto allow = [&](std::initializer_list<const char *> names) {
            for (auto name : names)
                allowed.insert(name);
        };
        if (type == "transform")
            allow({"bodies", "matrix"});
        else if (type == "delete")
            allow({"bodies"});
        else if (type == "offset_face")
            allow({"face", "distance"});
        else if (type == "chamfer")
            allow({"edges", "distance"});
        else if (type == "boolean")
            allow({"lhs", "rhs", "mode"});
        else if (type == "hole")
            allow({"origin", "normal", "x_axis", "diameter", "through", "depth", "targets"});
        else if (type == "pocket")
            allow({"origin", "normal", "x_axis", "loops", "depth", "targets"});
        else if (type == "extrude")
            allow({"origin", "normal", "x_axis", "loops", "distance", "mode", "targets"});
        else if (type == "split")
            allow({"bodies", "origin", "normal", "x_axis"});
        else if (type == "mirror")
            allow({"bodies", "origin", "normal", "x_axis", "keep_original"});
        else if (type == "linear_pattern")
            allow({"bodies", "step", "count"});
        else if (type == "circular_pattern")
            allow({"bodies", "origin", "normal", "step_degrees", "count"});
        for (const auto &key : j.keys)
            if (!allowed.contains(key))
                throw Invalid("Unknown operation field: " + key);
        auto distance = [&](const char *key) { return number(require(j, key)) * scale; };
        GeometryOp op;
        if (type == "transform") {
            TransformBodies value;
            value.bodies = ids(j, "bodies");
            const auto &m = require(j, "matrix");
            if (!m.is_array() || m.array.size() != 16)
                throw Invalid("Matrix needs 16 column-major values");
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    value.matrix[c][r] =
                        number(m.array[size_t(c * 4 + r)]) * (c == 3 && r < 3 ? scale : 1);
            if (value.matrix[0][3] != 0 || value.matrix[1][3] != 0 || value.matrix[2][3] != 0 ||
                value.matrix[3][3] != 1)
                throw Invalid("Transform must be affine");
            op = value;
        } else if (type == "delete")
            op = DeleteBodies{ids(j, "bodies")};
        else if (type == "offset_face")
            op = OffsetFace{integer(require(j, "face")), distance("distance")};
        else if (type == "chamfer")
            op = ChamferEdges{ids(j, "edges"), distance("distance")};
        else if (type == "boolean") {
            const auto mode = j.str("mode");
            if (mode != "union" && mode != "difference" && mode != "intersection")
                throw Invalid("Invalid boolean mode");
            op = BooleanBodies{ids(j, "lhs"), ids(j, "rhs"),
                               mode == "union"        ? BodyBool::Union
                               : mode == "difference" ? BodyBool::Difference
                                                      : BodyBool::Intersection};
        } else if (type == "hole") {
            Hole value;
            value.frame = frame(j, scale);
            value.diameter = distance("diameter");
            value.through = flag(j, "through", true);
            value.depth = value.through ? 0 : distance("depth");
            value.targets = ids(j, "targets");
            op = value;
        } else if (type == "pocket") {
            op = Pocket{profile(j, scale), frame(j, scale), distance("depth"), ids(j, "targets")};
        } else if (type == "extrude") {
            const auto mode = j.str("mode");
            if (mode != "add" && mode != "cut" && mode != "intersect")
                throw Invalid("Invalid extrusion mode");
            ExtrudeProfile value;
            value.profile = profile(j, scale);
            value.frame = frame(j, scale);
            value.distance = distance("distance");
            value.mode = mode == "add"   ? BoolMode::Add
                         : mode == "cut" ? BoolMode::Cut
                                         : BoolMode::Intersect;
            if (j.get("targets"))
                value.targets = ids(j, "targets");
            else if (value.mode != BoolMode::Add)
                throw Invalid("Cut/intersect require explicit targets");
            op = value;
        } else if (type == "split")
            op = SplitBodies{ids(j, "bodies"), frame(j, scale)};
        else if (type == "mirror")
            op = MirrorBodies{ids(j, "bodies"), frame(j, scale), flag(j, "keep_original", true)};
        else if (type == "linear_pattern") {
            auto count = integer(require(j, "count"));
            if (count < 2 || count > 1000)
                throw Invalid("Pattern count must be 2..1000");
            op = LinearPattern{ids(j, "bodies"), vector(require(j, "step"), scale), count};
        } else if (type == "circular_pattern") {
            auto count = integer(require(j, "count"));
            if (count < 2 || count > 1000)
                throw Invalid("Pattern count must be 2..1000");
            op = CircularPattern{ids(j, "bodies"), vector(require(j, "origin"), scale),
                                 vector(require(j, "normal")), number(require(j, "step_degrees")),
                                 count};
        } else
            throw Invalid("Unknown geometry operation type");
        *out = std::move(op);
        if (error)
            error->clear();
        return true;
    } catch (const std::exception &e) {
        if (error)
            *error = e.what();
        return false;
    }
}
} // namespace photon::geom
