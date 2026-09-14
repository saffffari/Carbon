#include "route_display.hpp"
#include "materialize.hpp"
#include "materials.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <cctype>

namespace photon::rechner {
namespace {
constexpr double kTolerance = 1e-7;
constexpr uint32_t kSides = 12;
constexpr std::size_t kMaxPoints = 4096;
bool finite(glm::dvec3 p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
glm::dvec3 rotate(glm::dvec3 p, glm::dvec3 axis, double angle) {
    return p * std::cos(angle) + glm::cross(axis, p) * std::sin(angle) +
           axis * glm::dot(axis, p) * (1.0 - std::cos(angle));
}
struct Station { glm::dvec3 point, tangent; };
struct Corner {
    double angle = 0, radius = 0, trim = 0;
    glm::dvec3 axis{}, entry{}, center{};
};

bool tube(const RoutedPath& route, const Pose& host, EditMesh* mesh,
          double* length, std::string* error) {
    auto fail = [&](const char* text) { *error = text; return false; };
    if (route.points.size() < 2 || route.points.size() > kMaxPoints)
        return fail("Route needs 2 to 4096 control points.");
    if (!std::isfinite(route.diameter_mm) || route.diameter_mm <= 0 ||
        !std::isfinite(route.minimum_bend_radius_mm) || route.minimum_bend_radius_mm < 0)
        return fail("Recorded outer diameter must be positive; bend radius must be finite and non-negative.");
    std::vector<glm::dvec3> p;
    for (const auto& point : route.points) {
        if (!finite(point.position) || !std::isfinite(point.bend_radius_mm) || point.bend_radius_mm < 0)
            return fail("Route contains a non-finite point or invalid bend radius.");
        p.push_back(point.position);
    }
    std::vector<glm::dvec3> dirs;
    std::vector<double> lengths;
    for (std::size_t i = 1; i < p.size(); ++i) {
        const auto delta = p[i] - p[i - 1];
        const double distance = glm::length(delta);
        if (!std::isfinite(distance) || distance <= kTolerance)
            return fail("Route contains coincident or too-short adjacent points.");
        if (route.orthogonal) {
            const auto d = glm::abs(delta);
            if ((d.x > kTolerance) + (d.y > kTolerance) + (d.z > kTolerance) != 1)
                return fail("Recorded orthogonal route has a diagonal segment.");
        }
        dirs.push_back(delta / distance); lengths.push_back(distance);
    }
    std::vector<Corner> corners(p.size());
    for (std::size_t i = 1; i + 1 < p.size(); ++i) {
        auto& c = corners[i];
        const double cosine = std::clamp(glm::dot(dirs[i - 1], dirs[i]), -1.0, 1.0);
        if (cosine > 1.0 - 1e-12) continue;
        if (cosine < -1.0 + 1e-9) return fail("A reversing route cannot form a regular round tube.");
        c.angle = std::acos(cosine);
        c.radius = std::max(route.points[i].bend_radius_mm, route.minimum_bend_radius_mm);
        if (c.radius <= route.diameter_mm * .5)
            return fail("Each bend needs a recorded centerline radius greater than half the outer diameter.");
        c.trim = c.radius * std::tan(c.angle * .5);
        c.axis = glm::normalize(glm::cross(dirs[i - 1], dirs[i]));
        c.entry = p[i] - dirs[i - 1] * c.trim;
        c.center = c.entry + glm::normalize(dirs[i] - cosine * dirs[i - 1]) * c.radius;
    }
    *length = 0;
    for (std::size_t i = 0; i < lengths.size(); ++i) {
        const double straight = lengths[i] - corners[i].trim - corners[i + 1].trim;
        if (straight < -kTolerance) return fail("Adjacent bend radii do not fit on a route segment.");
        *length += std::max(straight, 0.0) + corners[i + 1].angle * corners[i + 1].radius;
    }
    std::vector<Station> stations{{p.front(), dirs.front()}};
    auto add = [&](glm::dvec3 point, glm::dvec3 tangent) {
        if (glm::distance(stations.back().point, point) > kTolerance)
            stations.push_back({point, tangent});
    };
    for (std::size_t i = 1; i + 1 < p.size(); ++i) {
        const auto& c = corners[i];
        if (!c.angle) continue;
        add(c.entry, dirs[i - 1]);
        const unsigned steps = std::max(2u, unsigned(std::ceil(c.angle / (std::numbers::pi / 16))));
        for (unsigned j = 1; j <= steps; ++j) {
            const double angle = c.angle * double(j) / steps;
            add(c.center + rotate(c.entry - c.center, c.axis, angle),
                rotate(dirs[i - 1], c.axis, angle));
        }
    }
    add(p.back(), dirs.back());
    const double radius = route.diameter_mm * .5;
    auto tangent = stations.front().tangent;
    glm::dvec3 u = glm::normalize(glm::cross(tangent,
        std::abs(tangent.z) < .9 ? glm::dvec3(0,0,1) : glm::dvec3(0,1,0)));
    for (const auto& station : stations) {
        const auto axis = glm::cross(tangent, station.tangent);
        const double sine = glm::length(axis);
        if (sine > 1e-12) u = rotate(u, axis / sine,
            std::atan2(sine, glm::dot(tangent, station.tangent)));
        tangent = station.tangent;
        u = glm::normalize(u - tangent * glm::dot(u, tangent));
        const auto v = glm::cross(tangent, u);
        for (unsigned j = 0; j < kSides; ++j) {
            const double angle = 2 * std::numbers::pi * j / kSides;
            const auto local = station.point + radius * (std::cos(angle) * u + std::sin(angle) * v);
            const auto world = host.origin + host.orientation * local;
            if (!finite(world) || !finite(glm::dvec3(glm::vec3(world))))
                return fail("Route coordinates exceed the finite viewport range.");
            mesh->pos.emplace_back(world);
        }
    }
    for (uint32_t i = 0; i + 1 < stations.size(); ++i)
        for (uint32_t j = 0; j < kSides; ++j) {
            const uint32_t a = i * kSides + j, c = i * kSides + (j + 1) % kSides;
            mesh->tris.emplace_back(a, c, a + kSides);
            mesh->tris.emplace_back(c, c + kSides, a + kSides);
        }
    const uint32_t first = uint32_t(mesh->pos.size());
    mesh->pos.emplace_back(host.origin + host.orientation * p.front());
    mesh->pos.emplace_back(host.origin + host.orientation * p.back());
    const uint32_t last_ring = uint32_t(stations.size() - 1) * kSides;
    for (uint32_t j = 0; j < kSides; ++j) {
        mesh->tris.emplace_back(first, (j + 1) % kSides, j);
        mesh->tris.emplace_back(first + 1, last_ring + j, last_ring + (j + 1) % kSides);
    }
    mesh->tri_material.assign(mesh->tris.size(), 6); // dark, non-emissive insulation
    mesh->tri_solid.assign(mesh->tris.size(), 0);
    for (const auto& t : mesh->tris) {
        const auto a = glm::dvec3(mesh->pos[t.x]), b = glm::dvec3(mesh->pos[t.y]), c = glm::dvec3(mesh->pos[t.z]);
        if (glm::length(glm::cross(b - a, c - a)) <= 0)
            return fail("Float viewport conversion collapses cable geometry at these coordinates.");
    }
    mesh->rebuild_topology();
    return true;
}
}

RouteDisplayResult build_route_display(const AssemblyDocument& doc) {
    RouteDisplayResult out;
    std::vector<const RoutedPath*> routes;
    for (const auto& route : doc.routes) routes.push_back(&route);
    std::sort(routes.begin(), routes.end(), [](auto* a, auto* b) { return a->id < b->id; });
    std::vector<uint32_t> solids;
    std::set<Id> seen;
    auto issue = [&](const RoutedPath& route, const std::string& message, bool error = true) {
        out.issues.push_back({error ? IssueSeverity::Error : IssueSeverity::Warning,
                             error ? "ROUTE_DISPLAY_REJECTED" : "ROUTE_DISPLAY_LIMIT",
                             "route:" + std::to_string(route.id), message});
    };
    for (const auto* route : routes) {
        if (!route->id || !seen.insert(route->id).second) {
            issue(*route, "Route identity is missing or duplicated."); continue;
        }
        Pose host;
        std::string error;
        if (route->host_instance && !doc.world_pose(route->host_instance, &host, &error)) {
            issue(*route, error); continue;
        }
        RouteDisplayRecord record;
        record.route_id = route->id; record.color = route->color;
        record.diameter_mm = route->diameter_mm;
        bool endpoints_ok = true;
        for (const auto& wire : doc.wires) if (wire.route == route->id) {
            record.wires.push_back(wire.id); record.nets.push_back(wire.net);
            if (record.color.empty()) record.color = wire.color;
            Pose from, to;
            if (!doc.port_world_pose(wire.from, &from, &error) ||
                !doc.port_world_pose(wire.to, &to, &error)) {
                issue(*route, "Wire " + std::to_string(wire.id) + ": " + error);
                endpoints_ok = false; continue;
            }
            if (route->points.size() < 2) { endpoints_ok = false; continue; }
            const auto a = host.origin + host.orientation * route->points.front().position;
            const auto b = host.origin + host.orientation * route->points.back().position;
            const bool match = (glm::distance(a, from.origin) <= .1 && glm::distance(b, to.origin) <= .1) ||
                               (glm::distance(b, from.origin) <= .1 && glm::distance(a, to.origin) <= .1);
            if (!match) {
                // A shared trunk may terminate before its individual fan-outs.
                issue(*route, "Wire " + std::to_string(wire.id) +
                              " pins do not match route ends within 0.1 mm; no fan-out is inferred.", false);
                endpoints_ok = false;
            }
        }
        record.bundle_envelope = record.wires.size() > 1;
        if (!endpoints_ok && !record.bundle_envelope) continue;
        if (record.bundle_envelope)
            issue(*route, "BUNDLE ENVELOPE ONLY: conductor packing, individual diameters and fan-outs are unresolved.", false);
        if (record.wires.empty())
            issue(*route, "Recorded route envelope has no per-pin conductor association.", false);
        EditMesh mesh;
        if (!tube(*route, host, &mesh, &record.centerline_length_mm, &error)) {
            issue(*route, error); continue;
        }
        bool recognized = false;
        const uint8_t material = wire_material(record.color, &recognized);
        mesh.tri_material.assign(mesh.tris.size(), material);
        if (!recognized) issue(*route, "Recorded color is absent or outside the wire palette; neutral insulation displayed, original color retained.", false);
        record.solid = uint32_t(out.records.size());
        const auto base = uint32_t(out.mesh.pos.size());
        out.mesh.pos.insert(out.mesh.pos.end(), mesh.pos.begin(), mesh.pos.end());
        for (auto t : mesh.tris) out.mesh.tris.push_back(t + glm::uvec3(base));
        out.mesh.tri_material.insert(out.mesh.tri_material.end(), mesh.tri_material.begin(), mesh.tri_material.end());
        solids.insert(solids.end(), mesh.tris.size(), record.solid);
        std::sort(record.wires.begin(), record.wires.end());
        std::sort(record.nets.begin(), record.nets.end());
        record.nets.erase(std::unique(record.nets.begin(), record.nets.end()), record.nets.end());
        out.records.push_back(std::move(record));
    }
    out.mesh.rebuild_topology(30.0f, nullptr, solids.empty() ? nullptr : &solids);
    return out;
}

void append_route_display(const AssemblyDocument& document, FlattenedAssembly* assembly) {
    if (!assembly) return;
    auto routes = build_route_display(document);
    for (const auto& issue : routes.issues) {
        assembly->diagnostics.push_back({RenderDiagnosticSeverity::Warning,
            issue.code, 0, issue.path, issue.message});
    }
    if (routes.mesh.empty()) return;
    const auto base = uint32_t(assembly->mesh.pos.size());
    const auto solid_base = assembly->mesh.solid_count;
    auto seeds = assembly->mesh.tri_solid;
    auto face_seeds = assembly->mesh.tri_face;
    assembly->mesh.pos.insert(assembly->mesh.pos.end(), routes.mesh.pos.begin(), routes.mesh.pos.end());
    for (auto t : routes.mesh.tris) assembly->mesh.tris.push_back(t + glm::uvec3(base));
    for (auto s : routes.mesh.tri_solid) seeds.push_back(s + solid_base);
    face_seeds.insert(face_seeds.end(), routes.mesh.tris.size(), EditMesh::kNone);
    assembly->mesh.tri_material.insert(assembly->mesh.tri_material.end(),
        routes.mesh.tri_material.begin(), routes.mesh.tri_material.end());
    for (auto& route : routes.records) {
        route.solid += solid_base;
        SolidOwner owner;
        owner.route_id = route.route_id;
        owner.wire_ids = std::move(route.wires);
        owner.net_ids = std::move(route.nets);
        owner.route_color = std::move(route.color);
        owner.bundle_envelope = route.bundle_envelope;
        owner.diameter_mm = route.diameter_mm;
        owner.centerline_length_mm = route.centerline_length_mm;
        assembly->solid_owners.push_back(std::move(owner));
    }
    assembly->mesh.rebuild_topology(30.0f, &face_seeds, &seeds);
}

} // namespace photon::rechner
