// Headless self-test of the Photon Geometry operation layer: profiles,
// validation, and geom::evaluate() for every operation type — success,
// intentional failure, purity (input snapshots never mutate), provenance
// (materials/faces survive booleans), and determinism. Exits non-zero on any
// failure.
#include "geom/ops.hpp"
#include "geom/profile.hpp"
#include "geom/validate.hpp"
#include "primitives.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace photon;
using namespace photon::geom;

static int checks = 0, fails = 0;
#define CHECK(cond, msg)                                                         \
    do {                                                                         \
        ++checks;                                                                \
        if (!(cond)) {                                                           \
            ++fails;                                                             \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
        }                                                                        \
    } while (0)

// Box EditMesh with base at z=0, centered in XY (primitives convention).
static EditMesh box(float sx, float sy, float sz) {
    return EditMesh::from_mesh(make_box(sx, sy, sz));
}

static double solid_volume(const EditMesh& em, uint32_t solid) {
    double v6 = 0.0;
    for (uint32_t t = 0; t < (uint32_t)em.tris.size(); ++t) {
        if (em.tri_solid[t] != solid) continue;
        const glm::uvec3& tr = em.tris[t];
        v6 += glm::dot(glm::dvec3(em.pos[tr.x]),
                       glm::cross(glm::dvec3(em.pos[tr.y]), glm::dvec3(em.pos[tr.z])));
    }
    return v6 / 6.0;
}

static double total_volume(const EditMesh& em) {
    double v = 0.0;
    for (uint32_t s = 0; s < em.solid_count; ++s) v += solid_volume(em, s);
    return v;
}

static uint32_t body_count(const EditMesh& em) {
    std::vector<uint8_t> present(em.solid_count, 0);
    for (uint32_t s : em.tri_solid)
        if (s < present.size()) present[s] = 1;
    uint32_t n = 0;
    for (uint8_t p : present) n += p;
    return n;
}

static bool near(double a, double b, double tol) { return std::abs(a - b) <= tol; }

// Bytewise snapshot for purity/determinism checks.
static std::vector<char> snapshot(const EditMesh& em) {
    std::vector<char> s;
    auto push = [&](const void* p, size_t n) {
        s.insert(s.end(), (const char*)p, (const char*)p + n);
    };
    push(em.pos.data(), em.pos.size() * sizeof(glm::vec3));
    push(em.tris.data(), em.tris.size() * sizeof(glm::uvec3));
    push(em.tri_material.data(), em.tri_material.size());
    push(em.tri_solid.data(), em.tri_solid.size() * sizeof(uint32_t));
    return s;
}

int main() {
    // --- profile layer -------------------------------------------------------
    {
        Profile r = make_rect({0, 0}, {4, 2});
        CHECK(is_valid(r), "rect profile valid");
        CHECK(near(r.signed_area(), 8.0, 1e-9), "rect area 8");

        Profile rev = r;
        std::reverse(rev.loops[0].begin(), rev.loops[0].end());
        CHECK(normalize(&rev) && near(rev.signed_area(), 8.0, 1e-9),
              "normalize fixes CW outer loop");

        Profile ring = make_rect({0, 0}, {4, 4});
        Profile inner = make_rect({1, 1}, {3, 3});
        // A hole is just a nested loop; normalize should wind it CW.
        ring.loops.push_back(inner.loops[0]);
        CHECK(normalize(&ring), "nested profile valid");
        CHECK(near(ring.signed_area(), 16.0 - 4.0, 1e-9), "ring area outer-inner");

        Profile bow;
        bow.loops.push_back({{0, 0}, {2, 2}, {2, 0}, {0, 2}});
        CHECK(!is_valid(bow), "bowtie rejected");

        Profile open;
        open.loops.push_back({{0, 0}, {1, 0}});
        CHECK(!is_valid(open), "two-point loop rejected");

        Profile grown = offset(make_rect({0, 0}, {2, 2}), 0.5);
        CHECK(is_valid(grown) && near(grown.signed_area(), 9.0, 0.05),
              "rect offset +0.5 -> 3x3 (miter corners)");
        Profile shrunk = offset(make_rect({0, 0}, {2, 2}), -0.5);
        CHECK(is_valid(shrunk) && near(shrunk.signed_area(), 1.0, 1e-6),
              "rect offset -0.5 -> 1x1");

        Profile cut = profile_boolean(make_rect({0, 0}, {4, 4}),
                                      make_rect({3, -1}, {5, 5}), ProfileBool::Difference);
        CHECK(is_valid(cut) && near(cut.signed_area(), 12.0, 1e-6),
              "2D difference 4x4 minus right strip");

        Profile slot = make_slot({-2, 0}, {2, 0}, 1.0);
        const double slot_area = 4.0 * 1.0 + 3.14159265 * 0.25;
        CHECK(is_valid(slot) && near(slot.signed_area(), slot_area, 0.02),
              "slot area rect+caps");

        Profile circ = make_circle({0, 0}, 2.0);
        CHECK(is_valid(circ) && near(circ.signed_area(), 3.14159265, 0.02),
              "circle area pi r^2");
    }

    // --- validator -----------------------------------------------------------
    {
        EditMesh b = box(2, 2, 2);
        CHECK(validate_solids(b).ok, "box validates as closed solid");

        EditMesh open = b;
        open.tris.pop_back();
        open.tri_material.pop_back();
        open.tri_solid.pop_back();
        SolidValidation v = validate_solids(open);
        CHECK(!v.ok && v.open_edges > 0, "missing triangle detected as open");

        EditMesh flipped = b;
        std::swap(flipped.tris[0].y, flipped.tris[0].z);
        CHECK(!validate_solids(flipped).ok, "flipped winding detected");
    }

    // --- face_profile --------------------------------------------------------
    {
        EditMesh b = box(4, 2, 1);
        uint32_t top = EditMesh::kNone;
        for (uint32_t f = 0; f < (uint32_t)b.faces.size(); ++f)
            if (b.faces[f].normal.z > 0.9f) top = f;
        CHECK(top != EditMesh::kNone, "box has a top face");
        PlaneFrame frame;
        Profile p = face_profile(b, top, &frame);
        CHECK(!p.empty() && near(p.signed_area(), 8.0, 1e-3), "top face profile 4x2");
        CHECK(near(frame.z.z, 1.0, 1e-6), "top face frame normal +z");
    }

    // --- BooleanBodies -------------------------------------------------------
    {
        EditMesh doc = box(2, 2, 2);
        EditMesh other = box(2, 2, 2);
        // Shift the second box so it overlaps half of the first.
        for (auto& p : other.pos) p.x += 1.0f;
        doc.append(other);
        CHECK(body_count(doc) == 2, "two bodies before boolean");
        doc.set_material_solids({0}, 3);
        doc.set_material_solids({1}, 5);

        const std::vector<char> before = snapshot(doc);

        BooleanBodies uni{{0}, {1}, BodyBool::Union};
        OperationResult r = evaluate(doc, uni);
        CHECK(r.ok(), "union succeeds");
        CHECK(snapshot(doc) == before, "evaluate does not mutate input");
        CHECK(body_count(r.mesh) == 1, "union yields one body");
        CHECK(near(total_volume(r.mesh), 12.0, 1e-6), "union volume 12");
        CHECK(validate_solids(r.mesh).ok, "union output watertight");
        // Provenance: material regions survive.
        bool has3 = false, has5 = false;
        for (uint8_t m : r.mesh.tri_material) {
            has3 |= m == 3;
            has5 |= m == 5;
        }
        CHECK(has3 && has5, "union keeps both bodies' materials");

        OperationResult d =
            evaluate(doc, BooleanBodies{{0}, {1}, BodyBool::Difference});
        CHECK(d.ok() && near(total_volume(d.mesh), 4.0, 1e-6), "difference volume 4");
        CHECK(body_count(d.mesh) == 1, "difference consumes the cutter");

        OperationResult ix =
            evaluate(doc, BooleanBodies{{0}, {1}, BodyBool::Intersection});
        CHECK(ix.ok() && near(total_volume(ix.mesh), 4.0, 1e-6), "intersection volume 4");

        // Determinism: identical inputs -> bytewise identical results.
        OperationResult d2 =
            evaluate(doc, BooleanBodies{{0}, {1}, BodyBool::Difference});
        CHECK(snapshot(d.mesh) == snapshot(d2.mesh), "difference deterministic");

        CHECK(evaluate(doc, BooleanBodies{{0}, {0}, BodyBool::Union}).status ==
                  OpStatus::InvalidTargets,
              "same body on both sides rejected");
        CHECK(evaluate(doc, BooleanBodies{{0}, {7}, BodyBool::Union}).status ==
                  OpStatus::InvalidTargets,
              "missing body rejected");

        // Open mesh input fails closed.
        EditMesh openmesh = doc;
        openmesh.tris.pop_back();
        openmesh.tri_material.pop_back();
        openmesh.tri_solid.pop_back();
        openmesh.rebuild_topology();
        OperationResult bad =
            evaluate(openmesh, BooleanBodies{{0}, {1}, BodyBool::Union});
        CHECK(bad.status == OpStatus::EvaluatorFailure, "open mesh rejected");
    }

    // --- ExtrudeProfile ------------------------------------------------------
    {
        EditMesh doc = box(4, 4, 2);

        // Standalone Add: new body above the box.
        ExtrudeProfile add;
        add.profile = make_rect({-1, -1}, {1, 1});
        add.frame = PlaneFrame::from_normal({0, 0, 3}, {0, 0, 1});
        add.distance = 1.0;
        OperationResult ra = evaluate(doc, add);
        CHECK(ra.ok() && body_count(ra.mesh) == 2, "standalone extrude adds a body");
        CHECK(ra.new_bodies.size() == 1, "standalone extrude reports new body");
        CHECK(near(total_volume(ra.mesh), 32.0 + 4.0, 1e-6), "extrude add volume");

        // Add united into the existing body (boss).
        ExtrudeProfile boss = add;
        boss.frame = PlaneFrame::from_normal({0, 0, 2}, {0, 0, 1});
        boss.targets = {0};
        OperationResult rb = evaluate(doc, boss);
        CHECK(rb.ok() && body_count(rb.mesh) == 1, "boss unions into target");
        CHECK(near(total_volume(rb.mesh), 32.0 + 4.0, 1e-6), "boss volume");
        CHECK(validate_solids(rb.mesh).ok, "boss output watertight");

        // Cut a square through-hole.
        ExtrudeProfile cut;
        cut.profile = make_rect({-0.5, -0.5}, {0.5, 0.5});
        cut.frame = PlaneFrame::from_normal({0, 0, 2.5}, {0, 0, 1});
        cut.distance = -3.5; // down through the whole box
        cut.mode = BoolMode::Cut;
        OperationResult rc = evaluate(doc, cut);
        CHECK(rc.ok() && near(total_volume(rc.mesh), 32.0 - 2.0, 1e-6),
              "extrude cut removes 1x1x2 tunnel");
        CHECK(validate_solids(rc.mesh).ok, "cut output watertight");
        CHECK(body_count(rc.mesh) == 1 && rc.mesh.tri_solid[0] == 0,
              "cut keeps body id");

        // Intersect.
        ExtrudeProfile ix = cut;
        ix.mode = BoolMode::Intersect;
        OperationResult rx = evaluate(doc, ix);
        CHECK(rx.ok() && near(total_volume(rx.mesh), 2.0, 1e-6),
              "extrude intersect keeps 1x1x2 core");

        // Failures.
        ExtrudeProfile zero = add;
        zero.distance = 0.0;
        CHECK(evaluate(doc, zero).status == OpStatus::InvalidParams,
              "zero distance rejected");
        ExtrudeProfile openp = add;
        openp.profile.loops = {{{0, 0}, {1, 0}}};
        CHECK(evaluate(doc, openp).status == OpStatus::OpenProfile,
              "open profile rejected");
        ExtrudeProfile bow = add;
        bow.profile.loops = {{{0, 0}, {2, 2}, {2, 0}, {0, 2}}};
        CHECK(evaluate(doc, bow).status == OpStatus::SelfIntersecting,
              "self-intersecting profile rejected");
        // A cut that would erase the body entirely fails closed.
        ExtrudeProfile all = cut;
        all.profile = make_rect({-3, -3}, {3, 3});
        all.distance = -4.0;
        CHECK(evaluate(doc, all).status == OpStatus::EmptyResult,
              "cut erasing the body fails closed");
    }

    // --- Hole ----------------------------------------------------------------
    {
        EditMesh doc = box(4, 4, 2);
        Hole h;
        h.frame = PlaneFrame::from_normal({0, 0, 2}, {0, 0, 1});
        h.diameter = 1.0;
        h.through = true;
        OperationResult r = evaluate(doc, h);
        const double drill = 3.14159265 * 0.5 * 0.5 * 2.0; // pi r^2 * depth
        CHECK(r.ok(), "through hole succeeds");
        CHECK(near(total_volume(r.mesh), 32.0 - drill, 0.05), "through hole volume");
        CHECK(validate_solids(r.mesh).ok, "hole output watertight");

        Hole blind = h;
        blind.through = false;
        blind.depth = 1.0;
        OperationResult rb = evaluate(doc, blind);
        CHECK(rb.ok() && near(total_volume(rb.mesh), 32.0 - drill * 0.5, 0.05),
              "blind hole volume");

        blind.depth = -1.0;
        CHECK(evaluate(doc, blind).status == OpStatus::InvalidParams,
              "negative depth rejected");
        Hole bad = h;
        bad.diameter = 0.0;
        CHECK(evaluate(doc, bad).status == OpStatus::InvalidParams,
              "zero diameter rejected");
    }

    // --- Pocket --------------------------------------------------------------
    {
        EditMesh doc = box(4, 4, 2);
        Pocket p;
        p.profile = make_rect({-1, -1}, {1, 1});
        p.frame = PlaneFrame::from_normal({0, 0, 2}, {0, 0, 1});
        p.depth = 0.5;
        OperationResult r = evaluate(doc, p);
        CHECK(r.ok() && near(total_volume(r.mesh), 32.0 - 2.0, 1e-6),
              "pocket removes 2x2x0.5");
        CHECK(validate_solids(r.mesh).ok, "pocket output watertight");
        // Bounds unchanged: pocket digs in, never grows the part.
        CHECK(near(r.mesh.bmax.z, 2.0, 1e-5), "pocket does not grow bounds");
    }

    // --- OffsetFace (exact PushPull) ----------------------------------------
    {
        EditMesh doc = box(2, 2, 2);
        doc.set_material_solids({0}, 4);
        uint32_t top = EditMesh::kNone;
        for (uint32_t f = 0; f < (uint32_t)doc.faces.size(); ++f)
            if (doc.faces[f].normal.z > 0.9f) top = f;

        OperationResult grow = evaluate(doc, OffsetFace{top, 1.0});
        CHECK(grow.ok() && near(total_volume(grow.mesh), 12.0, 1e-4),
              "offset face +1 grows volume 8->12");
        CHECK(near(grow.mesh.bmax.z, 3.0, 1e-5), "offset face +1 raises top to z=3");
        CHECK(validate_solids(grow.mesh).ok, "grow output watertight");
        CHECK(grow.mesh.faces.size() == 6, "grown box is still six faces");
        bool all4 = true;
        for (uint8_t m : grow.mesh.tri_material) all4 &= m == 4;
        CHECK(all4, "grown box keeps its material everywhere");

        OperationResult shave = evaluate(doc, OffsetFace{top, -0.5});
        CHECK(shave.ok() && near(total_volume(shave.mesh), 6.0, 1e-4),
              "offset face -0.5 shaves volume 8->6");
        CHECK(near(shave.mesh.bmax.z, 1.5, 1e-5), "offset face -0.5 lowers top");

        CHECK(evaluate(doc, OffsetFace{top, 0.0}).status == OpStatus::InvalidParams,
              "zero offset rejected");
        CHECK(evaluate(doc, OffsetFace{9999, 1.0}).status == OpStatus::InvalidTargets,
              "missing face rejected");
    }

    // --- ChamferEdges --------------------------------------------------------
    {
        EditMesh doc = box(2, 2, 2);
        // Find a mesh edge on the top-north corner (z=2, y=1 line).
        uint32_t eid = EditMesh::kNone;
        for (uint32_t e = 0; e < (uint32_t)doc.edges.size(); ++e) {
            const auto& ed = doc.edges[e];
            if (!ed.feature || ed.t1 == EditMesh::kNone) continue;
            const glm::vec3 a = doc.pos[ed.v0], b = doc.pos[ed.v1];
            if (near(a.z, 2.0, 1e-5) && near(b.z, 2.0, 1e-5) && near(a.y, 1.0, 1e-5) &&
                near(b.y, 1.0, 1e-5))
                eid = e;
        }
        CHECK(eid != EditMesh::kNone, "found top-north box edge");
        OperationResult r = evaluate(doc, ChamferEdges{{eid}, 0.25});
        // Wedge removed: d^2/2 * length = 0.03125 * 2.
        CHECK(r.ok(), "chamfer succeeds");
        CHECK(near(total_volume(r.mesh), 8.0 - 0.0625, 1e-4), "chamfer volume");
        CHECK(validate_solids(r.mesh).ok, "chamfer output watertight");
        bool has_chamfer_face = false;
        for (const auto& f : r.mesh.faces) {
            const glm::vec3 want = glm::normalize(glm::vec3(0, 1, 1));
            if (glm::dot(f.normal, want) > 0.999f) has_chamfer_face = true;
        }
        CHECK(has_chamfer_face, "45-degree chamfer face exists");

        CHECK(evaluate(doc, ChamferEdges{{eid}, 0.0}).status == OpStatus::InvalidParams,
              "zero chamfer rejected");
        CHECK(evaluate(doc, ChamferEdges{{999999}, 0.25}).status ==
                  OpStatus::InvalidTargets,
              "missing edge rejected");
    }

    // --- SplitBodies ---------------------------------------------------------
    {
        EditMesh doc = box(2, 2, 2);
        SplitBodies s;
        s.bodies = {0};
        s.plane = PlaneFrame::from_normal({0, 0, 1}, {0, 0, 1});
        OperationResult r = evaluate(doc, s);
        CHECK(r.ok() && body_count(r.mesh) == 2, "split yields two bodies");
        CHECK(r.new_bodies.size() == 1, "split reports the new body");
        CHECK(near(total_volume(r.mesh), 8.0, 1e-5), "split conserves volume");
        CHECK(near(solid_volume(r.mesh, 0), 4.0, 1e-5), "upper half keeps id 0");
        CHECK(validate_solids(r.mesh).ok, "split output watertight");

        s.plane = PlaneFrame::from_normal({0, 0, 5}, {0, 0, 1});
        CHECK(evaluate(doc, s).status == OpStatus::Unsupported,
              "plane missing the body fails");
    }

    // --- MirrorBodies --------------------------------------------------------
    {
        EditMesh doc = box(2, 2, 2);
        for (auto& p : doc.pos) p.x += 2.0f; // move off the mirror plane
        doc.recompute_bounds();
        MirrorBodies m;
        m.bodies = {0};
        m.plane = PlaneFrame::from_normal({0, 0, 0}, {1, 0, 0});
        OperationResult r = evaluate(doc, m);
        CHECK(r.ok() && body_count(r.mesh) == 2, "mirror keeps original + copy");
        CHECK(near(total_volume(r.mesh), 16.0, 1e-5),
              "mirrored copy has positive volume (winding flipped)");
        CHECK(validate_solids(r.mesh).ok, "mirror output watertight");
        CHECK(near(r.mesh.bmin.x, -3.0, 1e-5), "copy lands across the plane");

        m.keep_original = false;
        OperationResult rm = evaluate(doc, m);
        CHECK(rm.ok() && body_count(rm.mesh) == 1, "in-place mirror keeps one body");
        CHECK(near(total_volume(rm.mesh), 8.0, 1e-5), "in-place mirror volume");
        CHECK(validate_solids(rm.mesh).ok, "in-place mirror watertight");
    }

    // --- Patterns ------------------------------------------------------------
    {
        EditMesh doc = box(1, 1, 1);
        LinearPattern lp;
        lp.bodies = {0};
        lp.step = {2.0, 0.0, 0.0};
        lp.count = 3;
        OperationResult r = evaluate(doc, lp);
        CHECK(r.ok() && body_count(r.mesh) == 3, "linear pattern 3 instances");
        CHECK(r.new_bodies.size() == 2, "linear pattern reports 2 new bodies");
        CHECK(near(total_volume(r.mesh), 3.0, 1e-5), "linear pattern volume");
        CHECK(near(r.mesh.bmax.x, 4.5, 1e-5), "linear pattern extent");
        CHECK(validate_solids(r.mesh).ok, "linear pattern watertight");

        CircularPattern cp;
        cp.bodies = {0};
        cp.axis_origin = {5.0, 0.0, 0.0};
        cp.axis_dir = {0.0, 0.0, 1.0};
        cp.step_deg = 90.0;
        cp.count = 4;
        OperationResult rc = evaluate(doc, cp);
        CHECK(rc.ok() && body_count(rc.mesh) == 4, "circular pattern 4 instances");
        CHECK(near(total_volume(rc.mesh), 4.0, 1e-4), "circular pattern volume");
        CHECK(validate_solids(rc.mesh).ok, "circular pattern watertight");

        lp.count = 1;
        CHECK(evaluate(doc, lp).status == OpStatus::InvalidParams,
              "count < 2 rejected");
    }

    // --- Transform / Delete --------------------------------------------------
    {
        EditMesh doc = box(1, 1, 1);
        EditMesh other = box(1, 1, 1);
        for (auto& p : other.pos) p.x += 3.0f;
        doc.append(other);

        TransformBodies t;
        t.bodies = {1};
        t.matrix = glm::translate(glm::dmat4(1.0), glm::dvec3(0.0, 5.0, 0.0));
        OperationResult r = evaluate(doc, t);
        CHECK(r.ok() && near(r.mesh.bmax.y, 5.5, 1e-5), "transform moves body 1");
        CHECK(near(total_volume(r.mesh), 2.0, 1e-5), "transform conserves volume");

        // Reflection through a transform flips winding — volume must stay +.
        TransformBodies refl;
        refl.bodies = {0};
        refl.matrix = glm::scale(glm::dmat4(1.0), glm::dvec3(-1.0, 1.0, 1.0));
        OperationResult rr = evaluate(doc, refl);
        CHECK(rr.ok() && near(total_volume(rr.mesh), 2.0, 1e-5),
              "reflected transform keeps positive volume");
        CHECK(validate_solids(rr.mesh).ok, "reflected body watertight");

        OperationResult rd = evaluate(doc, DeleteBodies{{1}});
        CHECK(rd.ok() && body_count(rd.mesh) == 1, "delete removes body");
        CHECK(evaluate(doc, DeleteBodies{{5}}).status == OpStatus::InvalidTargets,
              "delete missing body rejected");
    }

    // --- provenance through a STEP-like seeded mesh --------------------------
    {
        // Simulate a STEP import: authored face ids per triangle.
        EditMesh doc = box(4, 4, 2);
        CHECK(doc.faces.size() == 6, "box has six authored faces");
        // Color one side face and drill through the top: the side face must
        // keep its material and its face id.
        uint32_t side = EditMesh::kNone;
        for (uint32_t f = 0; f < (uint32_t)doc.faces.size(); ++f)
            if (doc.faces[f].normal.x > 0.9f) side = f;
        doc.set_material_faces({side}, 7);

        Hole h;
        h.frame = PlaneFrame::from_normal({0, 0, 2}, {0, 0, 1});
        h.diameter = 1.0;
        OperationResult r = evaluate(doc, h);
        CHECK(r.ok(), "provenance hole succeeds");
        bool side_material_survives = false;
        for (uint32_t t = 0; t < (uint32_t)r.mesh.tris.size(); ++t)
            if (r.mesh.tri_material[t] == 7 &&
                r.mesh.tri_normal(t).x > 0.9f)
                side_material_survives = true;
        CHECK(side_material_survives, "side face material survives the drill");
        // The barrel of the hole grew into its own logical face.
        CHECK(r.mesh.faces.size() > 6, "drill adds barrel face(s)");
    }

    std::printf("geom_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
