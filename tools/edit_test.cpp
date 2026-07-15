// Headless self-test of the EditMesh core: welding, topology, pushpull,
// duplicate, delete, snap harvesting. Exits non-zero on any failure.
#include "edit_mesh.hpp"
#include "snap.hpp"
#include "primitives.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cstdio>
#include <cstdlib>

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
        SnapHit h = snap.query(em, px, vp, viewport, ro, rd, 12.0f, 0.0f, nullptr);
        CHECK(h.type == SnapType::End, "corner query snaps END");
        CHECK(glm::length(h.point - glm::vec3(2, 1, 0.5f)) < 1e-4f, "END snap point exact");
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

    std::printf("edit_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
