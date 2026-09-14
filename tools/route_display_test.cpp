#include "rechner/route_display.hpp"
#include "rechner/materialize.hpp"
#include "materials.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <numbers>

using namespace photon;
using namespace photon::rechner;
static int checks = 0, failed = 0;
#define CHECK(x, label) do { ++checks; if (!(x)) { ++failed; std::fprintf(stderr, "FAIL: %s\n", label); } } while (0)

static AssemblyDocument fixture() {
    AssemblyDocument doc;
    ComponentDefinition definition; definition.key = "pins";
    PortDefinition a, b; a.key = "a"; b.key = "b";
    a.kind = b.kind = PortKind::Electrical;
    b.local_pose.origin = {20,20,0}; definition.ports = {a,b};
    doc.definitions = {definition};
    ComponentInstance instance; instance.id = 1; instance.definition_key = "pins";
    doc.instances = {instance};
    RoutedPath path; path.id = 2; path.name = "signal"; path.color = "red";
    path.diameter_mm = 2; path.minimum_bend_radius_mm = 4; path.orthogonal = true;
    path.points = {{{0,0,0}}, {{20,0,0}}, {{20,20,0}}}; doc.routes = {path};
    Wire wire; wire.id = 3; wire.route = 2; wire.net = 4;
    wire.from = {1,"a"}; wire.to = {1,"b"}; doc.wires = {wire};
    ElectricalNet net; net.id = 4; net.terminals = {wire.from, wire.to}; doc.nets = {net};
    return doc;
}

static bool closed_oriented(const EditMesh& mesh) {
    std::map<std::pair<uint32_t,uint32_t>, std::pair<int,int>> edges;
    double volume = 0;
    for (const auto& t : mesh.tris) {
        const uint32_t verts[] = {t.x,t.y,t.z};
        for (int i = 0; i < 3; ++i) {
            const uint32_t a = verts[i], b = verts[(i+1)%3];
            auto& entry = edges[std::minmax(a,b)]; ++entry.first; entry.second += a < b ? 1 : -1;
        }
        const auto a = glm::dvec3(mesh.pos[t.x]), b = glm::dvec3(mesh.pos[t.y]), c = glm::dvec3(mesh.pos[t.z]);
        if (glm::length(glm::cross(b-a,c-a)) <= 0) return false;
        volume += glm::dot(a,glm::cross(b,c))/6;
    }
    for (const auto& [_, edge] : edges) if (edge.first != 2 || edge.second != 0) return false;
    return volume > 0;
}

int main() {
    auto doc = fixture(); const auto original = doc.routes[0].points;
    auto out = build_route_display(doc);
    CHECK(out.records.size() == 1 && out.mesh.solid_count == 1, "one real route becomes one display body");
    CHECK(out.issues.empty(), "valid mapped wire has no warning");
    CHECK(closed_oriented(out.mesh), "rounded tube manifold incidence and outward winding");
    CHECK(std::abs(out.records[0].centerline_length_mm - (32 + 2*std::numbers::pi)) < 1e-9, "circular elbow length excludes removed sharp corners");
    CHECK(std::abs(out.mesh.bmin.y + 1) < 1e-6 && std::abs(out.mesh.bmax.x - 21) < 1e-6, "actual recorded outer radius");
    CHECK(out.records[0].wires == std::vector<Id>{3} && out.records[0].nets == std::vector<Id>{4}, "wire net route identity preserved");
    CHECK(out.mesh.tri_material[0] == 13 && out.records[0].color == "red", "source color retained and red insulation display");
    auto again = build_route_display(doc);
    CHECK(out.mesh.pos == again.mesh.pos && out.mesh.tris == again.mesh.tris, "deterministic derived geometry");
    CHECK(doc.routes[0].points[1].position == original[1].position, "canonical route unchanged");
    auto host = doc;
    host.routes[0].host_instance = 1;
    host.instances[0].pose.origin = {50,-40,10};
    host.instances[0].pose.orientation = glm::angleAxis(std::numbers::pi/2,glm::dvec3(0,0,1));
    auto transformed = build_route_display(host);
    CHECK(transformed.records.size() == 1 && closed_oriented(transformed.mesh), "host pose and port poses resolved together");
    CHECK(glm::distance(transformed.mesh.pos[0], glm::vec3(host.instances[0].pose.origin + host.instances[0].pose.orientation * glm::dvec3(out.mesh.pos[0]))) < 1e-5f, "host geometry transformed in world millimeters");
    auto bundle = doc; bundle.wires.push_back(bundle.wires[0]); bundle.wires.back().id = 5;
    bundle.wires.back().from.port = "b";
    auto envelope = build_route_display(bundle);
    CHECK(envelope.records.size() == 1 && envelope.records[0].bundle_envelope && !envelope.issues.empty(), "shared route only one labeled bundle with fanout warning");
    auto mismatch = doc; mismatch.routes[0].points[0].position.x = 1;
    CHECK(build_route_display(mismatch).mesh.empty(), "single wire endpoint mismatch rejected");
    auto invalid = doc; invalid.routes[0].diameter_mm = 0;
    CHECK(build_route_display(invalid).mesh.empty(), "unknown diameter cannot invent cable");
    invalid = doc; invalid.routes[0].minimum_bend_radius_mm = 30;
    CHECK(build_route_display(invalid).mesh.empty(), "elbows must fit between recorded points");
    invalid = doc; invalid.routes[0].minimum_bend_radius_mm = .5;
    CHECK(build_route_display(invalid).mesh.empty(), "inner bend may not collapse tube");
    invalid = doc; invalid.routes[0].points[1].position.x = std::numeric_limits<double>::quiet_NaN();
    CHECK(build_route_display(invalid).mesh.empty(), "nonfinite point rejected");
    invalid = doc; invalid.routes[0].points[1].position = {10,10,0};
    CHECK(build_route_display(invalid).mesh.empty(), "false orthogonal declaration rejected");
    invalid = doc; invalid.routes[0].host_instance = 999;
    CHECK(build_route_display(invalid).mesh.empty(), "missing host rejected");
    invalid = doc; invalid.routes[0].points.insert(invalid.routes[0].points.begin(), invalid.routes[0].points.front());
    CHECK(build_route_display(invalid).mesh.empty(), "coincident adjacent points rejected");
    auto custom = doc; custom.routes[0].color = "#123456";
    auto neutral = build_route_display(custom);
    CHECK(neutral.records[0].color == "#123456" && neutral.mesh.tri_material[0] == 0 && !neutral.issues.empty(), "unsupported color metadata kept with explicit neutral display");
    FlattenedAssembly existing;
    existing.mesh.pos = {{0,0,-10},{1,0,-10},{0,1,-10}};
    existing.mesh.tris = {{0,1,2}}; existing.mesh.tri_material = {8};
    std::vector<uint32_t> seeds{0}; existing.mesh.rebuild_topology(30,nullptr,&seeds);
    existing.solid_owners.push_back({true,900,0});
    append_route_display(doc,&existing);
    CHECK(existing.mesh.solid_count == 2 && existing.mesh.tri_solid[0] == 0 && existing.mesh.tri_material[0] == 8, "append preserves original component and emission material");
    CHECK(existing.solid_owners.size() == 2 && existing.solid_owners[0].instance_id == 900 && !existing.solid_owners[1].valid && existing.solid_owners[1].route_id == 2, "route ownership separate from electrical emitting component");
    for (int i = 11; i < kMaterialCount; ++i) CHECK(kMaterials[i].emission == 0, "wire insulation never emits light");
    std::printf("route_display_test: %d checks, %d failures\n",checks,failed);
    return failed ? 1 : 0;
}
