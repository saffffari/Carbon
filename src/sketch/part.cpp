#include "part.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace photon::sketch {

namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

const FeatureState* state_of(const std::vector<FeatureState>& states, uint32_t feature) {
    for (const FeatureState& s : states)
        if (s.feature == feature) return &s;
    return nullptr;
}

std::string feature_tag(const Feature& f) {
    std::string tag = "F" + std::to_string(f.id);
    if (!f.name.empty()) tag += " " + f.name;
    return tag;
}

// The swept side of one sketch line: origin at the line's start on the
// feature's sketch plane, x along the line, z the side normal.
bool side_frame(const Feature& parent, const FeatureState& ps, uint32_t entity_id, bool flip,
                geom::PlaneFrame* out, double* length = nullptr) {
    const Entity* e = parent.sketch.entity(entity_id);
    if (!e || e->kind != EntityKind::Line || e->construction) return false;
    const glm::dvec3 a = ps.frame.to_world(parent.sketch.at(e->a));
    const glm::dvec3 b = ps.frame.to_world(parent.sketch.at(e->b));
    const double len = glm::length(b - a);
    if (!(len > 1e-12)) return false;
    geom::PlaneFrame f;
    f.origin = a;
    f.x = (b - a) / len;
    f.z = glm::cross(f.x, ps.frame.z);
    if (flip) f.z = -f.z;
    f.y = glm::cross(f.z, f.x);
    *out = f;
    if (length) *length = len;
    return true;
}

} // namespace

const char* mode_word(FeatureMode mode) {
    switch (mode) {
        case FeatureMode::NewBody: return "NEW BODY";
        case FeatureMode::Add: return "ADD";
        case FeatureMode::Cut: return "CUT";
        case FeatureMode::Intersect: return "INTERSECT";
    }
    return "?";
}

const Feature* Part::feature(uint32_t id) const {
    for (const Feature& f : features)
        if (f.id == id) return &f;
    return nullptr;
}

Feature* Part::feature(uint32_t id) {
    for (Feature& f : features)
        if (f.id == id) return &f;
    return nullptr;
}

uint32_t Part::add(Feature f) {
    f.id = next_feature++;
    features.push_back(std::move(f));
    return features.back().id;
}

bool Part::remove(uint32_t id, std::string* error) {
    const auto it = std::find_if(features.begin(), features.end(),
                                 [&](const Feature& f) { return f.id == id; });
    if (it == features.end()) {
        if (error) *error = "NO SUCH FEATURE";
        return false;
    }
    for (const Feature& f : features) {
        if (f.id == id) continue;
        const bool on_it = (f.plane.kind == PlaneKind::FeatureCap ||
                            f.plane.kind == PlaneKind::FeatureSide) &&
                           f.plane.feature == id;
        bool targets_it = false;
        for (const BodyRef& b : f.targets) targets_it |= b.feature == id;
        if (on_it || targets_it) {
            if (error) *error = "F" + std::to_string(f.id) + " DEPENDS ON IT";
            return false;
        }
    }
    features.erase(it);
    return true;
}

geom::PlaneFrame origin_plane(int axis) {
    geom::PlaneFrame f;
    if (axis == 1) { // XZ, seen from the front
        f.y = {0.0, 0.0, 1.0};
        f.z = {0.0, -1.0, 0.0};
    } else if (axis == 2) { // YZ, seen from the right
        f.x = {0.0, 1.0, 0.0};
        f.y = {0.0, 0.0, 1.0};
        f.z = {1.0, 0.0, 0.0};
    }
    return f;
}

bool resolve_plane(const Part& part, const PlaneRef& ref,
                   const std::vector<FeatureState>& states, geom::PlaneFrame* out,
                   std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (!std::isfinite(ref.offset)) return fail("PLANE OFFSET MUST BE FINITE");
    geom::PlaneFrame f;
    switch (ref.kind) {
        case PlaneKind::Origin:
            if (ref.axis < 0 || ref.axis > 2) return fail("UNKNOWN ORIGIN PLANE");
            f = origin_plane(ref.axis);
            if (ref.flip) {
                f.z = -f.z;
                f.y = glm::cross(f.z, f.x);
            }
            break;
        case PlaneKind::FeatureCap: {
            const Feature* parent = part.feature(ref.feature);
            const FeatureState* ps = state_of(states, ref.feature);
            if (!parent || !ps) return fail("ITS PLANE'S FEATURE IS MISSING");
            f = ps->frame;
            if (ref.end) f.origin += ps->frame.z * ps->distance;
            if (ref.flip) {
                f.z = -f.z;
                f.y = glm::cross(f.z, f.x);
            }
            break;
        }
        case PlaneKind::FeatureSide: {
            const Feature* parent = part.feature(ref.feature);
            const FeatureState* ps = state_of(states, ref.feature);
            if (!parent || !ps) return fail("ITS PLANE'S FEATURE IS MISSING");
            if (!side_frame(*parent, *ps, ref.entity, ref.flip, &f))
                return fail("ITS PLANE'S SKETCH LINE IS MISSING");
            break;
        }
        case PlaneKind::Fixed: {
            f = ref.fixed;
            const double lz = glm::length(f.z), lx = glm::length(f.x);
            if (!(lz > 1e-12) || !(lx > 1e-12)) return fail("FIXED PLANE IS DEGENERATE");
            f.z /= lz;
            f.x = glm::normalize(f.x - f.z * glm::dot(f.x, f.z));
            f.y = glm::cross(f.z, f.x);
            break;
        }
    }
    f.origin += f.z * ref.offset;
    for (int k = 0; k < 3; ++k)
        if (!std::isfinite(f.origin[k]) || !std::isfinite(f.x[k]) || !std::isfinite(f.z[k]))
            return fail("PLANE IS NOT FINITE");
    *out = f;
    return true;
}

ReplayResult replay(const EditMesh& seed, const Part& part) {
    const Clock::time_point t_total = Clock::now();
    ReplayResult res;
    res.mesh = seed;

    auto refuse = [&](const Feature& f, geom::OpStatus status, const std::string& why) {
        res.ok = false;
        res.failed_feature = f.id;
        res.status = status;
        res.message = feature_tag(f) + ": " + why;
        res.mesh = EditMesh{}; // never hand back a partial revision
        res.total_ms = ms_since(t_total);
        return res;
    };

    for (const Feature& f : part.features) {
        const Clock::time_point t_feature = Clock::now();
        FeatureState st;
        st.feature = f.id;

        std::string why;
        if (!resolve_plane(part, f.plane, res.states, &st.frame, &why))
            return refuse(f, geom::OpStatus::InvalidTargets, why);

        // The stored sketch must already satisfy its relations.
        const SolveReport solved = f.sketch.analyze();
        if (!solved.ok)
            return refuse(f, geom::OpStatus::InvalidParams, "SKETCH IS NOT SOLVED");

        int open_paths = 0;
        geom::Profile profile = f.sketch.profile(&open_paths);
        for (const auto& loop : f.fixed_loops) profile.loops.push_back(loop);
        if (profile.empty())
            return refuse(f, geom::OpStatus::OpenProfile,
                          open_paths ? "PROFILE IS OPEN" : "SKETCH HAS NO CLOSED PROFILE");

        // Targets: bodies named by the feature that made them.
        std::vector<uint32_t> targets;
        for (const BodyRef& b : f.targets) {
            uint32_t solid = kNone;
            if (b.feature == 0) solid = b.seed_solid;
            else if (const FeatureState* made = state_of(res.states, b.feature))
                solid = made->created;
            if (solid == kNone || solid >= res.mesh.solid_count ||
                res.mesh.solid_verts(solid).empty())
                return refuse(f, geom::OpStatus::InvalidTargets, "ITS TARGET BODY IS MISSING");
            if (std::find(targets.begin(), targets.end(), solid) == targets.end())
                targets.push_back(solid);
        }
        if (f.mode == FeatureMode::NewBody) targets.clear();
        else if (targets.empty())
            return refuse(f, geom::OpStatus::InvalidTargets, "NO TARGET BODY");
        if (f.mode == FeatureMode::Add) targets.resize(1);

        st.distance = f.distance;
        geom::PlaneFrame tool_frame = st.frame;
        if (f.through && (f.mode == FeatureMode::Cut || f.mode == FeatureMode::Intersect)) {
            // Through: the tool spans the targets along the normal, both ways.
            double lo = 1e300, hi = -1e300;
            for (uint32_t solid : targets)
                for (uint32_t v : res.mesh.solid_verts(solid)) {
                    const double t =
                        glm::dot(glm::dvec3(res.mesh.pos[v]) - st.frame.origin, st.frame.z);
                    lo = std::min(lo, t);
                    hi = std::max(hi, t);
                }
            if (!(hi > lo))
                return refuse(f, geom::OpStatus::InvalidTargets, "ITS TARGET BODY HAS NO DEPTH");
            const double margin = std::max(0.1, 1e-3 * (hi - lo));
            tool_frame.origin += st.frame.z * (lo - margin);
            st.distance = (hi - lo) + 2.0 * margin;
        }
        if (!std::isfinite(st.distance) || st.distance == 0.0)
            return refuse(f, geom::OpStatus::InvalidParams, "DEPTH MUST BE NON-ZERO");

        // A cut that misses is not a feature: measure what it removes.
        auto volume_of = [&](const EditMesh& em) {
            double v6 = 0.0;
            for (uint32_t t = 0; t < (uint32_t)em.tris.size(); ++t) {
                if (std::find(targets.begin(), targets.end(), em.tri_solid[t]) == targets.end())
                    continue;
                const glm::uvec3& tr = em.tris[t];
                v6 += glm::dot(glm::dvec3(em.pos[tr.x]),
                               glm::cross(glm::dvec3(em.pos[tr.y]), glm::dvec3(em.pos[tr.z])));
            }
            return v6 / 6.0;
        };
        const double volume_before = f.mode == FeatureMode::Cut ? volume_of(res.mesh) : 0.0;

        geom::ExtrudeProfile op;
        op.profile = std::move(profile);
        op.frame = tool_frame;
        op.distance = st.distance;
        op.mode = f.mode == FeatureMode::Cut ? geom::BoolMode::Cut
                  : f.mode == FeatureMode::Intersect ? geom::BoolMode::Intersect
                                                     : geom::BoolMode::Add;
        op.targets = targets;
        geom::OperationResult r = geom::evaluate(res.mesh, op);
        if (!r.ok()) return refuse(f, r.status, geom::status_label(r.status));
        if (f.mode == FeatureMode::Cut) {
            const double removed = volume_before - volume_of(r.mesh);
            if (!(removed > 1e-9 * std::max(1.0, std::fabs(volume_before))))
                return refuse(f, geom::OpStatus::NoEffect, "THE CUT REMOVES NOTHING");
        }

        res.mesh = std::move(r.mesh);
        if (f.mode == FeatureMode::NewBody) {
            if (r.new_bodies.empty())
                return refuse(f, geom::OpStatus::EvaluatorFailure, "NO BODY WAS CREATED");
            st.created = r.new_bodies.front();
            st.bodies = {st.created};
            if (f.material >= 0 && f.material < 256)
                res.mesh.set_material_solids({st.created}, (uint8_t)f.material);
        } else {
            st.bodies = targets;
        }
        st.ms = ms_since(t_feature);
        res.states.push_back(std::move(st));
    }
    res.ok = true;
    res.total_ms = ms_since(t_total);
    return res;
}

bool part_mesh(const Part& part, uint32_t feature, EditMesh* out, std::string* error) {
    static const EditMesh empty;
    ReplayResult r = replay(empty, part);
    if (!r.ok) {
        if (error) *error = r.message;
        return false;
    }
    if (feature == 0) {
        *out = std::move(r.mesh);
        return true;
    }
    uint32_t keep = kNone;
    for (const FeatureState& st : r.states)
        if (st.feature == feature) keep = st.created;
    if (keep == kNone) {
        if (error) *error = "F" + std::to_string(feature) + " creates no body";
        return false;
    }
    std::vector<uint32_t> drop;
    for (uint32_t s = 0; s < r.mesh.solid_count; ++s)
        if (s != keep) drop.push_back(s);
    r.mesh.delete_solids(drop);
    for (uint32_t& s : r.mesh.tri_solid) s = 0;
    r.mesh.solid_count = 1;
    const std::vector<uint32_t> face_seeds = r.mesh.tri_face;
    r.mesh.rebuild_topology(30.0f,
                            face_seeds.size() == r.mesh.tris.size() ? &face_seeds : nullptr);
    if (r.mesh.empty()) {
        if (error) *error = "F" + std::to_string(feature) + " left no geometry";
        return false;
    }
    *out = std::move(r.mesh);
    return true;
}

uint32_t body_feature(const std::vector<FeatureState>& states, uint32_t solid) {
    for (const FeatureState& s : states)
        if (s.created == solid) return s.feature;
    return 0;
}

PlaneRef match_face(const Part& part, const std::vector<FeatureState>& states,
                    const glm::dvec3& center, const glm::dvec3& normal, uint32_t solid,
                    double tolerance) {
    const double len = glm::length(normal);
    const glm::dvec3 n = len > 1e-12 ? normal / len : glm::dvec3(0.0, 0.0, 1.0);
    const double tol = std::max(tolerance, 1e-9);
    constexpr double kAligned = 1.0 - 1e-9;

    for (auto it = states.rbegin(); it != states.rend(); ++it) {
        const FeatureState& st = *it;
        if (std::find(st.bodies.begin(), st.bodies.end(), solid) == st.bodies.end()) continue;
        const Feature* f = part.feature(st.feature);
        if (!f) continue;

        // Caps: the sketch plane and the far end of the extrusion.
        const double along = glm::dot(n, st.frame.z);
        if (std::fabs(along) >= kAligned) {
            glm::dvec2 lo, hi;
            f->sketch.bounds(&lo, &hi);
            for (const auto& loop : f->fixed_loops)
                for (const glm::dvec2& p : loop) {
                    lo = glm::min(lo, p);
                    hi = glm::max(hi, p);
                }
            const glm::dvec2 c = st.frame.to_plane(center);
            const bool inside = c.x >= lo.x - tol && c.x <= hi.x + tol && c.y >= lo.y - tol &&
                                c.y <= hi.y + tol;
            for (bool end : {true, false}) {
                // Only a new body has a face on its own sketch plane; an add,
                // a cut or an intersection starts on a face that belongs to
                // an earlier feature, and that one is the honest name for it.
                if (!end && f->mode != FeatureMode::NewBody) continue;
                if (end && f->through) continue; // a through cut has no floor
                const glm::dvec3 origin = st.frame.origin + st.frame.z * (end ? st.distance : 0.0);
                if (inside && std::fabs(glm::dot(center - origin, st.frame.z)) <= tol) {
                    PlaneRef ref;
                    ref.kind = PlaneKind::FeatureCap;
                    ref.feature = f->id;
                    ref.end = end;
                    ref.flip = along < 0.0;
                    return ref;
                }
            }
        }
        // Sides: one per non-construction sketch line.
        for (const Entity& e : f->sketch.entities) {
            geom::PlaneFrame side;
            double length = 0.0;
            if (!side_frame(*f, st, e.id, false, &side, &length)) continue;
            const double facing = glm::dot(n, side.z);
            if (std::fabs(facing) < kAligned) continue;
            const glm::dvec3 d = center - side.origin;
            if (std::fabs(glm::dot(d, side.z)) > tol) continue;
            const double t = glm::dot(d, side.x);
            const double h = glm::dot(d, st.frame.z);
            if (t < -tol || t > length + tol) continue;
            if (h < std::min(0.0, st.distance) - tol || h > std::max(0.0, st.distance) + tol)
                continue;
            PlaneRef ref;
            ref.kind = PlaneKind::FeatureSide;
            ref.feature = f->id;
            ref.entity = e.id;
            ref.flip = facing < 0.0;
            return ref;
        }
    }
    PlaneRef ref;
    ref.kind = PlaneKind::Fixed;
    ref.fixed = geom::PlaneFrame::from_normal(center, n);
    return ref;
}

std::string plane_label(const Part& part, const PlaneRef& ref, double unit_scale) {
    std::string out;
    switch (ref.kind) {
        case PlaneKind::Origin:
            out = ref.axis == 0 ? "XY" : ref.axis == 1 ? "XZ" : "YZ";
            break;
        case PlaneKind::FeatureCap:
            out = "F" + std::to_string(ref.feature) + (ref.end ? " END" : " START");
            break;
        case PlaneKind::FeatureSide: {
            out = "F" + std::to_string(ref.feature) + " SIDE";
            if (const Feature* f = part.feature(ref.feature))
                out += " " + ref_label(f->sketch, Ref::entity(ref.entity));
            break;
        }
        case PlaneKind::Fixed:
            out = "FIXED";
            break;
    }
    if (std::fabs(ref.offset) > 1e-9) {
        char buf[48];
        std::snprintf(buf, sizeof buf, " %+.2f", ref.offset / unit_scale);
        out += buf;
    }
    return out;
}

} // namespace photon::sketch
