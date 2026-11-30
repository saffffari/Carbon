// Headless self-test of the EditMesh core: welding, topology, pushpull,
// duplicate, delete, snap harvesting. Exits non-zero on any failure.
#include "edit_mesh.hpp"
#include "snap.hpp"
#include "ray_bvh.hpp"
#include "primitives.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <vector>

using namespace photon;

static int checks = 0, fails = 0;
#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        ++checks;                                                            \
        if (!(cond)) {                                                       \
            ++fails;                                                         \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
        }                                                                    \
    } while (0)

static Mesh make_box(glm::vec3 lo, glm::vec3 hi) {
    Mesh m;
    auto quad = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n) {
        uint32_t base = (uint32_t)m.verts.size();
        for (glm::vec3 p : {a, b, c, d})
            m.verts.push_back({p, n, {200, 200, 205, 255}});
        for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(base + i);
    };
    glm::vec3 v000{lo.x, lo.y, lo.z}, v100{hi.x, lo.y, lo.z}, v010{lo.x, hi.y, lo.z},
        v110{hi.x, hi.y, lo.z}, v001{lo.x, lo.y, hi.z}, v101{hi.x, lo.y, hi.z},
        v011{lo.x, hi.y, hi.z}, v111{hi.x, hi.y, hi.z};
    quad(v000, v010, v110, v100, {0, 0, -1}); // bottom
    quad(v001, v101, v111, v011, {0, 0, 1});  // top
    quad(v000, v100, v101, v001, {0, -1, 0}); // south
    quad(v010, v011, v111, v110, {0, 1, 0});  // north
    quad(v000, v001, v011, v010, {-1, 0, 0}); // west
    quad(v100, v110, v111, v101, {1, 0, 0});  // east
    m.bmin = lo;
    m.bmax = hi;
    return m;
}

int main() {
    // --- welding + topology ---------------------------------------------------
    Mesh box = make_box({0, 0, 0}, {2, 1, 0.5f});
    EditMesh em = EditMesh::from_mesh(box);
    CHECK(em.pos.size() == 8, "cube welds to 8 verts");
    CHECK(em.tris.size() == 12, "cube keeps 12 tris");
    CHECK(em.faces.size() == 6, "cube clusters to 6 logical faces");
    CHECK(em.solid_count == 1, "cube is one solid");
    {
        int feat = 0;
        for (auto& e : em.edges) feat += e.feature;
        CHECK(feat == 12, "cube has 12 feature edges");
        CHECK(em.feature_verts().size() == 8, "cube has 8 feature verts");
    }

    // A localized edit can drop authored face ids only in its affected
    // neighborhood. Those kNone seeds must region-grow again and expose a new
    // crease instead of smoothing across the old logical-face boundary.
    {
        EditMesh bent;
        bent.pos = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
        bent.tris = {{0, 1, 2}, {0, 2, 3}};
        bent.tri_material = {0, 0};
        bent.tri_solid = {0, 0};
        std::vector<uint32_t> authored = {7, 7};
        bent.rebuild_topology(30.0f, &authored);
        CHECK(bent.faces.size() == 1, "authored coplanar triangles begin as one face");

        bent.pos[1].z = 1.0f;
        std::vector<uint32_t> local = {EditMesh::kNone, EditMesh::kNone};
        bent.rebuild_topology(30.0f, &local);
        bool diagonal_feature = false;
        for (const EditMesh::Edge& edge : bent.edges)
            if (edge.v0 == 0 && edge.v1 == 2) diagonal_feature = edge.feature;
        CHECK(bent.faces.size() == 2, "localized face seeds reclassify a bent surface");
        CHECK(diagonal_feature, "localized reclassification exposes the new crease edge");
    }

    // Reclassifying one edited face must not merge or recolor unrelated
    // authored faces elsewhere in the same persistent object.
    {
        EditMesh local;
        local.pos = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
                     {3, 0, 0}, {4, 0, 0}, {4, 1, 0}, {3, 1, 0}};
        local.tris = {{0, 1, 2}, {0, 2, 3}, {4, 5, 6}, {4, 6, 7}};
        local.tri_material = {0, 0, 2, 6};
        local.tri_solid = {0, 0, 0, 0};
        std::vector<uint32_t> authored = {7, 7, 8, 9};
        local.rebuild_topology(30.0f, &authored);
        const uint32_t untouched_a = local.tri_face[2];
        const uint32_t untouched_b = local.tri_face[3];

        local.pos[1].z = 1.0f;
        std::vector<uint32_t> mixed = {EditMesh::kNone, EditMesh::kNone,
                                       untouched_a, untouched_b};
        local.rebuild_topology(30.0f, &mixed);
        CHECK(local.faces.size() == 4,
              "localized rebuild splits the edit without merging untouched faces");
        CHECK(local.tri_face[2] != local.tri_face[3],
              "untouched authored face boundary remains exact");
        CHECK(local.tri_material[2] == 2 && local.tri_material[3] == 6,
              "localized rebuild preserves unrelated per-face materials");
    }

    // Unseeded mesh imports keep source-vertex encounter order. Greedy epsilon
    // clustering is non-transitive: A is near B and B is near C, while A and C
    // are distinct. Encountering triangle corners first would let B absorb both
    // and erase C even though the legacy source ordering preserves it.
    {
        Mesh chain;
        for (glm::vec3 p : {glm::vec3(0, 0, 0), glm::vec3(0.09f, 0, 0),
                            glm::vec3(0.18f, 0, 0), glm::vec3(0, 1, 0),
                            glm::vec3(0, 0, 1)})
            chain.verts.push_back({p, {0, 0, 1}, {200, 200, 205, 255}});
        chain.indices = {1, 3, 4, 0, 3, 4, 2, 3, 4}; // encounter B before A and C
        chain.bmin = {0, 0, 0};
        chain.bmax = {0.18f, 1, 1};
        EditMesh welded_chain = EditMesh::from_mesh(chain, 0.1f);
        bool kept_c = false;
        for (const glm::vec3& p : welded_chain.pos)
            kept_c |= std::fabs(p.x - 0.18f) < 1e-6f;
        CHECK(welded_chain.pos.size() == 4,
              "non-manifold edge remains one component without vertex splitting");
        CHECK(welded_chain.solid_count == 1,
              "all triangles incident to one non-manifold edge share an object");
        CHECK(kept_c, "non-transitive epsilon chain keeps the authored endpoint");
    }

    // Object discovery follows every triangle incident to a non-manifold edge,
    // not only the first pair retained by Edge for shading adjacency.
    {
        Mesh fan;
        for (glm::vec3 p : {glm::vec3(0, 0, 0), glm::vec3(1, 0, 0),
                            glm::vec3(0, 1, 0), glm::vec3(0, -1, 0),
                            glm::vec3(0, 0, 1)})
            fan.verts.push_back({p, {0, 0, 1}, {200, 200, 205, 255}});
        fan.indices = {0, 1, 2, 1, 0, 3, 0, 1, 4};
        fan.bmin = {0, -1, 0};
        fan.bmax = {1, 1, 1};
        EditMesh nonmanifold = EditMesh::from_mesh(fan);
        CHECK(nonmanifold.tris.size() == 3, "non-manifold fan keeps all triangles");
        CHECK(nonmanifold.solid_count == 1, "non-manifold fan is one editable object");
        CHECK(nonmanifold.pos.size() == 5,
              "non-manifold fan keeps shared edge vertex ownership intact");
    }

    // --- render mesh derivation -------------------------------------------------
    {
        std::vector<uint32_t> tri_src, vert_src;
        Mesh rm = em.to_render_mesh(&tri_src, &vert_src);
        CHECK(rm.verts.size() == 24, "render mesh has 24 corner verts (4 per face)");
        CHECK(tri_src.size() == 12, "tri_src covers all tris");
        CHECK(vert_src.size() == rm.verts.size(), "vert_src matches render verts");
    }

    // --- pushpull ----------------------------------------------------------------
    {
        // Find the +Z face.
        uint32_t top = EditMesh::kNone;
        for (uint32_t f = 0; f < em.faces.size(); ++f)
            if (em.faces[f].normal.z > 0.9f) top = f;
        CHECK(top != EditMesh::kNone, "found top face");

        EditMesh pp = em;
        auto moving = pp.pushpull_prepare(top);
        CHECK(moving.size() == 4, "pushpull moves the 4 face verts");
        CHECK(pp.pos.size() == 12, "boundary verts duplicated (8 + 4)");
        CHECK(pp.tris.size() == 20, "12 + 8 wall tris");
        bool walls_owned = pp.tri_solid.size() == pp.tris.size();
        for (uint32_t s : pp.tri_solid) walls_owned &= (s == 0);
        CHECK(walls_owned, "pushpull walls retain the pulled object's ownership");

        pp.transform_verts(moving, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 1)));
        pp.rebuild_topology();
        CHECK(pp.solid_count == 1, "extruded box is still one solid");
        CHECK(pp.faces.size() == 6, "coplanar walls re-merge into 6 faces");
        CHECK(std::abs(pp.bmax.z - 1.5f) < 1e-5f, "extrusion raised the top to 1.5");

        // Pull DOWN through the solid: still a valid single solid shell.
        EditMesh pn = em;
        auto mv2 = pn.pushpull_prepare(top);
        pn.transform_verts(mv2, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, -0.2f)));
        pn.rebuild_topology();
        CHECK(pn.solid_count == 1, "negative pushpull stays one solid");
    }

    // --- duplicate + delete -------------------------------------------------------
    {
        EditMesh d = em;
        auto nv = d.duplicate_solids({0});
        CHECK(nv.size() == 8, "duplicate creates 8 new verts");
        d.transform_verts(nv, glm::translate(glm::mat4(1.0f), glm::vec3(5, 0, 0)));
        d.rebuild_topology();
        CHECK(d.solid_count == 2, "duplicate + move gives two solids");
        CHECK(d.faces.size() == 12, "two cubes, 12 faces");

        d.delete_solids({0});
        d.rebuild_topology();
        // Object ids are STABLE: deleting id 0 leaves id 1 alive (the id space
        // does not renumber — hide/lock/parent references must survive).
        int alive = 0;
        std::vector<uint32_t> tri_count(d.solid_count, 0);
        for (uint32_t s : d.tri_solid) ++tri_count[s];
        for (uint32_t n : tri_count) alive += (n > 0);
        CHECK(alive == 1, "deleting one solid leaves one alive");
        CHECK(d.pos.size() == 8, "orphan verts dropped");
    }

    // --- duplicate keeps objects separate (ctrl+C/V semantics) -----------------------
    {
        EditMesh d = em;
        auto nv = d.duplicate_solids({0});
        d.transform_verts(nv, glm::translate(glm::mat4(1.0f), glm::vec3(5, 0, 0)));
        d.rebuild_topology();
        CHECK(d.solid_count == 2, "one dup -> two solids");
        auto nv2 = d.duplicate_solids({0, 1}); // copy BOTH
        d.transform_verts(nv2, glm::translate(glm::mat4(1.0f), glm::vec3(0, 5, 0)));
        d.rebuild_topology();
        CHECK(d.solid_count == 4, "copying two objects yields two NEW objects, not one blob");
        std::vector<uint32_t> tc(d.solid_count, 0);
        for (uint32_t s : d.tri_solid) ++tc[s];
        int alive = 0;
        for (uint32_t n : tc) alive += (n > 0);
        CHECK(alive == 4, "all four objects have geometry");
    }

    // --- touching seeded solids never share editable vertices -------------------------
    {
        // STEP assemblies commonly contain parts that touch at mating faces. The
        // positional welder must not turn those coincident points into shared edit
        // vertices: moving one object must leave every coordinate of its neighbor
        // unchanged.
        Mesh left = make_box({0, 0, 0}, {1, 1, 1});
        Mesh right = make_box({1, 0, 0}, {2, 1, 1});
        Mesh assembly = left;
        const uint32_t base = (uint32_t)assembly.verts.size();
        assembly.verts.insert(assembly.verts.end(), right.verts.begin(), right.verts.end());
        for (uint32_t i : right.indices) assembly.indices.push_back(base + i);
        assembly.bmin = {0, 0, 0};
        assembly.bmax = {2, 1, 1};

        std::vector<uint32_t> solid_seeds(left.indices.size() / 3, 0);
        solid_seeds.resize(assembly.indices.size() / 3, 1);
        // Deliberately reuse face ids 0..5 for each body. Some import paths
        // provide only per-body face numbering; object ownership must still
        // keep those logical faces distinct.
        std::vector<uint32_t> face_seeds(assembly.indices.size() / 3);
        for (uint32_t t = 0; t < (uint32_t)face_seeds.size(); ++t)
            face_seeds[t] = (t % 12) / 2;
        EditMesh touching = EditMesh::from_mesh(assembly, 1e-6f, 30.0f, &face_seeds,
                                                &solid_seeds);
        CHECK(touching.solid_count == 2, "touching STEP bodies remain separate objects");
        CHECK(touching.faces.size() == 12,
              "reused B-rep face ids stay local to their owning objects");
        bool faces_have_one_owner = true;
        for (const auto& f : touching.faces)
            for (uint32_t t : f.tris)
                faces_have_one_owner &= touching.tri_solid[t] == f.solid;
        CHECK(faces_have_one_owner, "every logical face has exactly one object owner");

        const auto left_verts = touching.solid_verts(0);
        const auto right_verts = touching.solid_verts(1);
        std::vector<uint32_t> shared;
        std::set_intersection(left_verts.begin(), left_verts.end(), right_verts.begin(),
                              right_verts.end(), std::back_inserter(shared));
        CHECK(shared.empty(), "touching objects have disjoint editable vertex ids");
        CHECK(touching.pos.size() == 16, "touching cubes retain eight object-local verts each");

        // The live GPU preview is driven by render-vertex -> EditMesh-vertex
        // mapping. No corner of the unselected object may inherit a moving id.
        std::vector<uint32_t> render_tri_src, render_vert_src;
        Mesh render = touching.to_render_mesh(&render_tri_src, &render_vert_src);
        std::vector<uint8_t> selected_vertex(touching.pos.size(), 0);
        for (uint32_t v : left_verts) selected_vertex[v] = 1;
        bool neighbor_preview_static = true;
        for (uint32_t rt = 0; rt < render_tri_src.size(); ++rt) {
            const uint32_t source_tri = render_tri_src[rt];
            if (touching.tri_solid[source_tri] != 1) continue;
            for (int corner = 0; corner < 3; ++corner) {
                const uint32_t render_v = render.indices[rt * 3 + corner];
                neighbor_preview_static &= !selected_vertex[render_vert_src[render_v]];
            }
        }
        CHECK(neighbor_preview_static,
              "moving preview never flags render corners on another object");

        // Feature lines are emitted as endpoint pairs and transformed per
        // endpoint by the line shader. A cross-object welded vertex used to
        // produce one moving and one static endpoint, stretching a short line
        // across a shaded face during live transforms. Every complete object
        // edge must now move as a pair (or remain wholly static).
        const std::vector<glm::vec4> feature_lines =
            touching.feature_edge_lines(&selected_vertex);
        CHECK(feature_lines.size() == 48,
              "touching cubes emit two independent sets of 12 feature edges");
        bool feature_flags_paired = (feature_lines.size() % 2) == 0;
        int moving_edges = 0;
        int static_edges = 0;
        for (size_t i = 0; i + 1 < feature_lines.size(); i += 2) {
            feature_flags_paired &= feature_lines[i].w == feature_lines[i + 1].w;
            moving_edges += feature_lines[i].w > 0.5f;
            static_edges += feature_lines[i].w <= 0.5f;
        }
        CHECK(feature_flags_paired,
              "feature-edge endpoints are never split between moving and static");
        CHECK(moving_edges == 12 && static_edges == 12,
              "selected and neighboring solids emit complete moving/static edge sets");

        const std::vector<glm::vec3> before = touching.pos;
        touching.transform_verts(
            left_verts, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 5)));

        bool neighbor_unchanged = true;
        for (uint32_t t = 0; t < touching.tris.size(); ++t) {
            if (touching.tri_solid[t] != 1) continue;
            const glm::uvec3 tri = touching.tris[t];
            for (uint32_t v : {tri.x, tri.y, tri.z})
                neighbor_unchanged &= glm::length(touching.pos[v] - before[v]) < 1e-7f;
        }
        CHECK(neighbor_unchanged, "moving one touching object leaves its neighbor unchanged");
        touching.rebuild_topology();
        CHECK(touching.solid_count == 2, "object ids survive movement and topology rebuild");
    }

    // --- near-coincident seeded solids preserve authored coordinates -----------------
    {
        // This gap is intentionally smaller than the requested weld tolerance.
        // A global weld followed by an ownership split would give the right
        // cube independent ids but silently copy x=1 from the left cube.
        constexpr float gap = 0.0005f;
        Mesh left = make_box({0, 0, 0}, {1, 1, 1});
        Mesh right = make_box({1 + gap, 0, 0}, {2 + gap, 1, 1});
        Mesh assembly = left;
        const uint32_t base = (uint32_t)assembly.verts.size();
        assembly.verts.insert(assembly.verts.end(), right.verts.begin(), right.verts.end());
        for (uint32_t i : right.indices) assembly.indices.push_back(base + i);
        assembly.bmin = {0, 0, 0};
        assembly.bmax = {2 + gap, 1, 1};
        std::vector<uint32_t> solid_seeds(left.indices.size() / 3, 0);
        solid_seeds.resize(assembly.indices.size() / 3, 1);

        EditMesh near = EditMesh::from_mesh(assembly, 1e-3f, 30.0f, nullptr,
                                            &solid_seeds);
        const auto right_verts = near.solid_verts(1);
        float right_min_x = 1e30f;
        for (uint32_t v : right_verts) right_min_x = std::min(right_min_x, near.pos[v].x);
        CHECK(near.pos.size() == 16,
              "near-coincident objects retain object-local edit vertices");
        CHECK(std::fabs(right_min_x - (1 + gap)) < 1e-7f,
              "solid-aware welding preserves each object's authored coordinates");
    }

    // A single indexed source vertex may be referenced by triangles assigned
    // to different solids. Seeded-weld caching must retain the historical
    // ownership split instead of leaking one object's editable vertex into
    // another.
    {
        Mesh shared;
        for (glm::vec3 p : {glm::vec3(0, 0, 0), glm::vec3(1, 0, 0),
                            glm::vec3(0, 1, 0), glm::vec3(0, 0, 1),
                            glm::vec3(0, -1, 0)})
            shared.verts.push_back({p, {0, 0, 1}, {200, 200, 205, 255}});
        shared.indices = {0, 1, 2, 0, 3, 4};
        shared.bmin = {0, -1, 0};
        shared.bmax = {1, 1, 1};
        const std::vector<uint32_t> solid_seeds = {0, 1};
        EditMesh split = EditMesh::from_mesh(shared, 1e-6f, 30.0f, nullptr,
                                             &solid_seeds);
        CHECK(split.solid_count == 2,
              "shared source indices retain two seeded object identities");
        std::vector<uint32_t> overlap;
        const auto first = split.solid_verts(0);
        const auto second = split.solid_verts(1);
        std::set_intersection(first.begin(), first.end(), second.begin(), second.end(),
                              std::back_inserter(overlap));
        CHECK(overlap.empty(),
              "shared source index is cached separately for each solid owner");
        CHECK(split.pos.size() == 6,
              "only the cross-solid shared source vertex is duplicated");
    }

    // Seeded CAD welding scales tolerance per solid, not from the complete
    // assembly. A large structural member must not erase a narrow feature on
    // a small part, while duplicated tessellation nodes along that part's
    // B-rep face seam still need to meet.
    {
        Mesh mixed_scale;
        for (glm::vec3 p : {
                 glm::vec3(0, 0, 0), glm::vec3(1000000, 0, 0),
                 glm::vec3(0, 1000000, 0),
                 glm::vec3(10, 10, 0), glm::vec3(11, 10, 0),
                 glm::vec3(11, 10.001f, 0),
                 glm::vec3(10.000005f, 10, 0),
                 glm::vec3(11, 10.001005f, 0),
                 glm::vec3(10, 10.001f, 0)})
            mixed_scale.verts.push_back({p, {0, 0, 1}, {200, 200, 205, 255}});
        mixed_scale.indices = {0, 1, 2, 3, 4, 5, 6, 7, 8};
        mixed_scale.bmin = {0, 0, 0};
        mixed_scale.bmax = {1000000, 1000000, 0};
        const std::vector<uint32_t> solid_seeds = {0, 1, 1};
        const std::vector<uint32_t> face_seeds = {10, 20, 20};
        EditMesh local = EditMesh::from_mesh(mixed_scale, 1e-5f, 30.0f,
                                             &face_seeds, &solid_seeds);

        size_t tiny_tris = 0;
        float tiny_min_y = std::numeric_limits<float>::max();
        float tiny_max_y = std::numeric_limits<float>::lowest();
        for (uint32_t t = 0; t < (uint32_t)local.tris.size(); ++t) {
            if (local.tri_solid[t] != 1) continue;
            ++tiny_tris;
            for (uint32_t v : {local.tris[t].x, local.tris[t].y, local.tris[t].z}) {
                tiny_min_y = std::min(tiny_min_y, local.pos[v].y);
                tiny_max_y = std::max(tiny_max_y, local.pos[v].y);
            }
        }
        int tiny_interior_edges = 0;
        for (const EditMesh::Edge& edge : local.edges) {
            if (edge.t1 == EditMesh::kNone) continue;
            if (local.tri_solid[edge.t0] == 1 && local.tri_solid[edge.t1] == 1)
                ++tiny_interior_edges;
        }
        CHECK(local.solid_count == 2,
              "mixed-scale seeded assembly retains both solid identities");
        CHECK(tiny_tris == 2,
              "large assembly bounds do not collapse a small solid's triangles");
        CHECK(tiny_max_y - tiny_min_y > 0.0009f,
              "solid-local weld tolerance preserves the small solid's narrow feature");
        CHECK(tiny_interior_edges == 1,
              "solid-local weld tolerance still joins duplicated face-seam nodes");
        CHECK(local.faces.size() == 2 && local.tri_face[1] == local.tri_face[2],
              "solid-local welding preserves exact authored face provenance");
    }

    // --- pushpull walls inherit a nonzero solid id -----------------------------------
    {
        EditMesh pair = em;
        auto copied = pair.duplicate_solids({0});
        pair.transform_verts(copied,
                             glm::translate(glm::mat4(1.0f), glm::vec3(5, 0, 0)));
        pair.rebuild_topology();
        uint32_t top_on_second = EditMesh::kNone;
        for (uint32_t f = 0; f < pair.faces.size(); ++f)
            if (pair.faces[f].solid == 1 && pair.faces[f].normal.z > 0.9f)
                top_on_second = f;
        CHECK(top_on_second != EditMesh::kNone,
              "found a pushpull face on the second object");

        // Fill any spare capacity so faces.emplace_back() is guaranteed to
        // reallocate; stale Face references then become visible to ASan instead
        // of coincidentally reading solid zero.
        while (pair.faces.size() < pair.faces.capacity()) pair.faces.emplace_back();
        const size_t old_tri_count = pair.tris.size();
        auto moving = pair.pushpull_prepare(top_on_second);
        bool walls_owned_by_second = !moving.empty() && pair.tri_solid.size() == pair.tris.size();
        for (size_t t = old_tri_count; t < pair.tri_solid.size(); ++t)
            walls_owned_by_second &= pair.tri_solid[t] == 1;
        CHECK(walls_owned_by_second,
              "pushpull walls retain a nonzero object owner after face reallocation");
        pair.transform_verts(moving,
                             glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 1)));
        pair.rebuild_topology();
        CHECK(pair.solid_count == 2,
              "pushpull on the second object preserves both persistent objects");
    }

    // --- unseeded components touching at one point are independently editable -------
    {
        Mesh soup;
        auto add_tri = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c) {
            const uint32_t base = (uint32_t)soup.verts.size();
            for (glm::vec3 p : {a, b, c})
                soup.verts.push_back({p, {0, 0, 1}, {200, 200, 205, 255}});
            soup.indices.insert(soup.indices.end(), {base, base + 1, base + 2});
        };
        add_tri({0, 0, 0}, {1, 0, 0}, {0, 1, 0});
        add_tri({0, 0, 0}, {-1, 0, 0}, {0, -1, 0});
        soup.bmin = {-1, -1, 0};
        soup.bmax = {1, 1, 0};

        EditMesh point_touch = EditMesh::from_mesh(soup);
        CHECK(point_touch.solid_count == 2,
              "edge-disconnected triangles remain separate objects");
        CHECK(point_touch.pos.size() == 6,
              "point-contact components receive object-local vertex ids");
        auto a = point_touch.solid_verts(0);
        auto b = point_touch.solid_verts(1);
        std::vector<uint32_t> shared;
        std::set_intersection(a.begin(), a.end(), b.begin(), b.end(),
                              std::back_inserter(shared));
        CHECK(shared.empty(), "point-contact objects share no editable vertex id");
    }

    // --- materials (preset ids ride every topology op) ------------------------------
    {
        CHECK(em.tri_material.size() == em.tris.size(), "from_mesh sizes tri_material");
        bool all_default = true;
        for (uint8_t m : em.tri_material) all_default &= (m == 0);
        CHECK(all_default, "from_mesh starts everything DEFAULT");

        // Pushpull: walls inherit the pulled face's material.
        uint32_t top = EditMesh::kNone;
        for (uint32_t f = 0; f < em.faces.size(); ++f)
            if (em.faces[f].normal.z > 0.9f) top = f;
        EditMesh pm = em;
        pm.set_material_faces({top}, 4); // COPPER
        auto moving = pm.pushpull_prepare(top);
        CHECK(pm.tri_material.size() == pm.tris.size(), "pushpull keeps tri_material sized");
        int copper = 0;
        for (uint8_t m : pm.tri_material) copper += (m == 4);
        CHECK(copper == 10, "top (2) + walls (8) carry the face material");

        pm.transform_verts(moving, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 1)));
        pm.rebuild_topology();
        CHECK(pm.tri_material.size() == pm.tris.size(), "bake keeps tri_material sized");
        bool uniform = true; // faces must stay material-uniform (render corners)
        for (const auto& f : pm.faces)
            for (uint32_t t : f.tris)
                uniform &= (pm.tri_material[t] == pm.tri_material[f.tris[0]]);
        CHECK(uniform, "rebuild harmonizes materials per face");
        uint32_t top2 = EditMesh::kNone;
        for (uint32_t f = 0; f < pm.faces.size(); ++f)
            if (pm.faces[f].normal.z > 0.9f) top2 = f;
        CHECK(top2 != EditMesh::kNone && pm.tri_material[pm.faces[top2].tris[0]] == 4,
              "pulled face keeps its material after bake");

        // Duplicate copies materials; delete filters them in sync.
        EditMesh d = em;
        d.set_material_solids({0}, 5); // BRASS
        auto nv = d.duplicate_solids({0});
        CHECK(d.tri_material.size() == d.tris.size(), "duplicate keeps tri_material sized");
        bool copied = true;
        for (uint8_t m : d.tri_material) copied &= (m == 5);
        CHECK(copied, "duplicate copies the source materials");
        d.transform_verts(nv, glm::translate(glm::mat4(1.0f), glm::vec3(5, 0, 0)));
        d.rebuild_topology();
        d.set_material_solids({0}, 2); // original -> STEEL 316L, copy stays BRASS
        d.delete_solids({0});
        d.rebuild_topology();
        CHECK(d.tri_material.size() == d.tris.size(), "delete keeps tri_material sized");
        bool survived = true;
        for (uint8_t m : d.tri_material) survived &= (m == 5);
        CHECK(survived, "surviving solid keeps its material through compaction");
    }

    // --- raycast -------------------------------------------------------------------
    {
        EditMesh::RayHit rh;
        bool hit = em.raycast(glm::vec3(1, 0.5f, 5), glm::vec3(0, 0, -1), &rh);
        CHECK(hit, "ray from above hits the box");
        CHECK(std::abs(rh.point.z - 0.5f) < 1e-5f, "hits the top at z=0.5");
        CHECK(!em.raycast(glm::vec3(10, 10, 5), glm::vec3(0, 0, -1), &rh), "miss misses");
    }

    // --- snap harvest ----------------------------------------------------------------
    {
        SnapEngine snap;
        snap.rebuild(em);
        glm::mat4 proj = glm::perspective(0.9f, 1.5f, 0.01f, 100.0f);
        glm::mat4 view = glm::lookAt(glm::vec3(4, -4, 3), glm::vec3(1, 0.5f, 0.25f),
                                     glm::vec3(0, 0, 1));
        glm::mat4 vp = proj * view;
        glm::vec2 viewport(1200, 800);
        // Project the corner (2,1,0.5) and query right on top of it -> END snap.
        glm::vec4 c = vp * glm::vec4(2, 1, 0.5f, 1);
        glm::vec2 px((c.x / c.w * 0.5f + 0.5f) * viewport.x,
                     (0.5f - c.y / c.w * 0.5f) * viewport.y);
        glm::vec3 ro(4, -4, 3);
        glm::vec3 rd = glm::normalize(glm::vec3(2, 1, 0.5f) - ro);
        const SnapContext sc; // world XY, grid on, no anchors
        SnapHit h = snap.query(em, px, vp, viewport, ro, rd, sc, 12.0f, nullptr);
        CHECK(h.type == SnapType::End, "corner query snaps END");
        CHECK(glm::length(h.point - glm::vec3(2, 1, 0.5f)) < 1e-4f, "END snap point exact");
        CHECK(h.solid == 0, "snap retains source-solid ownership");
        int edge_queries = 0;
        bool projective_match = true;
        auto project = [&](glm::vec3 p) {
            const auto clip = vp * glm::vec4(p, 1);
            return glm::vec2((clip.x / clip.w * .5f + .5f) * viewport.x,
                             (.5f - clip.y / clip.w * .5f) * viewport.y);
        };
        for (const auto& edge : em.edges) {
            if (!edge.feature) continue;
            const auto cursor = glm::mix(project(em.pos[edge.v0]), project(em.pos[edge.v1]), .27f);
            const auto edge_hit = snap.query(em, cursor, vp, viewport, ro, rd, sc, 2.0f);
            if (edge_hit.type != SnapType::OnEdge) continue;
            ++edge_queries;
            projective_match &= glm::length(project(edge_hit.point) - edge_hit.px) < 1e-3f;
        }
        CHECK(edge_queries > 0 && projective_match,
              "perspective object-edge snaps reproject to their screen glyphs");

        const glm::vec3 eye(4, -4, 3);
        auto ray_to = [&](glm::vec3 p) { return glm::normalize(p - eye); };
        // Empty plane: the point lands on the grid decade the view shows.
        {
            SnapContext g;
            g.grid_base = 0.1f;
            // Perspective moves the decade band across the plane: use a node
            // whose neighbourhood is inside one band (not on a boundary).
            glm::vec3 probe(-1.234f, -2.345f, 0.0f), node(0.0f), target(0.0f);
            float probe_pitch = 0.0f;
            for (int attempt = 0; attempt < 16; ++attempt, probe += glm::vec3(0.137f, 0.211f, 0.0f)) {
                probe_pitch = SnapEngine::grid_pitch(g, vp, viewport, probe);
                node = glm::vec3(std::round(probe.x / probe_pitch) * probe_pitch,
                                 std::round(probe.y / probe_pitch) * probe_pitch, 0.0f);
                target = node + glm::vec3(0.05f * probe_pitch, -0.04f * probe_pitch, 0.0f);
                const glm::vec3 mid = node + glm::vec3(0.5f * probe_pitch, 0.5f * probe_pitch, 0.0f);
                if (SnapEngine::grid_pitch(g, vp, viewport, node) == probe_pitch &&
                    SnapEngine::grid_pitch(g, vp, viewport, target) == probe_pitch &&
                    SnapEngine::grid_pitch(g, vp, viewport, mid) == probe_pitch)
                    break;
            }
            const SnapHit gh = snap.query(em, project(target), vp, viewport, eye, ray_to(target), g);
            const float pitch = SnapEngine::grid_pitch(g, vp, viewport, gh.point);
            const float ku = gh.point.x / pitch, kv = gh.point.y / pitch;
            CHECK(gh.type == SnapType::Grid, "empty construction plane snaps GRID");
            CHECK(std::abs(ku - std::round(ku)) < 1e-3f && std::abs(kv - std::round(kv)) < 1e-3f &&
                      std::abs(gh.point.z) < 1e-6f,
                  "GRID point sits on a grid intersection of the plane");
            const float lg = std::log10(pitch / g.grid_base);
            CHECK(std::abs(lg - std::round(lg)) < 1e-4f, "grid pitch is a decade of the base pitch");
            CHECK(glm::length(project(gh.point + glm::vec3(pitch, 0, 0)) - project(gh.point)) >= g.grid_cell_px * 0.999f,
                  "grid snap pitch stays at least the cell size apart on screen");
            const glm::vec3 between = node + glm::vec3(0.5f * probe_pitch, 0.5f * probe_pitch, 0.0f);
            const SnapHit bh = snap.query(em, project(between), vp, viewport, eye, ray_to(between), g);
            CHECK(bh.type == SnapType::Plane && glm::length(bh.point - between) < 1e-3f,
                  "between grid points the plane point is free (the grid snap is soft)");
            g.grid = false;
            const SnapHit ph = snap.query(em, project(target), vp, viewport, eye, ray_to(target), g);
            CHECK(ph.type == SnapType::Plane && glm::length(ph.point - target) < 1e-3f,
                  "with the grid off the plane point is free");
        }
        // Tracking: in line with an anchor along the frame's y, in the air.
        {
            SnapContext t;
            t.grid = false;
            t.anchors = {glm::vec3(2, 1, 0.5f)};
            const glm::vec3 target(2, 3, 0.5f);
            const SnapHit th = snap.query(em, project(target) + glm::vec2(2, 1), vp, viewport, eye,
                                          ray_to(target), t);
            CHECK(th.type == SnapType::Track && th.axis == 1, "a point in line with an anchor snaps TRACK on y");
            CHECK(std::abs(th.point.x - 2.0f) < 1e-3f && std::abs(th.point.z - 0.5f) < 1e-3f,
                  "TRACK point lies on the anchor's line");
            // Two anchors whose lines cross there: INT wins.
            t.anchors.push_back(glm::vec3(-1, 3, 0.5f));
            const SnapHit ih = snap.query(em, project(target) + glm::vec2(2, 1), vp, viewport, eye,
                                          ray_to(target), t);
            CHECK(ih.type == SnapType::Intersection && glm::length(ih.point - target) < 1e-3f,
                  "two tracking lines crossing near the cursor snap INT at the crossing");
            t.objects = false;
            const SnapHit off = snap.query(em, project(target), vp, viewport, eye, ray_to(target), t);
            CHECK(off.type != SnapType::Track && off.type != SnapType::Intersection,
                  "with object snaps off nothing tracks");
        }
        // Exact points replace the tessellation's: centre and quadrant.
        {
            std::vector<ExactSnapPoint> exact = {{glm::vec3(-2, 2, 0), SnapType::Cen, 0},
                                                 {glm::vec3(-1.5f, 2, 0), SnapType::Quad, 0}};
            SnapEngine ex;
            ex.rebuild(em, &exact);
            const SnapContext e;
            const glm::vec3 q(-1.5f, 2, 0), cpt(-2, 2, 0);
            CHECK(ex.query(em, project(q), vp, viewport, eye, ray_to(q), e).type == SnapType::Quad,
                  "an exact quadrant snaps QUAD");
            CHECK(ex.query(em, project(cpt), vp, viewport, eye, ray_to(cpt), e).type == SnapType::Cen,
                  "an exact centre snaps CEN");
            const glm::vec3 corner(2, 1, 0.5f);
            const SnapHit ch = ex.query(em, project(corner), vp, viewport, eye, ray_to(corner), e);
            CHECK(ch.type != SnapType::End, "with exact points the tessellation's corners are not offered");
        }
    }

    // --- ray BVH agrees with the brute-force cast -------------------------------------
    {
        EditMesh scene = EditMesh::from_mesh(make_box(100, 80, 40));
        scene.append(EditMesh::from_mesh(make_cylinder(60, 100)));
        RayBvh bvh;
        bvh.build(scene);
        uint32_t seed = 12345u;
        auto rnd = [&] {
            seed = seed * 1664525u + 1013904223u;
            return (float)(seed >> 8) / 16777216.0f;
        };
        const int n = 3000;
        int agree = 0, hits = 0;
        for (int i = 0; i < n; ++i) {
            const glm::vec3 ro(rnd() * 400 - 200, rnd() * 400 - 200, rnd() * 300 - 100);
            const glm::vec3 target(rnd() * 120 - 40, rnd() * 100 - 30, rnd() * 110 - 5);
            const glm::vec3 rd = glm::normalize(target - ro);
            EditMesh::RayHit a, b;
            const bool ha = scene.raycast(ro, rd, &a), hb = bvh.raycast(scene, ro, rd, &b);
            if (ha) ++hits;
            if (ha == hb && (!ha || a.tri == b.tri || std::abs(a.t - b.t) < 1e-3f)) ++agree;
        }
        CHECK(hits > n / 4, "BVH test rays hit the scene");
        CHECK(agree == n, "BVH casts agree with the brute-force cast on every ray");
        std::vector<uint8_t> skip(scene.solid_count, 0);
        skip[0] = 1;
        int skipped_ok = 0;
        for (int i = 0; i < 200; ++i) {
            const glm::vec3 ro(rnd() * 100, rnd() * 80, 500.0f);
            EditMesh::RayHit a, b;
            const bool ha = scene.raycast(ro, glm::vec3(0, 0, -1), &a, &skip);
            const bool hb = bvh.raycast(scene, ro, glm::vec3(0, 0, -1), &b, &skip);
            if (ha == hb && (!hb || scene.tri_solid[b.tri] != 0)) ++skipped_ok;
        }
        CHECK(skipped_ok == 200, "BVH casts pass through skipped solids like the brute-force cast");
        CHECK(bvh.built_for(scene), "a built BVH knows the mesh it describes");
    }

    // --- primitives + append (MODEL > ADD) --------------------------------------
    {
        EditMesh scene = EditMesh::from_mesh(make_box(100, 80, 40));
        CHECK(scene.solid_count == 1, "box is one solid");
        CHECK(scene.faces.size() == 6, "box has 6 faces");
        CHECK(std::abs(scene.bmax.z - 40.0f) < 1e-3f, "box base sits on z=0");

        EditMesh cyl = EditMesh::from_mesh(make_cylinder(60, 100));
        CHECK(cyl.solid_count == 1, "cylinder welds to one solid");
        scene.append(cyl);
        CHECK(scene.solid_count == 2, "append adds a NEW object");
        std::vector<uint32_t> tc(scene.solid_count, 0);
        for (uint32_t s : scene.tri_solid) ++tc[s];
        CHECK(tc[0] > 0 && tc[1] > 0, "both objects keep their triangles");

        EditMesh sph = EditMesh::from_mesh(make_sphere(80));
        CHECK(sph.solid_count == 1, "sphere welds to one solid");
        CHECK(std::abs(sph.bmin.z) < 1e-3f && std::abs(sph.bmax.z - 80.0f) < 1e-3f,
              "sphere rests on the floor");
        EditMesh cone = EditMesh::from_mesh(make_cone(60, 100));
        CHECK(cone.solid_count == 1, "cone welds to one solid");
    }

    // Appending/deleting other objects must not reclassify surviving authored
    // coplanar faces or harmonize their distinct materials.
    {
        EditMesh authored;
        authored.pos = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
        authored.tris = {{0, 1, 2}, {0, 2, 3}};
        authored.tri_material = {2, 6};
        authored.tri_solid = {0, 0};
        std::vector<uint32_t> seeds = {10, 11};
        authored.rebuild_topology(30.0f, &seeds);

        EditMesh added = EditMesh::from_mesh(make_box(1, 1, 1));
        authored.append(added);
        CHECK(authored.tri_face[0] != authored.tri_face[1],
              "append preserves authored coplanar face boundaries");
        CHECK(authored.tri_material[0] == 2 && authored.tri_material[1] == 6,
              "append preserves authored per-face materials");

        authored.delete_solids({1});
        seeds = authored.tri_face;
        authored.rebuild_topology(30.0f, &seeds);
        CHECK(authored.tri_face[0] != authored.tri_face[1],
              "delete compaction preserves surviving authored face boundaries");
        CHECK(authored.tri_material[0] == 2 && authored.tri_material[1] == 6,
              "delete compaction preserves surviving face materials");
    }

    std::printf("edit_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
