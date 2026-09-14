#include "edge_loop.hpp"
#include "primitives.hpp"

#include <algorithm>
#include <cstdio>

using namespace photon;
static int passed = 0, failed = 0;
#define CHECK(x, name) do { if (x) ++passed; else { ++failed; std::printf("FAIL: %s\n", name); } } while (0)

int main() {
    auto box = EditMesh::from_mesh(make_box(10, 20, 30));
    std::vector<uint32_t> face_edges;
    for (uint32_t i = 0; i < box.edges.size(); ++i) {
        const auto& e = box.edges[i];
        if (e.feature && ((e.t0 < box.tri_face.size() && box.tri_face[e.t0] == 0) ||
                          (e.t1 < box.tri_face.size() && box.tri_face[e.t1] == 0))) face_edges.push_back(i);
    }
    CHECK(face_edges.size() == 4, "box face fixture has four boundary edges");
    const auto loop = edge_loop_between(box, face_edges[0], face_edges[1]);
    CHECK(loop == face_edges, "two face edges expand to exactly one full perimeter");
    CHECK(edge_loop_between(box, face_edges[1], face_edges[0]) == loop, "pick order deterministic");
    CHECK(edge_loop_between(box, face_edges[0], face_edges[0]).empty(), "same pick does not guess loop");
    CHECK(edge_loop_between(box, EditMesh::kNone, face_edges[0]).empty(), "invalid ID fails closed");

    EditMesh ring;
    ring.pos = {{-2,-2,0},{2,-2,0},{2,2,0},{-2,2,0},
                {-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t j = (i + 1) % 4;
        ring.tris.push_back({i, j, 4 + j});
        ring.tris.push_back({i, 4 + j, 4 + i});
    }
    ring.tri_solid.assign(ring.tris.size(), 0);
    ring.tri_material.assign(ring.tris.size(), 0);
    ring.rebuild_topology();
    std::vector<uint32_t> outer, inner;
    for (uint32_t i = 0; i < ring.edges.size(); ++i) {
        const auto& e = ring.edges[i];
        if (!e.feature) continue;
        if (e.v0 < 4 && e.v1 < 4) outer.push_back(i);
        if (e.v0 >= 4 && e.v1 >= 4) inner.push_back(i);
    }
    CHECK(outer.size() == 4 && inner.size() == 4, "annular face has distinct outer and hole boundaries");
    CHECK(edge_loop_between(ring, inner[0], inner[1]) == inner, "hole picks select only hole boundary");
    CHECK(edge_loop_between(ring, outer[0], outer[1]) == outer, "outer picks preserve separate hole loop");
    CHECK(edge_loop_between(ring, outer[0], inner[0]).empty(), "different boundary components fail closed");
    auto broken = ring;
    broken.edges[inner.back()].feature = false;
    CHECK(edge_loop_between(broken, inner[0], inner[1]).empty(), "open boundary is not reported as closed");
    CHECK(ring.tris.size() == 8 && box.tris.size() == 12, "selection leaves geometry untouched");
    std::printf("edge_loop_test: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
