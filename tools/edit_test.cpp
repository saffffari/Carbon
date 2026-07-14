// Headless self-test of the EditMesh core: welding, topology, pushpull,
// duplicate, delete, snap harvesting. Exits non-zero on any failure.
#include "edit_mesh.hpp"
#include "snap.hpp"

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
        CHECK(d.solid_count == 1, "deleting one solid leaves one");
        CHECK(d.pos.size() == 8, "orphan verts dropped");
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

    std::printf("edit_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
