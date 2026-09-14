#include "edge_loop.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace photon {

std::vector<uint32_t> edge_loop_between(const EditMesh& mesh, uint32_t first,
                                       uint32_t second) {
    if (first >= mesh.edges.size() || second >= mesh.edges.size() || first == second ||
        !mesh.edges[first].feature || !mesh.edges[second].feature) return {};
    auto face_at = [&](uint32_t triangle) {
        return triangle < mesh.tri_face.size() ? mesh.tri_face[triangle] : EditMesh::kNone;
    };
    auto faces = [&](uint32_t edge) {
        return std::array<uint32_t, 2>{face_at(mesh.edges[edge].t0), face_at(mesh.edges[edge].t1)};
    };
    const auto f0 = faces(first), f1 = faces(second);
    std::vector<uint32_t> result;
    for (uint32_t face : f0) {
        if (face == EditMesh::kNone || face >= mesh.faces.size() ||
            (face != f1[0] && face != f1[1])) continue;
        std::unordered_map<uint32_t, std::vector<uint32_t>> adjacency;
        for (uint32_t i = 0; i < mesh.edges.size(); ++i) {
            const auto& e = mesh.edges[i];
            const auto f = faces(i);
            if (!e.feature || ((f[0] == face) == (f[1] == face))) continue;
            adjacency[e.v0].push_back(i);
            adjacency[e.v1].push_back(i);
        }
        std::vector<uint32_t> component{first};
        std::unordered_set<uint32_t> seen{first};
        bool closed = true;
        for (size_t i = 0; i < component.size() && closed; ++i) {
            const auto& e = mesh.edges[component[i]];
            for (uint32_t vertex : {e.v0, e.v1}) {
                const auto it = adjacency.find(vertex);
                if (it == adjacency.end() || it->second.size() != 2) { closed = false; break; }
                for (uint32_t edge : it->second)
                    if (seen.insert(edge).second) component.push_back(edge);
            }
        }
        if (!closed || component.size() < 3 || !seen.contains(second)) continue;
        std::sort(component.begin(), component.end());
        if (result.empty()) result = std::move(component);
        else if (result != component) return {}; // two different valid loops are ambiguous
    }
    return result;
}

} // namespace photon
