// Photon Geometry evaluator: the ONLY file that touches Manifold's solid API.
// Every operation follows the same shape: prepare (validate params, convert
// affected solids to double-precision Manifold objects with face provenance),
// evaluate, assemble a whole new EditMesh (untouched bodies copied verbatim,
// affected bodies rebuilt from the evaluator output), validate, and return.
// The input snapshot is never mutated; a failure returns a stable code and no
// mesh.
//
// Provenance: document solids enter Manifold with faceID = logical face id,
// which Manifold maintains through booleans. Output triangles from document
// runs recover their face seed and material directly; triangles born from tool
// bodies (drills, prisms, wedges) get kNone seeds and region-grow into fresh
// logical faces during rebuild_topology.
#include "ops.hpp"
#include "validate.hpp"

#include <manifold/manifold.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <unordered_set>

namespace photon::geom {

namespace {

constexpr double kPi = 3.14159265358979323846;

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

bool finite(double v) { return std::isfinite(v); }
bool finite3(const glm::dvec3& v) {
    return finite(v.x) && finite(v.y) && finite(v.z);
}

OperationResult fail(OpStatus s, std::string detail = {}) {
    OperationResult r;
    r.status = s;
    r.detail = std::move(detail);
    return r;
}

// ---------------------------------------------------------------------------
// EditMesh <-> Manifold adapter
// ---------------------------------------------------------------------------

struct Provenance {
    // originalIDs of runs sourced from the document (faceID = logical face id).
    std::unordered_set<uint32_t> doc_ids;
    // originalID -> material for evaluator-born tool bodies.
    std::unordered_map<uint32_t, uint8_t> tool_mat;
    // logical face id -> material (faces are material-uniform).
    std::unordered_map<uint32_t, uint8_t> face_mat;
};

// One document solid -> Manifold. Returns an empty Manifold (IsEmpty) when the
// solid has no triangles; a Manifold with Status()!=NoError when not closed.
manifold::Manifold solid_to_manifold(const EditMesh& em, uint32_t solid,
                                     Provenance* prov) {
    manifold::MeshGL64 m;
    m.numProp = 3;
    std::unordered_map<uint32_t, uint64_t> vmap;
    for (uint32_t t = 0; t < (uint32_t)em.tris.size(); ++t) {
        if (em.tri_solid[t] != solid) continue;
        const glm::uvec3& tr = em.tris[t];
        for (uint32_t v : {tr.x, tr.y, tr.z}) {
            auto [it, inserted] = vmap.emplace(v, vmap.size());
            if (inserted) {
                m.vertProperties.push_back(em.pos[v].x);
                m.vertProperties.push_back(em.pos[v].y);
                m.vertProperties.push_back(em.pos[v].z);
            }
            m.triVerts.push_back(it->second);
        }
        const uint32_t face = t < em.tri_face.size() ? em.tri_face[t] : EditMesh::kNone;
        m.faceID.push_back(face == EditMesh::kNone ? (uint64_t)0 : (uint64_t)face);
        if (face != EditMesh::kNone)
            prov->face_mat.emplace(face, em.tri_material[t]);
    }
    if (m.triVerts.empty()) return manifold::Manifold();

    const uint32_t oid = manifold::Manifold::ReserveIDs(1);
    m.runIndex = {0, (uint64_t)m.triVerts.size()};
    m.runOriginalID = {oid};
    m.Merge(); // tolerate hairline cracks from float import welding
    prov->doc_ids.insert(oid);
    return manifold::Manifold(m);
}

// Register an evaluator-born tool body so its output runs carry a material.
// Must be called on the FRESH construction (Extrude/Cylinder/...), before any
// transform derives a new Manifold — OriginalID is only guaranteed there; the
// runs of derived objects still reference the registered id.
manifold::Manifold register_tool(manifold::Manifold m, uint8_t material,
                                 Provenance* prov) {
    const int oid = m.OriginalID();
    if (oid >= 0) prov->tool_mat.emplace((uint32_t)oid, material);
    return m;
}

manifold::mat3x4 frame_transform(const PlaneFrame& f) {
    return manifold::mat3x4({f.x.x, f.x.y, f.x.z}, {f.y.x, f.y.y, f.y.z},
                            {f.z.x, f.z.y, f.z.z},
                            {f.origin.x, f.origin.y, f.origin.z});
}

manifold::Polygons profile_polygons(const Profile& p) {
    manifold::Polygons polys;
    polys.reserve(p.loops.size());
    for (const auto& loop : p.loops) {
        manifold::SimplePolygon sp;
        sp.reserve(loop.size());
        for (const glm::dvec2& v : loop) sp.push_back({v.x, v.y});
        polys.push_back(std::move(sp));
    }
    return polys;
}

// A body that survives evaluation and its (possibly reused) solid id.
struct OutBody {
    manifold::Manifold man;
    uint32_t solid_id = 0;
};

// Build the result EditMesh: untouched input triangles verbatim (stable ids,
// faces, materials), evaluated bodies appended with provenance-derived seeds.
OpStatus assemble(const EditMesh& in, const std::vector<uint8_t>& affected,
                  std::vector<OutBody>& bodies, const Provenance& prov,
                  EditMesh* out, std::string* detail) {
    std::vector<uint32_t> face_seeds;
    out->pos.clear();
    out->tris.clear();
    out->tri_material.clear();
    out->tri_solid.clear();
    out->tri_face.clear();
    // Imported material ids (faces and tool bodies) keep addressing the
    // document's table.
    out->imported_materials = in.imported_materials;

    // Untouched geometry: copy with a vertex remap, keep global face ids.
    std::unordered_map<uint32_t, uint32_t> vmap;
    for (uint32_t t = 0; t < (uint32_t)in.tris.size(); ++t) {
        const uint32_t s = in.tri_solid[t];
        if (s < affected.size() && affected[s]) continue;
        glm::uvec3 tr = in.tris[t];
        for (int k = 0; k < 3; ++k) {
            auto [it, inserted] = vmap.emplace(tr[k], (uint32_t)out->pos.size());
            if (inserted) out->pos.push_back(in.pos[tr[k]]);
            tr[k] = it->second;
        }
        out->tris.push_back(tr);
        out->tri_material.push_back(in.tri_material[t]);
        out->tri_solid.push_back(s);
        face_seeds.push_back(t < in.tri_face.size() ? in.tri_face[t] : EditMesh::kNone);
    }

    // Face seeds from the evaluator collide with input ids only when they mean
    // the same logical face, and rebuild_topology groups by (seed, solid) — so
    // reusing input face ids for surviving geometry is exactly what preserves
    // selection identity.
    for (OutBody& b : bodies) {
        manifold::MeshGL64 m = b.man.GetMeshGL64();
        if (m.triVerts.empty()) continue;

        // Canonical vertex after property-seam merging.
        std::vector<uint64_t> canon(m.NumVert());
        for (uint64_t v = 0; v < m.NumVert(); ++v) canon[v] = v;
        for (size_t i = 0; i < m.mergeFromVert.size(); ++i)
            canon[m.mergeFromVert[i]] = m.mergeToVert[i];

        std::unordered_map<uint64_t, uint32_t> bmap;
        auto emit_vert = [&](uint64_t v) {
            v = canon[v];
            auto [it, inserted] = bmap.emplace(v, (uint32_t)out->pos.size());
            if (inserted)
                out->pos.push_back(glm::vec3((float)m.vertProperties[v * m.numProp + 0],
                                             (float)m.vertProperties[v * m.numProp + 1],
                                             (float)m.vertProperties[v * m.numProp + 2]));
            return it->second;
        };

        const size_t nrun = m.runOriginalID.size();
        for (size_t r = 0; r < nrun; ++r) {
            const uint32_t oid = m.runOriginalID[r];
            const bool from_doc = prov.doc_ids.count(oid) != 0;
            uint8_t tool_material = 0;
            if (!from_doc) {
                auto it = prov.tool_mat.find(oid);
                if (it != prov.tool_mat.end()) tool_material = it->second;
            }
            const uint64_t t0 = m.runIndex[r] / 3;
            const uint64_t t1 = (r + 1 < m.runIndex.size() ? m.runIndex[r + 1]
                                                           : m.triVerts.size()) /
                                3;
            for (uint64_t t = t0; t < t1; ++t) {
                const uint32_t a = emit_vert(m.triVerts[t * 3 + 0]);
                const uint32_t b2 = emit_vert(m.triVerts[t * 3 + 1]);
                const uint32_t c = emit_vert(m.triVerts[t * 3 + 2]);
                if (a == b2 || b2 == c || a == c) continue;
                out->tris.push_back({a, b2, c});
                out->tri_solid.push_back(b.solid_id);

                uint32_t seed = EditMesh::kNone;
                uint8_t mat = tool_material;
                if (from_doc && t < m.faceID.size()) {
                    seed = (uint32_t)m.faceID[t];
                    auto fm = prov.face_mat.find(seed);
                    mat = fm != prov.face_mat.end() ? fm->second : 0;
                }
                out->tri_material.push_back(mat);
                face_seeds.push_back(seed);
            }
        }
    }

    if (out->tris.empty()) {
        if (detail) *detail = "operation removed all geometry";
        return OpStatus::EmptyResult;
    }
    out->rebuild_topology(30.0f, &face_seeds, nullptr);

    // Face coalescing: a face born from tool geometry (kNone seed) that meets
    // a surviving seeded face across a SMOOTH edge is a continuation of it —
    // e.g. the side band of an outward face offset extends the body's side
    // face. Adopt the seed of the smooth neighbor sharing the longest boundary
    // (same solid + material only) and rebuild once, so selection and imported
    // face identity behave as if the face simply grew.
    {
        const float cos_crease = std::cos(glm::radians(30.0f));
        std::vector<uint8_t> face_new(out->faces.size(), 0);
        for (uint32_t t = 0; t < (uint32_t)out->tris.size(); ++t)
            if (face_seeds[t] == EditMesh::kNone && out->tri_face[t] < face_new.size())
                face_new[out->tri_face[t]] = 1;

        // (new face, neighbor face) -> total shared smooth-edge length.
        std::unordered_map<uint64_t, double> shared;
        for (const EditMesh::Edge& e : out->edges) {
            if (e.t1 == EditMesh::kNone) continue;
            uint32_t fa = out->tri_face[e.t0], fb = out->tri_face[e.t1];
            if (fa == fb) continue;
            if (face_new[fa] == face_new[fb]) continue; // need exactly one new
            if (face_new[fb]) std::swap(fa, fb);        // fa = new, fb = seeded
            if (out->faces[fa].solid != out->faces[fb].solid) continue;
            if (out->tri_material[e.t0] != out->tri_material[e.t1]) continue;
            if (glm::dot(out->tri_normal(e.t0), out->tri_normal(e.t1)) < cos_crease)
                continue;
            shared[((uint64_t)fa << 32) | fb] +=
                glm::length(out->pos[e.v1] - out->pos[e.v0]);
        }
        if (!shared.empty()) {
            std::unordered_map<uint32_t, std::pair<uint32_t, double>> best;
            for (const auto& [key, len] : shared) {
                const uint32_t fa = (uint32_t)(key >> 32), fb = (uint32_t)key;
                auto it = best.find(fa);
                if (it == best.end() || len > it->second.second)
                    best[fa] = {fb, len};
            }
            bool changed = false;
            for (const auto& [fa, pick] : best) {
                const uint32_t adopt = face_seeds[out->faces[pick.first].tris[0]];
                if (adopt == EditMesh::kNone) continue;
                for (uint32_t t : out->faces[fa].tris) face_seeds[t] = adopt;
                changed = true;
            }
            if (changed) out->rebuild_topology(30.0f, &face_seeds, nullptr);
        }
    }
    return OpStatus::Ok;
}

// Validate params/targets, then run the closed-solid checks on the affected
// bodies of the assembled result.
OperationResult finish(const EditMesh& in, const std::vector<uint8_t>& affected,
                       std::vector<OutBody> bodies, const Provenance& prov,
                       std::vector<uint32_t> new_bodies, OpTiming timing,
                       Clock::time_point t_total) {
    OperationResult r;
    Clock::time_point t = Clock::now();
    OpStatus s = assemble(in, affected, bodies, prov, &r.mesh, &r.detail);
    timing.rebuild_ms = ms_since(t);
    if (s != OpStatus::Ok) {
        r.status = s;
        return r;
    }

    t = Clock::now();
    std::vector<uint8_t> check(r.mesh.solid_count, 0);
    bool any = false;
    for (const OutBody& b : bodies)
        if (b.solid_id < check.size()) {
            check[b.solid_id] = 1;
            any = true;
        }
    if (any) {
        SolidValidation v = validate_solids(r.mesh, &check);
        if (!v.ok) {
            OperationResult bad = fail(OpStatus::NonManifoldResult, v.detail);
            bad.timing = timing;
            return bad;
        }
    }
    timing.validate_ms = ms_since(t);
    timing.total_ms = ms_since(t_total);
    r.status = OpStatus::Ok;
    r.new_bodies = std::move(new_bodies);
    r.timing = timing;
    return r;
}

// --- shared helpers ---------------------------------------------------------

bool bodies_exist(const EditMesh& em, const std::vector<uint32_t>& ids) {
    if (ids.empty()) return false;
    std::vector<uint8_t> present(em.solid_count, 0);
    for (uint32_t t = 0; t < (uint32_t)em.tris.size(); ++t)
        if (em.tri_solid[t] < present.size()) present[em.tri_solid[t]] = 1;
    for (uint32_t id : ids)
        if (id >= em.solid_count || !present[id]) return false;
    return true;
}

std::vector<uint32_t> all_body_ids(const EditMesh& em) {
    std::vector<uint8_t> present(em.solid_count, 0);
    for (uint32_t t = 0; t < (uint32_t)em.tris.size(); ++t)
        if (em.tri_solid[t] < present.size()) present[em.tri_solid[t]] = 1;
    std::vector<uint32_t> ids;
    for (uint32_t s = 0; s < em.solid_count; ++s)
        if (present[s]) ids.push_back(s);
    return ids;
}

double scene_diag(const EditMesh& em) {
    return std::max(1e-6, (double)glm::length(em.bmax - em.bmin));
}

OpStatus profile_status(const Profile& p) {
    for (const auto& l : p.loops)
        if (!l.empty() && l.size() < 3) return OpStatus::OpenProfile;
    if (p.empty()) return OpStatus::OpenProfile;
    return OpStatus::SelfIntersecting; // normalize() rejected a real profile
}

// Subtract/intersect `tool` against each target body separately so bodies
// keep their identity; union merges every target INTO the lowest target id.
OperationResult apply_tool(const EditMesh& in, const std::vector<uint32_t>& targets,
                           manifold::Manifold tool, BoolMode mode, Provenance& prov,
                           OpTiming timing, Clock::time_point t_total,
                           bool allow_vanish = false) {
    std::vector<uint8_t> affected(in.solid_count, 0);
    for (uint32_t s : targets) affected[s] = 1;

    Clock::time_point t = Clock::now();
    std::vector<OutBody> out;
    if (mode == BoolMode::Add) {
        std::vector<manifold::Manifold> parts;
        uint32_t keep_id = ~0u;
        for (uint32_t s : targets) {
            manifold::Manifold m = solid_to_manifold(in, s, &prov);
            if (m.Status() != manifold::Manifold::Error::NoError)
                return fail(OpStatus::EvaluatorFailure, "target body is not a closed solid");
            parts.push_back(std::move(m));
            keep_id = std::min(keep_id, s);
        }
        parts.push_back(std::move(tool));
        manifold::Manifold u =
            manifold::Manifold::BatchBoolean(parts, manifold::OpType::Add);
        if (u.Status() != manifold::Manifold::Error::NoError || u.IsEmpty())
            return fail(OpStatus::EvaluatorFailure, "union failed");
        out.push_back({std::move(u), keep_id == ~0u ? in.solid_count : keep_id});
    } else {
        const manifold::OpType op = mode == BoolMode::Cut
                                        ? manifold::OpType::Subtract
                                        : manifold::OpType::Intersect;
        for (uint32_t s : targets) {
            manifold::Manifold m = solid_to_manifold(in, s, &prov);
            if (m.Status() != manifold::Manifold::Error::NoError)
                return fail(OpStatus::EvaluatorFailure, "target body is not a closed solid");
            manifold::Manifold res = m.Boolean(tool, op);
            if (res.Status() != manifold::Manifold::Error::NoError)
                return fail(OpStatus::EvaluatorFailure, "boolean evaluation failed");
            if (res.IsEmpty()) {
                if (!allow_vanish)
                    return fail(OpStatus::EmptyResult, "body would be removed entirely");
                continue; // vanished body: drop it
            }
            out.push_back({std::move(res), s});
        }
        if (out.empty() && !allow_vanish)
            return fail(OpStatus::EmptyResult, "no body survived");
    }
    timing.evaluate_ms = ms_since(t);

    std::vector<uint32_t> new_bodies;
    if (mode == BoolMode::Add && !out.empty() && out.front().solid_id >= in.solid_count)
        new_bodies.push_back(out.front().solid_id);
    return finish(in, affected, std::move(out), prov, std::move(new_bodies), timing,
                  t_total);
}

// Duplicate the tris of `bodies` inside `em` (appending), assigning fresh
// solid ids starting at em.solid_count and reusing face ids as seeds so copies
// keep their imported face boundaries. Returns the first vertex of the copy.
size_t duplicate_with_seeds(EditMesh& em, const std::vector<uint32_t>& bodies,
                            std::vector<uint32_t>* face_seeds) {
    std::vector<uint8_t> take(em.solid_count, 0);
    for (uint32_t s : bodies)
        if (s < em.solid_count) take[s] = 1;
    std::vector<uint32_t> new_id(em.solid_count, EditMesh::kNone);
    uint32_t next = em.solid_count;

    const size_t first_new_vert = em.pos.size();
    const size_t ntri = em.tris.size();
    std::unordered_map<uint32_t, uint32_t> vmap;
    for (uint32_t t = 0; t < (uint32_t)ntri; ++t) {
        const uint32_t s = em.tri_solid[t];
        if (s >= take.size() || !take[s]) continue;
        if (new_id[s] == EditMesh::kNone) new_id[s] = next++;
        glm::uvec3 tr = em.tris[t];
        for (int k = 0; k < 3; ++k) {
            auto [it, inserted] = vmap.emplace(tr[k], (uint32_t)em.pos.size());
            if (inserted) em.pos.push_back(em.pos[tr[k]]);
            tr[k] = it->second;
        }
        em.tris.push_back(tr);
        em.tri_material.push_back(em.tri_material[t]);
        em.tri_solid.push_back(new_id[s]);
        if (face_seeds)
            face_seeds->push_back(t < em.tri_face.size() ? em.tri_face[t]
                                                         : EditMesh::kNone);
    }
    em.solid_count = next;
    return first_new_vert;
}

// ---------------------------------------------------------------------------
// Operation implementations
// ---------------------------------------------------------------------------

OperationResult op_transform(const EditMesh& in, const TransformBodies& op) {
    const Clock::time_point t_total = Clock::now();
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!finite(op.matrix[c][r])) return fail(OpStatus::InvalidParams);
    if (!bodies_exist(in, op.bodies)) return fail(OpStatus::InvalidTargets);

    OperationResult res;
    res.mesh = in;
    EditMesh& em = res.mesh;
    std::vector<uint32_t> seeds =
        em.tri_face.size() == em.tris.size() ? em.tri_face : std::vector<uint32_t>{};

    std::vector<uint8_t> take(em.solid_count, 0);
    for (uint32_t s : op.bodies) take[s] = 1;
    const glm::dmat4 M = op.matrix;
    std::vector<uint8_t> moved(em.pos.size(), 0);
    const bool flip = glm::determinant(glm::dmat3(M)) < 0.0;
    for (uint32_t t = 0; t < (uint32_t)em.tris.size(); ++t) {
        if (!take[em.tri_solid[t]]) continue;
        glm::uvec3& tr = em.tris[t];
        for (int k = 0; k < 3; ++k)
            if (!moved[tr[k]]) {
                em.pos[tr[k]] = glm::vec3(M * glm::dvec4(glm::dvec3(em.pos[tr[k]]), 1.0));
                moved[tr[k]] = 1;
            }
        if (flip) std::swap(tr.y, tr.z);
    }
    em.rebuild_topology(30.0f, seeds.empty() ? nullptr : &seeds, nullptr);
    res.status = OpStatus::Ok;
    res.timing.total_ms = ms_since(t_total);
    return res;
}

OperationResult op_delete(const EditMesh& in, const DeleteBodies& op) {
    const Clock::time_point t_total = Clock::now();
    if (!bodies_exist(in, op.bodies)) return fail(OpStatus::InvalidTargets);
    OperationResult res;
    res.mesh = in;
    res.mesh.delete_solids(op.bodies);
    if (res.mesh.tris.empty()) return fail(OpStatus::EmptyResult, "document would be empty");
    std::vector<uint32_t> seeds = res.mesh.tri_face;
    res.mesh.rebuild_topology(30.0f, seeds.size() == res.mesh.tris.size() ? &seeds : nullptr,
                              nullptr);
    res.status = OpStatus::Ok;
    res.timing.total_ms = ms_since(t_total);
    return res;
}

OperationResult op_extrude(const EditMesh& in, const ExtrudeProfile& op) {
    const Clock::time_point t_total = Clock::now();
    OpTiming timing;
    const Clock::time_point t_prep = Clock::now();

    if (!finite(op.distance) || op.distance == 0.0 || !finite3(op.frame.origin) ||
        !finite3(op.frame.z))
        return fail(OpStatus::InvalidParams);

    Profile prof = op.profile;
    if (!normalize(&prof)) return fail(profile_status(op.profile));

    std::vector<uint32_t> targets = op.targets;
    if (targets.empty() && op.mode != BoolMode::Add) targets = all_body_ids(in);
    if (!targets.empty() && !bodies_exist(in, targets))
        return fail(OpStatus::InvalidTargets);
    if (op.mode != BoolMode::Add && targets.empty())
        return fail(OpStatus::InvalidTargets, "nothing to cut/intersect");

    Provenance prov;
    // The tool inherits the material of the first target body's first face so
    // cut walls do not flash back to DEFAULT inside a colored part.
    uint8_t tool_material = 0;
    if (!targets.empty())
        for (uint32_t t = 0; t < (uint32_t)in.tris.size(); ++t)
            if (in.tri_solid[t] == targets.front()) {
                tool_material = in.tri_material[t];
                break;
            }

    manifold::Manifold tool =
        manifold::Manifold::Extrude(profile_polygons(prof), std::abs(op.distance));
    if (tool.Status() != manifold::Manifold::Error::NoError || tool.IsEmpty())
        return fail(OpStatus::SelfIntersecting, "profile did not extrude");
    tool = register_tool(std::move(tool), tool_material, &prov);
    if (op.distance < 0.0)
        tool = tool.Translate({0.0, 0.0, op.distance});
    tool = tool.Transform(frame_transform(op.frame));
    timing.prepare_ms = ms_since(t_prep);

    if (op.mode == BoolMode::Add && op.targets.empty()) {
        // Standalone new body.
        std::vector<uint8_t> affected(in.solid_count, 0);
        std::vector<OutBody> out;
        out.push_back({std::move(tool), in.solid_count});
        return finish(in, affected, std::move(out), prov, {in.solid_count}, timing,
                      t_total);
    }
    return apply_tool(in, targets, std::move(tool), op.mode, prov, timing, t_total);
}

OperationResult op_offset_face(const EditMesh& in, const OffsetFace& op) {
    const Clock::time_point t_total = Clock::now();
    OpTiming timing;
    const Clock::time_point t_prep = Clock::now();
    if (!finite(op.distance) || op.distance == 0.0) return fail(OpStatus::InvalidParams);
    if (op.face >= in.faces.size()) return fail(OpStatus::InvalidTargets);
    if (!in.faces[op.face].planar) return fail(OpStatus::NotPlanar);

    PlaneFrame frame;
    Profile prof = face_profile(in, op.face, &frame);
    if (prof.empty()) return fail(OpStatus::Unsupported, "face boundary not extractable");

    const uint32_t body = in.faces[op.face].solid;
    const uint8_t face_material = in.tri_material[in.faces[op.face].tris[0]];
    const double pad = scene_diag(in) * 1e-3;

    Provenance prov;
    manifold::Manifold tool;
    if (op.distance > 0.0) {
        // Grow: prism overlapping slightly INTO the body so the union cannot
        // leave a coplanar sliver at the float-precision boundary.
        tool = manifold::Manifold::Extrude(profile_polygons(prof), op.distance + pad);
        tool = register_tool(std::move(tool), face_material, &prov)
                   .Translate({0.0, 0.0, -pad});
    } else {
        // Shave: prism from just above the surface down to the offset depth.
        tool = manifold::Manifold::Extrude(profile_polygons(prof),
                                           -op.distance + pad);
        tool = register_tool(std::move(tool), face_material, &prov)
                   .Translate({0.0, 0.0, op.distance});
    }
    if (tool.Status() != manifold::Manifold::Error::NoError || tool.IsEmpty())
        return fail(OpStatus::EvaluatorFailure, "face prism failed");
    tool = tool.Transform(frame_transform(frame));
    timing.prepare_ms = ms_since(t_prep);

    return apply_tool(in, {body}, std::move(tool),
                      op.distance > 0.0 ? BoolMode::Add : BoolMode::Cut, prov, timing,
                      t_total);
}

OperationResult op_hole(const EditMesh& in, const Hole& op) {
    const Clock::time_point t_total = Clock::now();
    OpTiming timing;
    const Clock::time_point t_prep = Clock::now();
    if (!finite(op.diameter) || op.diameter <= 0.0) return fail(OpStatus::InvalidParams);
    if (!op.through && (!finite(op.depth) || op.depth <= 0.0))
        return fail(OpStatus::InvalidParams);
    if (!finite3(op.frame.origin) || !finite3(op.frame.z))
        return fail(OpStatus::InvalidParams);

    std::vector<uint32_t> targets = op.targets.empty() ? all_body_ids(in) : op.targets;
    if (!bodies_exist(in, targets)) return fail(OpStatus::InvalidTargets);

    Provenance prov;
    uint8_t tool_material = 0;
    for (uint32_t t = 0; t < (uint32_t)in.tris.size(); ++t)
        if (in.tri_solid[t] == targets.front()) {
            tool_material = in.tri_material[t];
            break;
        }

    const double diag = scene_diag(in);
    const double pad = diag * 1e-3;
    const double r = 0.5 * op.diameter;
    const double len = op.through ? 2.0 * diag + 2.0 * pad : op.depth + pad;
    manifold::Manifold drill = manifold::Manifold::Cylinder(
        len, r, r, circle_segments(r), /*center=*/false);
    drill = register_tool(std::move(drill), tool_material, &prov);
    // Cylinder grows +z from 0; we want it to bore along -frame.z from just
    // above the surface (or clean through for a through hole).
    const double zshift = op.through ? diag + pad : pad;
    drill = drill.Translate({0.0, 0.0, -len + zshift});
    drill = drill.Transform(frame_transform(op.frame));
    timing.prepare_ms = ms_since(t_prep);

    return apply_tool(in, targets, std::move(drill), BoolMode::Cut, prov, timing,
                      t_total);
}

OperationResult op_pocket(const EditMesh& in, const Pocket& op) {
    const Clock::time_point t_total = Clock::now();
    OpTiming timing;
    const Clock::time_point t_prep = Clock::now();
    if (!finite(op.depth) || op.depth <= 0.0) return fail(OpStatus::InvalidParams);
    Profile prof = op.profile;
    if (!normalize(&prof)) return fail(profile_status(op.profile));

    std::vector<uint32_t> targets = op.targets.empty() ? all_body_ids(in) : op.targets;
    if (!bodies_exist(in, targets)) return fail(OpStatus::InvalidTargets);

    Provenance prov;
    uint8_t tool_material = 0;
    for (uint32_t t = 0; t < (uint32_t)in.tris.size(); ++t)
        if (in.tri_solid[t] == targets.front()) {
            tool_material = in.tri_material[t];
            break;
        }

    const double pad = scene_diag(in) * 1e-3;
    manifold::Manifold tool =
        manifold::Manifold::Extrude(profile_polygons(prof), op.depth + pad);
    if (tool.Status() != manifold::Manifold::Error::NoError || tool.IsEmpty())
        return fail(OpStatus::SelfIntersecting, "profile did not extrude");
    tool = register_tool(std::move(tool), tool_material, &prov);
    tool = tool.Translate({0.0, 0.0, -op.depth});
    tool = tool.Transform(frame_transform(op.frame));
    timing.prepare_ms = ms_since(t_prep);
    return apply_tool(in, targets, std::move(tool), BoolMode::Cut, prov, timing,
                      t_total);
}

OperationResult op_boolean(const EditMesh& in, const BooleanBodies& op) {
    const Clock::time_point t_total = Clock::now();
    OpTiming timing;
    const Clock::time_point t_prep = Clock::now();
    if (op.lhs.empty() || op.rhs.empty()) return fail(OpStatus::InvalidTargets);
    if (!bodies_exist(in, op.lhs) || !bodies_exist(in, op.rhs))
        return fail(OpStatus::InvalidTargets);
    for (uint32_t l : op.lhs)
        for (uint32_t r : op.rhs)
            if (l == r) return fail(OpStatus::InvalidTargets, "body on both sides");

    Provenance prov;
    auto side_union = [&](const std::vector<uint32_t>& ids,
                          manifold::Manifold* out) -> bool {
        std::vector<manifold::Manifold> parts;
        for (uint32_t s : ids) {
            manifold::Manifold m = solid_to_manifold(in, s, &prov);
            if (m.Status() != manifold::Manifold::Error::NoError) return false;
            parts.push_back(std::move(m));
        }
        *out = parts.size() == 1
                   ? std::move(parts.front())
                   : manifold::Manifold::BatchBoolean(parts, manifold::OpType::Add);
        return out->Status() == manifold::Manifold::Error::NoError;
    };
    manifold::Manifold lhs, rhs;
    if (!side_union(op.lhs, &lhs) || !side_union(op.rhs, &rhs))
        return fail(OpStatus::EvaluatorFailure, "body is not a closed solid");
    timing.prepare_ms = ms_since(t_prep);

    const Clock::time_point t_eval = Clock::now();
    const manifold::OpType mop = op.mode == BodyBool::Union ? manifold::OpType::Add
                                 : op.mode == BodyBool::Difference
                                     ? manifold::OpType::Subtract
                                     : manifold::OpType::Intersect;
    manifold::Manifold res = lhs.Boolean(rhs, mop);
    if (res.Status() != manifold::Manifold::Error::NoError)
        return fail(OpStatus::EvaluatorFailure, "boolean evaluation failed");
    if (res.IsEmpty()) return fail(OpStatus::EmptyResult);
    timing.evaluate_ms = ms_since(t_eval);

    std::vector<uint8_t> affected(in.solid_count, 0);
    for (uint32_t s : op.lhs) affected[s] = 1;
    for (uint32_t s : op.rhs) affected[s] = 1;
    const uint32_t keep = *std::min_element(op.lhs.begin(), op.lhs.end());
    std::vector<OutBody> out;
    out.push_back({std::move(res), keep});
    return finish(in, affected, std::move(out), prov, {}, timing, t_total);
}

OperationResult op_chamfer(const EditMesh& in, const ChamferEdges& op) {
    const Clock::time_point t_total = Clock::now();
    OpTiming timing;
    const Clock::time_point t_prep = Clock::now();
    if (!finite(op.distance) || op.distance <= 0.0) return fail(OpStatus::InvalidParams);
    if (op.edges.empty()) return fail(OpStatus::InvalidTargets);

    // Expand each picked mesh edge to the full straight logical edge (every
    // collinear feature edge between the same two faces), then build one
    // triangular cutting prism per logical edge.
    struct Wedge {
        uint32_t solid;
        manifold::Manifold prism;
    };
    std::vector<Wedge> wedges;
    std::unordered_set<uint64_t> done; // face pair key
    Provenance prov;

    for (uint32_t eid : op.edges) {
        if (eid >= in.edges.size()) return fail(OpStatus::InvalidTargets);
        const EditMesh::Edge& e = in.edges[eid];
        if (!e.feature || e.t1 == EditMesh::kNone)
            return fail(OpStatus::Unsupported, "not an interior feature edge");
        const uint32_t fa = in.tri_face[e.t0], fb = in.tri_face[e.t1];
        if (fa == fb) return fail(OpStatus::Unsupported, "edge inside one face");
        const uint64_t pair_key = ((uint64_t)std::min(fa, fb) << 32) | std::max(fa, fb);
        if (done.count(pair_key)) continue;
        done.insert(pair_key);

        const EditMesh::Face& FA = in.faces[fa];
        const EditMesh::Face& FB = in.faces[fb];
        if (!FA.planar || !FB.planar) return fail(OpStatus::NotPlanar);
        if (FA.solid != FB.solid)
            return fail(OpStatus::Unsupported, "edge between bodies");

        // Gather every feature edge shared by exactly this face pair.
        const glm::dvec3 p0(in.pos[e.v0]), p1(in.pos[e.v1]);
        glm::dvec3 dir = p1 - p0;
        if (glm::length(dir) < 1e-12) return fail(OpStatus::Unsupported);
        dir = glm::normalize(dir);
        double tmin = 0.0, tmax = glm::length(glm::dvec3(in.pos[e.v1]) - p0);
        for (const EditMesh::Edge& o : in.edges) {
            if (!o.feature || o.t1 == EditMesh::kNone) continue;
            const uint32_t ofa = in.tri_face[o.t0], ofb = in.tri_face[o.t1];
            if (((uint64_t)std::min(ofa, ofb) << 32 | std::max(ofa, ofb)) != pair_key)
                continue;
            for (uint32_t v : {o.v0, o.v1}) {
                const glm::dvec3 p(in.pos[v]);
                const glm::dvec3 off = p - p0;
                if (glm::length(off - dir * glm::dot(off, dir)) >
                    1e-4 * std::max(1.0, glm::length(off)))
                    return fail(OpStatus::Unsupported, "edge is not straight");
                tmin = std::min(tmin, glm::dot(off, dir));
                tmax = std::max(tmax, glm::dot(off, dir));
            }
        }

        const glm::dvec3 na(FA.normal), nb(FB.normal);
        const glm::dvec3 A0 = p0 + dir * tmin;
        const glm::dvec3 mid = 0.5 * (A0 + (p0 + dir * tmax));
        // In-plane directions away from the edge into each face.
        auto into_face = [&](const EditMesh::Face& F) {
            glm::dvec3 d = glm::dvec3(F.center) - mid;
            d -= dir * glm::dot(d, dir);
            const double l = glm::length(d);
            return l > 1e-12 ? d / l : glm::dvec3(0.0);
        };
        const glm::dvec3 ua = into_face(FA), ub = into_face(FB);
        if (glm::length(ua) < 0.5 || glm::length(ub) < 0.5)
            return fail(OpStatus::Unsupported, "degenerate face direction");
        // Convex check: the outward bisector must leave the solid.
        if (glm::dot(na, ub) > -1e-9 || glm::dot(nb, ua) > -1e-9)
            return fail(OpStatus::Unsupported, "concave edge");

        // Cross-section triangle: setback point on each face + a point pushed
        // past the corner so the prism fully covers the edge material.
        const double d = op.distance;
        const glm::dvec3 out_pt = 0.75 * d * glm::normalize(na + nb);
        const PlaneFrame f = [&] {
            PlaneFrame fr;
            fr.origin = A0;
            fr.z = dir;
            fr.x = ua;
            fr.y = glm::cross(fr.z, fr.x);
            return fr;
        }();
        auto to2 = [&](const glm::dvec3& w) { return f.to_plane(mid + w); };
        Profile tri;
        tri.loops.push_back({to2(d * ua), to2(d * ub), to2(out_pt)});
        if (!normalize(&tri)) return fail(OpStatus::Unsupported, "degenerate wedge");

        manifold::Manifold prism = manifold::Manifold::Extrude(
            profile_polygons(tri), tmax - tmin);
        if (prism.Status() != manifold::Manifold::Error::NoError || prism.IsEmpty())
            return fail(OpStatus::EvaluatorFailure, "wedge construction failed");
        // Register on the fresh construction; the chamfer face inherits the
        // chamfered faces' material.
        prism = register_tool(std::move(prism),
                              in.tri_material[FA.tris.empty() ? 0 : FA.tris[0]], &prov);
        wedges.push_back({FA.solid, prism.Transform(frame_transform(f))});
    }
    if (wedges.empty()) return fail(OpStatus::InvalidTargets);

    // Union the wedges per body, then subtract in one pass per body.
    std::unordered_map<uint32_t, std::vector<manifold::Manifold>> per_body;
    for (Wedge& w : wedges) per_body[w.solid].push_back(std::move(w.prism));
    timing.prepare_ms = ms_since(t_prep);

    const Clock::time_point t_eval = Clock::now();
    std::vector<uint8_t> affected(in.solid_count, 0);
    std::vector<OutBody> out;
    for (auto& [solid, prisms] : per_body) {
        affected[solid] = 1;
        manifold::Manifold cutter =
            prisms.size() == 1
                ? std::move(prisms.front())
                : manifold::Manifold::BatchBoolean(prisms, manifold::OpType::Add);
        manifold::Manifold body = solid_to_manifold(in, solid, &prov);
        if (body.Status() != manifold::Manifold::Error::NoError)
            return fail(OpStatus::EvaluatorFailure, "body is not a closed solid");
        manifold::Manifold res = body.Boolean(cutter, manifold::OpType::Subtract);
        if (res.Status() != manifold::Manifold::Error::NoError || res.IsEmpty())
            return fail(OpStatus::EvaluatorFailure, "chamfer cut failed");
        out.push_back({std::move(res), solid});
    }
    timing.evaluate_ms = ms_since(t_eval);
    return finish(in, affected, std::move(out), prov, {}, timing, t_total);
}

OperationResult op_split(const EditMesh& in, const SplitBodies& op) {
    const Clock::time_point t_total = Clock::now();
    OpTiming timing;
    const Clock::time_point t_prep = Clock::now();
    if (!bodies_exist(in, op.bodies)) return fail(OpStatus::InvalidTargets);
    if (!finite3(op.plane.origin) || !finite3(op.plane.z))
        return fail(OpStatus::InvalidParams);

    Provenance prov;
    std::vector<uint8_t> affected(in.solid_count, 0);
    std::vector<OutBody> out;
    std::vector<uint32_t> new_bodies;
    uint32_t next_id = in.solid_count;
    const glm::dvec3 n = glm::normalize(op.plane.z);
    const double offset = glm::dot(n, op.plane.origin);
    timing.prepare_ms = ms_since(t_prep);

    const Clock::time_point t_eval = Clock::now();
    bool any_split = false;
    for (uint32_t s : op.bodies) {
        manifold::Manifold m = solid_to_manifold(in, s, &prov);
        if (m.Status() != manifold::Manifold::Error::NoError)
            return fail(OpStatus::EvaluatorFailure, "body is not a closed solid");
        auto [above, below] = m.SplitByPlane({n.x, n.y, n.z}, offset);
        if (above.IsEmpty() || below.IsEmpty()) continue; // plane missed this body
        affected[s] = 1;
        any_split = true;
        out.push_back({std::move(above), s});
        out.push_back({std::move(below), next_id});
        new_bodies.push_back(next_id);
        ++next_id;
    }
    if (!any_split) return fail(OpStatus::Unsupported, "plane does not cross any body");
    timing.evaluate_ms = ms_since(t_eval);
    return finish(in, affected, std::move(out), prov, std::move(new_bodies), timing,
                  t_total);
}

OperationResult op_mirror(const EditMesh& in, const MirrorBodies& op) {
    const Clock::time_point t_total = Clock::now();
    if (!bodies_exist(in, op.bodies)) return fail(OpStatus::InvalidTargets);
    if (!finite3(op.plane.origin) || !finite3(op.plane.z) ||
        glm::length(op.plane.z) < 1e-12)
        return fail(OpStatus::InvalidParams);

    const glm::dvec3 n = glm::normalize(op.plane.z);
    const glm::dmat3 R = glm::dmat3(1.0) - 2.0 * glm::outerProduct(n, n);
    const glm::dvec3 o = op.plane.origin;

    OperationResult res;
    res.mesh = in;
    EditMesh& em = res.mesh;
    std::vector<uint32_t> seeds =
        em.tri_face.size() == em.tris.size() ? em.tri_face : std::vector<uint32_t>{};

    size_t first_tri = 0;
    std::vector<uint8_t> take(in.solid_count, 0);
    for (uint32_t s : op.bodies) take[s] = 1;
    if (op.keep_original) {
        const uint32_t first_new = em.solid_count;
        first_tri = em.tris.size();
        duplicate_with_seeds(em, op.bodies, seeds.empty() ? nullptr : &seeds);
        for (uint32_t s = first_new; s < em.solid_count; ++s)
            res.new_bodies.push_back(s);
        take.assign(em.solid_count, 0);
        for (uint32_t s = first_new; s < em.solid_count; ++s) take[s] = 1;
    }

    // Reflect + flip winding of the mirrored bodies.
    std::vector<uint8_t> moved(em.pos.size(), 0);
    for (size_t t = op.keep_original ? first_tri : 0; t < em.tris.size(); ++t) {
        if (!take[em.tri_solid[t]]) continue;
        glm::uvec3& tr = em.tris[t];
        for (int k = 0; k < 3; ++k)
            if (!moved[tr[k]]) {
                const glm::dvec3 p(em.pos[tr[k]]);
                em.pos[tr[k]] = glm::vec3(o + R * (p - o));
                moved[tr[k]] = 1;
            }
        std::swap(tr.y, tr.z);
    }
    em.rebuild_topology(30.0f, seeds.empty() ? nullptr : &seeds, nullptr);
    res.status = OpStatus::Ok;
    res.timing.total_ms = ms_since(t_total);
    return res;
}

OperationResult op_linear_pattern(const EditMesh& in, const LinearPattern& op) {
    const Clock::time_point t_total = Clock::now();
    if (!bodies_exist(in, op.bodies)) return fail(OpStatus::InvalidTargets);
    if (op.count < 2 || op.count > 1000 || !finite3(op.step) ||
        glm::length(op.step) < 1e-12)
        return fail(OpStatus::InvalidParams);

    OperationResult res;
    res.mesh = in;
    EditMesh& em = res.mesh;
    std::vector<uint32_t> seeds =
        em.tri_face.size() == em.tris.size() ? em.tri_face : std::vector<uint32_t>{};

    for (uint32_t i = 1; i < op.count; ++i) {
        const uint32_t first_new = em.solid_count;
        const size_t v0 = duplicate_with_seeds(em, op.bodies,
                                               seeds.empty() ? nullptr : &seeds);
        const glm::vec3 d = glm::vec3(op.step * (double)i);
        for (size_t v = v0; v < em.pos.size(); ++v) em.pos[v] += d;
        for (uint32_t s = first_new; s < em.solid_count; ++s)
            res.new_bodies.push_back(s);
    }
    em.rebuild_topology(30.0f, seeds.empty() ? nullptr : &seeds, nullptr);
    res.status = OpStatus::Ok;
    res.timing.total_ms = ms_since(t_total);
    return res;
}

OperationResult op_circular_pattern(const EditMesh& in, const CircularPattern& op) {
    const Clock::time_point t_total = Clock::now();
    if (!bodies_exist(in, op.bodies)) return fail(OpStatus::InvalidTargets);
    if (op.count < 2 || op.count > 1000 || !finite(op.step_deg) ||
        op.step_deg == 0.0 || !finite3(op.axis_origin) || !finite3(op.axis_dir) ||
        glm::length(op.axis_dir) < 1e-12)
        return fail(OpStatus::InvalidParams);

    OperationResult res;
    res.mesh = in;
    EditMesh& em = res.mesh;
    std::vector<uint32_t> seeds =
        em.tri_face.size() == em.tris.size() ? em.tri_face : std::vector<uint32_t>{};

    const glm::dvec3 axis = glm::normalize(op.axis_dir);
    for (uint32_t i = 1; i < op.count; ++i) {
        const uint32_t first_new = em.solid_count;
        const size_t v0 = duplicate_with_seeds(em, op.bodies,
                                               seeds.empty() ? nullptr : &seeds);
        const double ang = glm::radians(op.step_deg * (double)i);
        const glm::dmat3 R = glm::dmat3(glm::rotate(glm::dmat4(1.0), ang, axis));
        for (size_t v = v0; v < em.pos.size(); ++v)
            em.pos[v] = glm::vec3(op.axis_origin +
                                  R * (glm::dvec3(em.pos[v]) - op.axis_origin));
        for (uint32_t s = first_new; s < em.solid_count; ++s)
            res.new_bodies.push_back(s);
    }
    em.rebuild_topology(30.0f, seeds.empty() ? nullptr : &seeds, nullptr);
    res.status = OpStatus::Ok;
    res.timing.total_ms = ms_since(t_total);
    return res;
}

} // namespace

const char* status_label(OpStatus s) {
    switch (s) {
        case OpStatus::Ok: return "OK";
        case OpStatus::InvalidTargets: return "TARGET NOT FOUND";
        case OpStatus::InvalidParams: return "INVALID VALUE";
        case OpStatus::OpenProfile: return "PROFILE IS OPEN";
        case OpStatus::SelfIntersecting: return "PROFILE SELF-INTERSECTS";
        case OpStatus::NotPlanar: return "SELECT A PLANAR FACE";
        case OpStatus::Unsupported: return "UNSUPPORTED TOPOLOGY";
        case OpStatus::EvaluatorFailure: return "BODY IS NOT A CLOSED SOLID";
        case OpStatus::NonManifoldResult:
            return "RESULT WOULD BE NON-MANIFOLD — NOT COMMITTED";
        case OpStatus::EmptyResult: return "RESULT WOULD BE EMPTY — NOT COMMITTED";
        case OpStatus::Cancelled: return "CANCELLED";
        case OpStatus::NoEffect: return "IT WOULD CHANGE NOTHING";
    }
    return "UNKNOWN";
}

OperationResult evaluate(const EditMesh& in, const GeometryOp& op) {
    // A standalone extrude is how a document starts from nothing; everything
    // else needs existing geometry.
    const bool standalone_add =
        std::holds_alternative<ExtrudeProfile>(op) &&
        std::get<ExtrudeProfile>(op).mode == BoolMode::Add &&
        std::get<ExtrudeProfile>(op).targets.empty();
    if (in.tris.empty() && !standalone_add)
        return fail(OpStatus::InvalidTargets, "empty document");
    return std::visit(
        [&](const auto& o) -> OperationResult {
            using T = std::decay_t<decltype(o)>;
            if constexpr (std::is_same_v<T, TransformBodies>) return op_transform(in, o);
            else if constexpr (std::is_same_v<T, DeleteBodies>) return op_delete(in, o);
            else if constexpr (std::is_same_v<T, ExtrudeProfile>) return op_extrude(in, o);
            else if constexpr (std::is_same_v<T, OffsetFace>) return op_offset_face(in, o);
            else if constexpr (std::is_same_v<T, Hole>) return op_hole(in, o);
            else if constexpr (std::is_same_v<T, Pocket>) return op_pocket(in, o);
            else if constexpr (std::is_same_v<T, ChamferEdges>) return op_chamfer(in, o);
            else if constexpr (std::is_same_v<T, BooleanBodies>) return op_boolean(in, o);
            else if constexpr (std::is_same_v<T, SplitBodies>) return op_split(in, o);
            else if constexpr (std::is_same_v<T, MirrorBodies>) return op_mirror(in, o);
            else if constexpr (std::is_same_v<T, LinearPattern>)
                return op_linear_pattern(in, o);
            else return op_circular_pattern(in, o);
        },
        op);
}

} // namespace photon::geom
