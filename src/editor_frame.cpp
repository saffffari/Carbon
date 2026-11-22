// Aluframe editor commands (ALUFRAME.md): W places/re-lengths parametric
// rails, J seats angle brackets on open butt joints, N mounts an imported
// part's hole onto a T-slot. Records in alu_ are the source of truth; the
// solids they materialize are derived caches (alu_solids_ maps record ->
// solid). Everything mutating geometry goes through commit_geom_op /
// commit_edit — one undo entry per user action, records snapshot in lockstep.
#include "app.hpp"
#include "alu/bom.hpp"
#include "alu/rail.hpp"
#include "alu/section.hpp"
#include "alu/part_mesh.hpp"
#include "mesh_loader.hpp"
#include "primitives.hpp"
#include "rich_loader.hpp"
#include "step_cache.hpp"
#include "step_loader.hpp"
#include "theme.hpp"

#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <chrono>
#include <map>

namespace photon {

namespace {

constexpr uint32_t kNone32 = 0xffffffffu;

bool project_px(const glm::mat4& vp, const glm::vec2& viewport, const glm::vec3& p,
                glm::vec2* out) {
    glm::vec4 c = vp * glm::vec4(p, 1.0f);
    if (c.w <= 1e-6f) return false;
    glm::vec3 ndc = glm::vec3(c) / c.w;
    out->x = (ndc.x * 0.5f + 0.5f) * viewport.x;
    out->y = (0.5f - ndc.y * 0.5f) * viewport.y;
    return true;
}

// Closest parameters between a ray (ro+t*rd) and a segment (a..b). Returns
// the squared distance; s_out in [0, |b-a|].
double ray_segment(const glm::dvec3& ro, const glm::dvec3& rd, const glm::dvec3& a,
                   const glm::dvec3& b, double* s_out) {
    const glm::dvec3 u = b - a;
    const double len = glm::length(u);
    if (len < 1e-12) {
        *s_out = 0.0;
        return glm::dot(a - ro, a - ro);
    }
    const glm::dvec3 un = u / len;
    const double b_dot = glm::dot(rd, un);
    const glm::dvec3 w = a - ro;
    const double denom = 1.0 - b_dot * b_dot;
    double s;
    if (std::fabs(denom) < 1e-12) {
        s = 0.0; // parallel: clamp to the start
    } else {
        // Closest approach of ray ro+rd*t and line a+un*s with unit rd, un:
        // s = (b*d - e) / (1 - b^2), b = rd.un, d = rd.w, e = un.w.
        const double tr = (glm::dot(w, rd) * b_dot - glm::dot(w, un)) / denom;
        s = std::clamp(tr, 0.0, len);
    }
    const double t = std::max(0.0, glm::dot(w + un * s, rd));
    const glm::dvec3 pl = a + un * s;
    const glm::dvec3 pr = glm::dvec3(ro) + rd * t;
    *s_out = s;
    return glm::dot(pl - pr, pl - pr);
}

// Minimal rotation carrying unit vector `from` onto unit vector `to`.
glm::dmat3 rotation_between(const glm::dvec3& from, const glm::dvec3& to) {
    const double c = glm::dot(from, to);
    if (c > 1.0 - 1e-12) return glm::dmat3(1.0);
    if (c < -1.0 + 1e-12) { // opposite: rotate pi about any perpendicular
        glm::dvec3 p = std::fabs(from.x) < 0.9 ? glm::dvec3(1, 0, 0)
                                               : glm::dvec3(0, 1, 0);
        p = glm::normalize(p - from * glm::dot(p, from));
        return glm::dmat3(glm::rotate(glm::dmat4(1.0), 3.14159265358979323846, p));
    }
    const glm::dvec3 axis = glm::normalize(glm::cross(from, to));
    return glm::dmat3(glm::rotate(glm::dmat4(1.0), std::acos(std::clamp(c, -1.0, 1.0)),
                                  axis));
}

// One T-slot line of one rail, in world space.
struct WorldSlot {
    uint32_t rail = 0;
    int face = 0, slot = 0;
    glm::dvec3 a{0.0}, b{0.0};   // surface centerline segment
    glm::dvec3 outward{0.0};     // unit face normal
    glm::dvec3 axis{0.0};        // unit rail axis
};

void world_slots(const alu::AluDoc& doc, const alu::AluCatalog& cat,
                 std::vector<WorldSlot>* out) {
    out->clear();
    for (const alu::AluRail& r : doc.rails) {
        const alu::AluProfileSpec* spec = cat.profile(r.profile);
        if (!spec) continue;
        const geom::PlaneFrame f = r.place.plane();
        for (const alu::SlotLine& sl : alu::slot_lines(*spec)) {
            WorldSlot w;
            w.rail = r.id;
            w.face = sl.face;
            w.slot = sl.index;
            const glm::dvec3 surf =
                f.origin + f.x * sl.surface.x + f.y * sl.surface.y;
            w.a = surf;
            w.b = surf + glm::dvec3(r.place.axis) * r.length_mm;
            w.outward = glm::normalize(f.x * sl.outward.x + f.y * sl.outward.y);
            w.axis = glm::normalize(glm::dvec3(r.place.axis));
            out->push_back(w);
        }
    }
}

} // namespace

bool App::is_frame_cmd(Cmd c) {
    return c == Cmd::FrRail || c == Cmd::FrBracket || c == Cmd::FrMount ||
           c == Cmd::FrConnect || c == Cmd::FrGap;
}

const alu::AluCatalog* App::alu_catalog() {
    if (alu_cat_state_ == 0) {
        std::string err;
        if (alu::AluCatalog::load(alu::default_catalog_path(), &alu_cat_, &err)) {
            alu_cat_state_ = 1;
        } else {
            alu_cat_state_ = -1;
            std::fprintf(stderr, "[carbon] aluframe catalog: %s\n", err.c_str());
        }
    }
    return alu_cat_state_ == 1 ? &alu_cat_ : nullptr;
}

void App::solid_verts(uint32_t solid, std::vector<uint32_t>* out) const {
    out->clear();
    std::vector<uint8_t> seen(emesh_.pos.size(), 0);
    for (uint32_t t = 0; t < (uint32_t)emesh_.tris.size(); ++t) {
        if (emesh_.tri_solid[t] != solid) continue;
        const glm::uvec3& tr = emesh_.tris[t];
        for (uint32_t v : {tr.x, tr.y, tr.z})
            if (v < seen.size() && !seen[v]) {
                seen[v] = 1;
                out->push_back(v);
            }
    }
}

uint32_t App::alu_of_solid(uint32_t solid) const {
    for (const auto& [aid, sid] : alu_solids_)
        if (sid == solid) return aid;
    return 0;
}

void App::alu_bind(uint32_t alu_id) {
    for (uint32_t s : sel_) alu_solids_.push_back({alu_id, s});
}

void App::alu_clear() {
    alu_ = alu::AluDoc{};
    alu_solids_.clear();
    alu_undo_.clear();
    alu_redo_.clear();
    mount_pending_ = alu::AluMount{};
    mount_solid_ = kNone32;
}

void App::alu_register_import(uint32_t first_solid, const std::string& path) {
    if (alu_.empty()) return;
    alu::AluPart p;
    p.id = alu_.take_id();
    p.name = std::filesystem::path(path).stem().string();
    p.group = "IMPORTED PARTS";
    p.source = std::filesystem::absolute(path).string();
    p.geometry = p.source;
    for (uint32_t s = first_solid; s < emesh_.solid_count; ++s)
        alu_solids_.push_back({p.id, s});
    alu_.parts.push_back(std::move(p));
}

void App::alu_on_delete(const std::vector<uint32_t>& solids) {
    if (alu_.empty()) return;
    std::vector<uint32_t> gone; // alu ids losing their geometry
    for (uint32_t s : solids) {
        const uint32_t aid = alu_of_solid(s);
        if (aid) gone.push_back(aid);
    }
    if (gone.empty()) return;
    auto is_gone = [&](uint32_t id) {
        return std::find(gone.begin(), gone.end(), id) != gone.end();
    };
    // Rails take their dependent mounts' records along (the solids of those
    // mounts stay — they just become plain bodies again).
    std::erase_if(alu_.mounts, [&](const alu::AluMount& m) {
        return is_gone(m.id) || is_gone(m.rail);
    });
    std::erase_if(alu_.connectors, [&](const alu::AluConnector& c) {
        return is_gone(c.id) || is_gone(c.joint_rail_a) || is_gone(c.joint_rail_b);
    });
    std::erase_if(alu_.rails, [&](const alu::AluRail& r) { return is_gone(r.id); });
    std::erase_if(alu_.parts, [&](const alu::AluPart& p) { return is_gone(p.id); });
    std::erase_if(alu_solids_, [&](const auto& p) {
        return is_gone(p.first) ||
               std::find(solids.begin(), solids.end(), p.second) != solids.end();
    });
}

void App::alu_on_matrix(const std::vector<uint32_t>& solids, const glm::mat4& M) {
    if (alu_.empty()) return;
    // Rigid = columns stay orthonormal (Move/Rotate). Anything else (Scale)
    // breaks the record's parametric meaning.
    const glm::dmat3 R = glm::dmat3(glm::dmat4(M));
    const bool rigid = std::fabs(glm::determinant(R) - 1.0) < 1e-4 &&
                       glm::length(R[0]) > 0.9999 && glm::length(R[0]) < 1.0001 &&
                       glm::length(R[1]) > 0.9999 && glm::length(R[1]) < 1.0001;
    std::vector<uint32_t> broken;
    for (uint32_t s : solids) {
        const uint32_t aid = alu_of_solid(s);
        if (!aid) continue;
        if (auto* r = alu_.rail(aid)) {
            if (!rigid) {
                broken.push_back(s);
                continue;
            }
            r->place.origin = glm::dvec3(glm::dmat4(M) * glm::dvec4(r->place.origin, 1.0));
            r->place.axis = glm::normalize(R * r->place.axis);
            // Roll is ignored for now (sections are 90-deg symmetric).
            // A moved rail invalidates the seats riding on it.
            std::erase_if(alu_.mounts,
                          [&](const alu::AluMount& m) { return m.rail == aid; });
            continue;
        }
        bool was_conn = false;
        for (alu::AluConnector& c : alu_.connectors) {
            if (c.id != aid) continue;
            was_conn = true;
            if (!rigid) {
                broken.push_back(s);
                break;
            }
            c.place.origin = glm::dvec3(glm::dmat4(M) * glm::dvec4(c.place.origin, 1.0));
            c.place.axis = glm::normalize(R * c.place.axis);
            break;
        }
        if (was_conn) continue;
        // Freely moving a mounted part releases its mount (honest: it is no
        // longer seated where the record says).
        for (const alu::AluMount& m : alu_.mounts) {
            if (m.id == aid) {
                std::erase_if(alu_.mounts, [&](const alu::AluMount& m) { return m.id == aid; });
                hint_ = "MOUNT RELEASED (PART MOVED)";
                break;
            }
        }
    }
    if (!broken.empty()) alu_on_delete(broken);
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

void App::start_frame_command(Cmd c) {
    const alu::AluCatalog* cat = alu_catalog();
    if (!cat) {
        hint_ = "FRAME: CATALOG MISSING (data/aluprofile/catalog.json)";
        return;
    }
    numbuf_.clear();
    backup_ = emesh_; // frame commands mutate nothing until their commit

    switch (c) {
        case Cmd::FrRail: {
            // A selected rail re-enters its length instead of starting a new one.
            if (sel_kind_ == EditMode::Object && sel_.size() == 1) {
                const uint32_t aid = alu_of_solid(sel_[0]);
                if (aid && alu_.rail(aid)) {
                    cmd_ = c;
                    cmd_stage_ = 10;
                    char buf[96];
                    std::snprintf(buf, sizeof buf, "RAIL %.1f MM: TYPE NEW LENGTH + ENTER",
                                  alu_.rail(aid)->length_mm);
                    hint_ = buf;
                    return;
                }
            }
            const alu::AluProfileSpec* spec = cat->profile(alu_.active_profile);
            rail_snap_host_ = 0;
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = std::string("RAIL ") + (spec ? spec->name : "?") +
                    ": CLICK START POINT";
            return;
        }
        case Cmd::FrBracket: {
            const auto open = alu_open_joints();
            if (open.empty()) {
                hint_ = alu_.rails.size() < 2 ? "BRACKET: NEEDS TWO TOUCHING RAILS"
                                              : "BRACKET: NO OPEN JOINTS";
                return;
            }
            cmd_ = c;
            cmd_stage_ = 0;
            char buf[96];
            std::snprintf(buf, sizeof buf,
                          "%zu OPEN JOINT%s \xC2\xB7 ENTER PLACES ANGLE BRACKETS",
                          open.size(), open.size() == 1 ? "" : "S");
            hint_ = buf;
            return;
        }
        case Cmd::FrMount: {
            if (alu_.rails.empty()) {
                hint_ = "MOUNT: BUILD A RAIL FIRST (W)";
                return;
            }
            mount_pending_ = alu::AluMount{};
            mount_solid_ = kNone32;
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = "MOUNT: CLICK A HOLE EDGE ON THE PART (EDG MODE PICKS)";
            return;
        }
        case Cmd::FrConnect: {
            const alu::AluPartSpec* part = connector_part(connect_kind_);
            if (!part) {
                hint_ = "CONNECT: NO " + connect_kind_ + " IN THE CATALOG FOR THIS PROFILE LINE";
                return;
            }
            if (alu_.rails.empty()) {
                hint_ = "CONNECT: BUILD A RAIL FIRST (W)";
                return;
            }
            cmd_ = c;
            cmd_stage_ = 0;
            if (part->kind == "angle-set")
                hint_ = "ANGLE: CLICK AN OPEN JOINT \xC2\xB7 ENTER TAKES THE NEWEST \xC2\xB7 ESC DONE";
            else
                hint_ = std::string(part->kind == "cube" ? "CUBE" : part->kind == "foot" ? "FOOT" : "CAP") +
                        ": CLICK A RAIL END \xC2\xB7 ESC DONE";
            return;
        }
        case Cmd::FrGap: {
            const alu::AluRail* ra = sel_kind_ == EditMode::Object && sel_.size() == 2
                                         ? alu_.rail(alu_of_solid(sel_[0])) : nullptr;
            const alu::AluRail* rb = ra ? alu_.rail(alu_of_solid(sel_[1])) : nullptr;
            double gap = 0.0;
            if (!ra || !rb) {
                hint_ = "GAP: SELECT TWO PARALLEL RAILS (SHIFT-CLICK THE SECOND)";
                return;
            }
            if (!alu::rail_gap(*ra, *rb, *cat, &gap, nullptr)) {
                hint_ = "GAP: THE TWO RAILS MUST BE PARALLEL AND SIDE BY SIDE";
                return;
            }
            cmd_ = c;
            cmd_stage_ = 0;
            char buf[128];
            std::snprintf(buf, sizeof buf,
                          "GAP %.1f %s BETWEEN RAILS \xC2\xB7 TYPE NEW GAP + ENTER (MOVES THE SECOND)",
                          gap / unit_scale(), unit_label());
            hint_ = buf;
            return;
        }
        default:
            return;
    }
}

// Fit a circle to the feature-edge loop containing `edge` (all feature edges
// separating the same two logical faces, chained through shared vertices).
// Fills bolt pos/axis/dia; false when the loop is not circular.
static bool fit_hole_circle(const EditMesh& em, uint32_t edge, alu::AluBolt* out,
                            uint32_t* solid_out) {
    if (edge >= em.edges.size()) return false;
    const EditMesh::Edge& e0 = em.edges[edge];
    if (e0.t0 == EditMesh::kNone || e0.t1 == EditMesh::kNone) return false;
    const uint32_t fa = em.tri_face[e0.t0], fb = em.tri_face[e0.t1];
    if (fa == fb) return false;
    auto same_pair = [&](const EditMesh::Edge& e) {
        if (e.t0 == EditMesh::kNone || e.t1 == EditMesh::kNone) return false;
        const uint32_t a = em.tri_face[e.t0], b = em.tri_face[e.t1];
        return (a == fa && b == fb) || (a == fb && b == fa);
    };
    // Gather the vertex loop of that face pair.
    std::vector<uint32_t> loop_edges;
    std::vector<uint8_t> vseen(em.pos.size(), 0);
    std::vector<glm::dvec3> pts;
    for (uint32_t i = 0; i < (uint32_t)em.edges.size(); ++i) {
        if (!em.edges[i].feature || !same_pair(em.edges[i])) continue;
        loop_edges.push_back(i);
        for (uint32_t v : {em.edges[i].v0, em.edges[i].v1})
            if (!vseen[v]) {
                vseen[v] = 1;
                pts.push_back(glm::dvec3(em.pos[v]));
            }
    }
    if (pts.size() < 6) return false; // too coarse to be a hole rim

    glm::dvec3 c(0.0);
    for (const glm::dvec3& p : pts) c += p;
    c /= (double)pts.size();
    // Rim normal: the planar (mounting) face of the pair is the exact answer
    // when it exists; refine/fallback via sign-aligned cross accumulation.
    const uint32_t planar_face =
        (fa < em.faces.size() && em.faces[fa].planar) ? fa
        : (fb < em.faces.size() && em.faces[fb].planar) ? fb
                                                        : EditMesh::kNone;
    glm::dvec3 n = planar_face != EditMesh::kNone
                       ? glm::normalize(glm::dvec3(em.faces[planar_face].normal))
                       : glm::dvec3(0.0, 0.0, 1.0);
    glm::dvec3 acc(0.0);
    for (size_t i = 1; i < pts.size(); ++i) {
        const glm::dvec3 x = glm::cross(pts[i - 1] - c, pts[i] - c);
        acc += glm::dot(x, n) < 0.0 ? -x : x;
    }
    if (planar_face == EditMesh::kNone && glm::length(acc) > 1e-9)
        n = glm::normalize(acc);

    double rsum = 0.0, rmax = 0.0, rmin = 1e300;
    for (const glm::dvec3& p : pts) {
        const glm::dvec3 d = p - c;
        const double r = glm::length(d - n * glm::dot(d, n));
        rsum += r;
        rmax = std::max(rmax, r);
        rmin = std::min(rmin, r);
    }
    const double r = rsum / (double)pts.size();
    if (r < 0.5 || (rmax - rmin) > std::max(0.35, r * 0.16))
        return false; // not circular (or absurdly small)

    // Axis sign: out of the planar (mounting) face of the pair.
    if (planar_face != EditMesh::kNone) {
        const glm::dvec3 fn(em.faces[planar_face].normal);
        if (glm::dot(n, fn) < 0.0) n = -n;
    }
    out->pos = c;
    out->axis = n;
    out->dia_mm = 2.0 * r;
    out->thread = alu::guess_thread(out->dia_mm);
    *solid_out = em.faces[fa].solid;
    return true;
}

bool App::alu_mount_seat(const alu::AluMount& m, glm::dmat4* out) const {
    const alu::AluRail* r = alu_.rail(m.rail);
    if (!r || m.bolts.empty()) return false;
    const alu::AluProfileSpec* spec = alu_cat_.profile(r->profile);
    if (!spec) return false;
    WorldSlot slot;
    {
        std::vector<WorldSlot> slots;
        world_slots(alu_, alu_cat_, &slots);
        bool found = false;
        for (const WorldSlot& w : slots)
            if (w.rail == m.rail && w.face == m.face && w.slot == m.slot) {
                slot = w;
                found = true;
                break;
            }
        if (!found) return false;
    }
    const alu::AluBolt& b0 = m.bolts.front();
    const glm::dvec3 target_dir = -slot.outward; // bolt drives INTO the slot
    glm::dmat3 R = rotation_between(glm::normalize(b0.axis), target_dir);
    if (m.bolts.size() >= 2) {
        // Roll about the bolt axis so the bolt row runs along the slot.
        const glm::dvec3 row = R * (m.bolts[1].pos - b0.pos);
        const glm::dvec3 side = glm::cross(slot.outward, slot.axis);
        const double x = glm::dot(row, slot.axis), y = glm::dot(row, side);
        if (x * x + y * y > 1e-12) {
            const double roll = std::atan2(y, x);
            R = glm::dmat3(glm::rotate(glm::dmat4(1.0), -roll, target_dir)) * R;
        }
    }
    if (m.flip)
        R = glm::dmat3(glm::rotate(glm::dmat4(1.0), 3.14159265358979323846,
                                   slot.outward)) *
            R;
    const double t = std::clamp(m.t_mm, 0.0, r->length_mm);
    const glm::dvec3 seat = slot.a + slot.axis * t;
    const glm::dvec3 trans = seat - R * b0.pos;
    glm::dmat4 M(R);
    M[3] = glm::dvec4(trans, 1.0);
    *out = M;
    return true;
}

void App::frame_click() {
    const alu::AluCatalog* cat = alu_catalog();
    if (!cat) return;

    if (cmd_ == Cmd::FrRail) {
        if (cmd_stage_ == 0) {
            // Start point: snap, else the world grid under the ray.
            glm::vec3 ro, rd;
            cursor_ray(&ro, &rd);
            if (cur_snap_.valid()) {
                cmd_base_ = cur_snap_.point;
                rail_snap_host_ = alu_of_solid(cur_snap_.solid);
            } else if (std::fabs(rd.z) > 1e-6f && -ro.z / rd.z > 0.0f) {
                cmd_base_ = ro + rd * (-ro.z / rd.z);
            } else {
                hint_ = "RAIL: NO POINT UNDER CURSOR";
                return;
            }
            cmd_stage_ = 1;
            cmd_value_ = 0.0f;
            hint_ = "RAIL: DRAG ALONG AN AXIS \xC2\xB7 TYPE LENGTH + ENTER";
            return;
        }
        if (cmd_stage_ == 1) {
            frame_enter(); // click commits at the dragged length
            return;
        }
        return;
    }

    if (cmd_ == Cmd::FrConnect) {
        const alu::AluPartSpec* part = connector_part(connect_kind_);
        if (!part) return;
        if (part->kind == "angle-set") {
            // The open joint whose corner marker is under the cursor.
            double mx = 0, my = 0;
            cursor_pos(&mx, &my);
            const glm::vec2 cur((float)mx, (float)my);
            const alu::JointHit* best = nullptr;
            float best_d = 28.0f;
            const auto open = alu_open_joints();
            for (const alu::JointHit& h : open) {
                const alu::AluRail* ra = alu_.rail(h.rail_a);
                if (!ra) continue;
                const glm::dvec3 cap = glm::dvec3(ra->place.origin) +
                                       glm::dvec3(ra->place.axis) * (h.end_a ? ra->length_mm : 0.0);
                glm::vec2 p;
                if (!project_px(last_vp_, last_viewport_, glm::vec3(cap), &p)) continue;
                const float d = glm::length(p - cur);
                if (d < best_d) { best_d = d; best = &h; }
            }
            if (!best) {
                hint_ = open.empty() ? "ANGLE: NO OPEN JOINTS \xC2\xB7 ESC DONE"
                                     : "ANGLE: CLICK AN ORANGE JOINT MARKER";
                return;
            }
            const alu::JointHit hit = *best;
            if (alu_seat_bracket(hit, open.size() - 1))
                rearm_connect(std::string(part->name) + " SEATED");
            return;
        }
        uint32_t rail = 0;
        int end = -1;
        if (!pick_rail_end(&rail, &end, nullptr)) {
            hint_ = "CONNECT: NO RAIL END UNDER CURSOR";
            return;
        }
        for (const alu::AluConnector& c : alu_.connectors)
            if (c.joint_rail_a == rail && c.joint_end_a == end && c.part == part->key) {
                hint_ = "THAT END ALREADY HAS ONE";
                return;
            }
        if (alu_place_end_connector(rail, end, *part))
            rearm_connect(std::string(part->name) + " PLACED");
        return;
    }

    if (cmd_ == Cmd::FrMount) {
        if (cmd_stage_ == 0) {
            const int edge = pick(EditMode::Edge);
            if (edge < 0) {
                hint_ = "MOUNT: HOVER A HOLE EDGE";
                return;
            }
            alu::AluBolt bolt;
            uint32_t solid = kNone32;
            if (!fit_hole_circle(emesh_, (uint32_t)edge, &bolt, &solid)) {
                hint_ = "MOUNT: EDGE IS NOT A ROUND HOLE RIM";
                return;
            }
            if (alu_of_solid(solid)) {
                hint_ = "MOUNT: PICK A HOLE ON AN IMPORTED PART, NOT A RAIL";
                return;
            }
            if (mount_solid_ != kNone32 && solid != mount_solid_) {
                hint_ = "MOUNT: ALL BOLTS MUST BE ON ONE PART";
                return;
            }
            mount_solid_ = solid;
            mount_pending_.bolts.push_back(bolt);
            char buf[96];
            std::snprintf(buf, sizeof buf,
                          "BOLT %s \xC3\x98%.1f \xC2\xB7 %zu SET \xC2\xB7 CLICK MORE OR "
                          "ENTER",
                          bolt.thread.empty() ? "?" : bolt.thread.c_str(), bolt.dia_mm,
                          mount_pending_.bolts.size());
            hint_ = buf;
            return;
        }
        if (cmd_stage_ == 1) {
            // Pick the T-slot nearest to the cursor ray.
            std::vector<WorldSlot> slots;
            world_slots(alu_, alu_cat_, &slots);
            glm::vec3 ro, rd;
            cursor_ray(&ro, &rd);
            double best = 1e300, best_s = 0.0;
            const WorldSlot* pickw = nullptr;
            for (const WorldSlot& w : slots) {
                double s;
                const double d2 =
                    ray_segment(glm::dvec3(ro), glm::dvec3(glm::normalize(rd)), w.a,
                                w.b, &s);
                if (d2 < best) {
                    best = d2;
                    best_s = s;
                    pickw = &w;
                }
            }
            if (!pickw || best > 30.0 * 30.0) {
                hint_ = "MOUNT: CLICK NEARER A T-SLOT";
                return;
            }
            mount_pending_.rail = pickw->rail;
            mount_pending_.face = pickw->face;
            mount_pending_.slot = pickw->slot;
            mount_pending_.t_mm = best_s;
            if (!alu_mount_seat(mount_pending_, &mount_xf_)) {
                hint_ = "MOUNT: SEAT FAILED";
                return;
            }
            // GPU preview: flag the part's verts, drive preview_ each frame.
            solid_verts(mount_solid_, &cmd_verts_);
            begin_drag_flags();
            preview_ = glm::mat4(mount_xf_);
            preview_active_ = true;
            cmd_stage_ = 2;
            hint_ = "MOUNT: DRAG SLIDES ALONG THE SLOT \xC2\xB7 ENTER SEATS \xC2\xB7 "
                    "TYPE T MM";
            return;
        }
        if (cmd_stage_ == 2) {
            frame_enter(); // click commits the seat
            return;
        }
    }
}

void App::frame_enter() {
    const alu::AluCatalog* cat = alu_catalog();
    if (!cat) return;
    const bool have_number = !numbuf_.empty();
    const double typed = have_number ? std::atof(numbuf_.c_str()) : 0.0;
    const double v = typed * (double)unit_scale();
    numbuf_.clear();

    if (cmd_ == Cmd::FrRail) {
        if (cmd_stage_ == 10) { // re-length the selected rail
            const uint32_t solid = sel_.empty() ? kNone32 : sel_[0];
            const uint32_t aid = alu_of_solid(solid);
            alu::AluRail* r = aid ? alu_.rail(aid) : nullptr;
            if (!r || !have_number || v <= 0.0) {
                if (r) hint_ = "RAIL: LENGTH MUST BE > 0";
                return;
            }
            const double k = v / r->length_mm;
            const glm::dvec3 o = r->place.origin, u = glm::normalize(r->place.axis);
            // Anchored 1D scale along the axis: exact for a prism, one op,
            // one undo entry — the parametric re-length.
            glm::dmat4 S(1.0);
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    S[j][i] = (i == j ? 1.0 : 0.0) + (k - 1.0) * u[i] * u[j];
            S[3] = glm::dvec4(o - glm::dmat3(S) * o, 1.0);
            char buf[64];
            std::snprintf(buf, sizeof buf, "RAIL %.1f MM", v);
            if (commit_geom_op(geom::TransformBodies{{solid}, S}, buf)) {
                r->length_mm = v;
                // Seats past the new end slide back into range.
                for (alu::AluMount& m : alu_.mounts)
                    if (m.rail == aid) m.t_mm = std::min(m.t_mm, v);
            }
            return;
        }
        if (cmd_stage_ == 0) {
            // In a run, a bare Enter seats the bracket on the newest open
            // joint and keeps RAIL armed: lay, Enter, lay, Enter.
            if (have_number) {
                hint_ = "RAIL: CLICK THE START POINT, THEN TYPE THE LENGTH";
                return;
            }
            const auto open = alu_open_joints();
            if (open.empty()) {
                hint_ = "RAIL: CLICK START POINT \xC2\xB7 ESC DONE";
                return;
            }
            const alu::JointHit hit = open.back();
            if (alu_seat_bracket(hit, open.size() - 1)) rearm_rail_run("BRACKET SEATED");
            return;
        }
        if (cmd_stage_ != 1) return;
        const double len = have_number ? v : (double)cmd_value_;
        if (!std::isfinite(len) || len < 10.0) {
            hint_ = "RAIL: LENGTH MUST BE \xE2\x89\xA5 10 MM";
            return;
        }
        if (glm::length(cmd_axis_) < 0.5f) {
            hint_ = "RAIL: DRAG TO CHOOSE AN AXIS FIRST";
            return;
        }
        alu::AluRail rail;
        rail.id = alu_.next_id; // taken for real only on success
        rail.profile = alu_.active_profile;
        rail.length_mm = len;
        rail.place.origin = glm::dvec3(cmd_base_);
        rail.place.axis = glm::normalize(glm::dvec3(cmd_axis_));
        if (const alu::AluRail* parent = alu_.rail(rail_snap_host_))
            if (const alu::AluProfileSpec* parent_spec = cat->profile(parent->profile))
                alu::seat_branch_origin(*parent, *parent_spec, glm::dvec3(cmd_base_),
                                        rail.place.axis, &rail.place.origin);
        geom::ExtrudeProfile op;
        if (!alu::make_rail_op(rail, *cat, &op)) {
            hint_ = "RAIL: SECTION GENERATION FAILED";
            return;
        }
        const bool was_untitled = alu_.rails.empty() && emesh_.empty();
        char buf[64];
        std::snprintf(buf, sizeof buf, "RAIL %.1f MM", len);
        if (commit_geom_op(op, buf)) {
            rail.id = alu_.take_id();
            alu::capture_rail_sourcing(rail, *cat);
            alu_.rails.push_back(rail);
            alu_bind(rail.id);
            if (was_untitled) {
                current_path_ = "untitled.aluframe";
                file_name_ = "UNTITLED FRAME";
            }
            rearm_rail_run(buf); // Lego flow: keep laying rails until Escape
        }
        return;
    }

    if (cmd_ == Cmd::FrBracket) {
        // Seat one bracket per Enter press (one undo entry each).
        const auto open = alu_open_joints();
        if (open.empty()) {
            hint_ = "BRACKET: NO OPEN JOINTS";
            cancel_command(false);
            return;
        }
        const alu::JointHit hit = open.front();
        if (alu_seat_bracket(hit, open.size() - 1) && open.size() > 1)
            start_frame_command(Cmd::FrBracket); // keep going
        return;
    }

    if (cmd_ == Cmd::FrConnect) {
        // Enter: an angle set takes the newest open joint; end connectors
        // need a click on an end.
        const alu::AluPartSpec* part = connector_part(connect_kind_);
        if (!part) return;
        if (part->kind != "angle-set") {
            hint_ = "CONNECT: CLICK A RAIL END \xC2\xB7 ESC DONE";
            return;
        }
        const auto open = alu_open_joints();
        if (open.empty()) {
            hint_ = "ANGLE: NO OPEN JOINTS \xC2\xB7 ESC DONE";
            return;
        }
        const alu::JointHit hit = open.back();
        if (alu_seat_bracket(hit, open.size() - 1))
            rearm_connect(std::string(part->name) + " SEATED");
        return;
    }

    if (cmd_ == Cmd::FrGap) {
        if (!have_number) {
            hint_ = "GAP: TYPE THE NEW CLEAR GAP + ENTER";
            return;
        }
        const uint32_t solid_b = sel_.size() == 2 ? sel_[1] : kNone32;
        const alu::AluRail* ra = sel_.size() == 2 ? alu_.rail(alu_of_solid(sel_[0])) : nullptr;
        const alu::AluRail* rb = sel_.size() == 2 ? alu_.rail(alu_of_solid(sel_[1])) : nullptr;
        glm::dvec3 delta(0.0);
        if (!ra || !rb || !alu::rail_gap_translation(*ra, *rb, *cat, v, &delta)) {
            hint_ = "GAP: THE TWO RAILS MUST BE PARALLEL AND SIDE BY SIDE";
            return;
        }
        const glm::dmat4 T = glm::translate(glm::dmat4(1.0), delta);
        char buf[64];
        std::snprintf(buf, sizeof buf, "GAP %.1f %s", v / unit_scale(), unit_label());
        if (commit_geom_op(geom::TransformBodies{{solid_b}, T}, buf))
            alu_on_matrix({solid_b}, glm::mat4(T)); // the record follows the body
        return;
    }

    if (cmd_ == Cmd::FrMount) {
        if (cmd_stage_ == 0) {
            if (mount_pending_.bolts.empty()) {
                hint_ = "MOUNT: PICK AT LEAST ONE HOLE FIRST";
                return;
            }
            if (have_number && v > 0.0) { // typed diameter override
                mount_pending_.bolts.back().dia_mm = v;
                mount_pending_.bolts.back().thread = alu::guess_thread(v);
                hint_ = "BOLT OVERRIDDEN \xC2\xB7 ENTER SEATS ON SLOT";
                return;
            }
            cmd_stage_ = 1;
            hint_ = "MOUNT: CLICK A T-SLOT ON A RAIL";
            return;
        }
        if (cmd_stage_ == 2) {
            if (have_number) { // typed slot position
                const alu::AluRail* r = alu_.rail(mount_pending_.rail);
                mount_pending_.t_mm =
                    std::clamp(v, 0.0, r ? r->length_mm : v);
                if (!alu_mount_seat(mount_pending_, &mount_xf_)) return;
            }
            // Commit: one matrix edit + the record.
            const glm::mat4 M(mount_xf_);
            mount_pending_.source.clear(); // where the part came from, if known
            for (const auto& [sid, path] : import_src_)
                if (sid == mount_solid_) {
                    mount_pending_.source = path;
                    break;
                }
            const uint32_t solid = mount_solid_;
            commit_edit(M, false); // transforms cmd_verts_, one undo entry
            alu::AluMount m = mount_pending_;
            m.id = alu_of_solid(solid);
            if (!m.id) m.id = alu_.take_id();
            alu_.mounts.push_back(m);
            if (!alu_of_solid(solid)) alu_solids_.push_back({m.id, solid});
            char buf[96];
            const char* th = m.bolts.front().thread.c_str();
            std::snprintf(buf, sizeof buf,
                          "MOUNTED \xC2\xB7 T %.1f MM \xC2\xB7 %zu BOLT%s (%s T-NUTS "
                          "IN BOM)",
                          m.t_mm, m.bolts.size(), m.bolts.size() == 1 ? "" : "S",
                          th[0] ? th : "?");
            hint_ = buf;
            mount_pending_ = alu::AluMount{};
            mount_solid_ = kNone32;
            return;
        }
    }
}

std::vector<alu::JointHit> App::alu_open_joints() const {
    std::vector<alu::JointHit> out;
    if (alu_cat_state_ != 1) return out;
    for (const alu::JointHit& h : alu::detect_joints(alu_, alu_cat_)) {
        bool taken = false;
        for (const alu::AluConnector& c : alu_.connectors)
            if (c.joint_rail_a == h.rail_a && c.joint_end_a == h.end_a &&
                c.joint_rail_b == h.rail_b) {
                taken = true;
                break;
            }
        if (!taken) out.push_back(h);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Overlay
// ---------------------------------------------------------------------------

void App::draw_frame_overlay(ImDrawList* dl) {
    using namespace theme;
    const bool frame_cmd = is_frame_cmd(cmd_);
    if (!frame_cmd && alu_.empty()) return;
    if (alu_cat_state_ != 1) return;

    auto seg = [&](const glm::dvec3& a, const glm::dvec3& b, ImU32 c, float w) {
        glm::vec2 pa, pb;
        if (project_px(last_vp_, last_viewport_, glm::vec3(a), &pa) &&
            project_px(last_vp_, last_viewport_, glm::vec3(b), &pb))
            dl->AddLine(ImVec2(pa.x, pa.y), ImVec2(pb.x, pb.y), c, w);
    };

    // T-slot guides while a frame command runs (dim green hairlines).
    if (frame_cmd) {
        const ImU32 dim = (u32(GREEN) & 0x00FFFFFFu) | 0x50000000u;
        std::vector<WorldSlot> slots;
        world_slots(alu_, alu_cat_, &slots);
        for (const WorldSlot& w : slots) seg(w.a, w.b, dim, 1.0f);
    }

    // Open joints: orange corner markers (J's targets).
    if (frame_cmd || cmd_ == Cmd::None) {
        for (const alu::JointHit& h : alu_open_joints()) {
            const alu::AluRail* ra = alu_.rail(h.rail_a);
            if (!ra) continue;
            const glm::dvec3 cap = glm::dvec3(ra->place.origin) +
                                   glm::dvec3(ra->place.axis) *
                                       (h.end_a ? ra->length_mm : 0.0);
            glm::vec2 p;
            if (project_px(last_vp_, last_viewport_, glm::vec3(cap), &p))
                dl->AddCircle(ImVec2(p.x, p.y), 7.0f, u32(ORANGE), 0, 2.0f);
        }
    }

    // Rail ends while CONNECT waits for a click: every end is a candidate,
    // the one under the cursor fills in.
    if (cmd_ == Cmd::FrConnect) {
        uint32_t hot_rail = 0;
        int hot_end = -1;
        pick_rail_end(&hot_rail, &hot_end, nullptr);
        for (const alu::AluRail& r : alu_.rails)
            for (int end = 0; end < 2; ++end) {
                const glm::dvec3 cap = glm::dvec3(r.place.origin) +
                                       glm::dvec3(r.place.axis) * (end ? r.length_mm : 0.0);
                glm::vec2 p;
                if (!project_px(last_vp_, last_viewport_, glm::vec3(cap), &p)) continue;
                if (r.id == hot_rail && end == hot_end)
                    dl->AddRectFilled(ImVec2(p.x - 5.0f, p.y - 5.0f),
                                      ImVec2(p.x + 5.0f, p.y + 5.0f), u32(INK));
                else
                    dl->AddRect(ImVec2(p.x - 4.0f, p.y - 4.0f), ImVec2(p.x + 4.0f, p.y + 4.0f),
                                u32(MUTE), 0.0f, 0, 1.0f);
            }
    }

    // Rail rubber preview: axis lock + live length readout.
    if (cmd_ == Cmd::FrRail && cmd_stage_ == 1) {
        glm::vec3 ro, rd;
        cursor_ray(&ro, &rd);
        // Rails are axis-aligned by design, so the drag picks the axis first:
        // the world axis line through the base that the cursor ray passes
        // closest to. A snap only refines the length when the snapped point
        // lies on that chosen line; a snap on some other body behind the
        // cursor must not swing the rail toward it.
        glm::vec3 cur = cmd_base_;
        {
            const glm::dvec3 base(cmd_base_);
            double best = 1e300;
            for (int k = 0; k < 3; ++k) {
                glm::dvec3 u(0.0);
                u[k] = 1.0;
                double s;
                const glm::dvec3 far_a = base - u * 1e5, far_b = base + u * 1e5;
                const double d2 = ray_segment(glm::dvec3(ro),
                                              glm::dvec3(glm::normalize(rd)), far_a,
                                              far_b, &s);
                if (d2 < best) {
                    best = d2;
                    cur = glm::vec3(base + u * (s - 1e5));
                }
            }
            if (cur_snap_.valid()) {
                const glm::dvec3 sp(cur_snap_.point);
                const glm::dvec3 off = sp - base;
                // On the chosen axis line (within a millimetre): take the
                // snapped point for an exact length.
                const glm::dvec3 d = glm::dvec3(cur) - base;
                if (glm::length(d) > 1e-9) {
                    const glm::dvec3 un = glm::normalize(d);
                    const glm::dvec3 perp = off - un * glm::dot(off, un);
                    if (glm::length(perp) < 1.0 && glm::dot(off, un) > 0.0) cur = glm::vec3(sp);
                }
            }
        }
        glm::vec3 d = cur - cmd_base_;
        int axis = 0;
        for (int k = 1; k < 3; ++k)
            if (std::fabs(d[k]) > std::fabs(d[axis])) axis = k;
        glm::vec3 dir(0.0f);
        dir[axis] = d[axis] >= 0.0f ? 1.0f : -1.0f;
        cmd_axis_ = dir;
        glm::dvec3 a(cmd_base_);
        if (const alu::AluRail* parent = alu_.rail(rail_snap_host_))
            if (const alu::AluProfileSpec* parent_spec = alu_cat_.profile(parent->profile))
                alu::seat_branch_origin(*parent, *parent_spec, glm::dvec3(cmd_base_),
                                        glm::dvec3(dir), &a);
        const float len = std::fabs(glm::dot(cur - glm::vec3(a), dir));
        cmd_value_ = len;
        const glm::dvec3 b = a + glm::dvec3(dir) * (double)len;
        // A proposed rail is ink, like everything not yet committed; the hint
        // names the axis. Colors stay with the modes and the selection.
        const ImU32 axis_col = u32(INK);
        seg(a, b, axis_col, 2.0f);
        // Section footprint ghost at both ends.
        const alu::AluProfileSpec* spec = alu_cat_.profile(alu_.active_profile);
        if (spec) {
            const geom::PlaneFrame f =
                geom::PlaneFrame::from_normal(a, glm::dvec3(dir));
            const double hw = spec->w_mm * 0.5, hh = spec->h_mm * 0.5;
            const glm::dvec2 q[4] = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};
            const ImU32 dim = (axis_col & 0x00FFFFFFu) | 0x66000000u;
            for (int e = 0; e < 2; ++e) {
                const glm::dvec3 lift = glm::dvec3(dir) * (double)(e ? len : 0.0f);
                for (int k = 0; k < 4; ++k)
                    seg(f.origin + f.x * q[k].x + f.y * q[k].y + lift,
                        f.origin + f.x * q[(k + 1) % 4].x + f.y * q[(k + 1) % 4].y +
                            lift,
                        dim, 1.0f);
            }
        }
        char buf[96];
        std::snprintf(buf, sizeof buf,
                      "RAIL %.1f MM ALONG %c%c \xC2\xB7 CLICK OR ENTER \xC2\xB7 TYPE "
                      "EXACT",
                      len, dir[axis] >= 0 ? '+' : '-', axis == 0 ? 'X' : (axis == 1 ? 'Y' : 'Z'));
        hint_ = buf;
    }

    // Mount slide: recompute the seat from the cursor each frame.
    if (cmd_ == Cmd::FrMount && cmd_stage_ == 2 && preview_active_) {
        const alu::AluRail* r = alu_.rail(mount_pending_.rail);
        if (r) {
            std::vector<WorldSlot> slots;
            world_slots(alu_, alu_cat_, &slots);
            for (const WorldSlot& w : slots) {
                if (w.rail != mount_pending_.rail || w.face != mount_pending_.face ||
                    w.slot != mount_pending_.slot)
                    continue;
                glm::vec3 ro, rd;
                cursor_ray(&ro, &rd);
                double s;
                ray_segment(glm::dvec3(ro), glm::dvec3(glm::normalize(rd)), w.a, w.b,
                            &s);
                mount_pending_.t_mm = s;
                if (alu_mount_seat(mount_pending_, &mount_xf_))
                    preview_ = glm::mat4(mount_xf_);
                // AABB warning against every OTHER frame solid.
                mount_hits_ = false;
                glm::dvec3 plo(1e300), phi(-1e300);
                for (uint32_t vtx : cmd_verts_) {
                    const glm::dvec3 p =
                        glm::dvec3(mount_xf_ * glm::dvec4(glm::dvec3(emesh_.pos[vtx]), 1.0));
                    plo = glm::min(plo, p);
                    phi = glm::max(phi, p);
                }
                for (const auto& [aid, sid] : alu_solids_) {
                    if (sid == mount_solid_ || !alu_.rail(aid)) continue;
                    std::vector<uint32_t> rv;
                    solid_verts(sid, &rv);
                    glm::dvec3 rlo(1e300), rhi(-1e300);
                    for (uint32_t vtx : rv) {
                        rlo = glm::min(rlo, glm::dvec3(emesh_.pos[vtx]));
                        rhi = glm::max(rhi, glm::dvec3(emesh_.pos[vtx]));
                    }
                    const double sh = 0.4; // allow surface contact
                    if (plo.x < rhi.x - sh && phi.x > rlo.x + sh &&
                        plo.y < rhi.y - sh && phi.y > rlo.y + sh &&
                        plo.z < rhi.z - sh && phi.z > rlo.z + sh) {
                        mount_hits_ = true;
                        break;
                    }
                }
                char buf[96];
                std::snprintf(buf, sizeof buf,
                              "MOUNT T %.1f MM%s \xC2\xB7 ENTER SEATS \xC2\xB7 TYPE "
                              "EXACT",
                              mount_pending_.t_mm,
                              mount_hits_ ? " \xC2\xB7 COLLIDES \xE2\x80\x94 SLIDE"
                                          : "");
                hint_ = buf;
                break;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Files + BOM
// ---------------------------------------------------------------------------

bool App::alu_save(const std::string& path) {
    std::string err;
    // Publish geometry into a fresh revision folder, then atomically replace
    // the manifest. A failed save leaves both the old file and live state intact.
    alu::AluDoc next = alu_;
    auto next_map = alu_solids_;
    std::map<uint32_t, std::vector<uint32_t>> bodies;
    std::vector<bool> live(emesh_.solid_count, false);
    for (auto s : emesh_.tri_solid) live[s] = true;
    const auto target = std::filesystem::absolute(path);
    const auto old_base = std::filesystem::absolute(current_path_).parent_path();
    for (auto& rail : next.rails) for (const auto& [id, s] : next_map) if (id == rail.id) {
        rail.visible = s >= solid_hidden_.size() || !solid_hidden_[s];
        rail.locked = s < solid_locked_.size() && solid_locked_[s];
    }
    for (uint32_t s = 0; s < live.size(); ++s) {
        if (!live[s]) continue;
        uint32_t id = alu_of_solid(s);
        bool generated = next.rail(id) != nullptr;
        for (const auto& c : next.connectors) if (c.id == id) generated = true;
        if (generated) continue;
        auto it = std::find_if(next.parts.begin(), next.parts.end(), [&](const auto& p) { return id && p.id == id; });
        if (it == next.parts.end()) {
            alu::AluPart p;
            p.id = id ? id : next.take_id(); id = p.id;
            p.name = "PART " + std::to_string(id); p.group = "IMPORTED PARTS";
            for (const auto& [sid, source] : import_src_) if (sid == s) {
                p.source = source; p.name = std::filesystem::path(source).stem().string(); break;
            }
            next.parts.push_back(p);
            if (!alu_of_solid(s)) next_map.push_back({id, s});
        }
        bodies[id].push_back(s);
    }
    std::erase_if(next.parts, [&](const auto& p) { return !bodies.count(p.id); });
    try {
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        const auto folder = target.parent_path() / (target.stem().string() + "_assets") / std::to_string(stamp);
        if (!next.parts.empty()) std::filesystem::create_directories(folder);
        for (auto& p : next.parts) {
            const auto& solids = bodies.at(p.id);
            auto part = alu::extract_part(emesh_, solids);
            const auto asset = folder / (std::to_string(p.id) + ".carpart");
            if (!alu::save_part_mesh(asset.string(), part, &err)) throw std::runtime_error(err);
            p.geometry = asset.lexically_relative(target.parent_path()).string();
            if (!p.source.empty() && std::filesystem::path(p.source).is_relative() &&
                std::filesystem::exists(old_base / p.source))
                p.source = (old_base / p.source).lexically_normal().string();
            p.visible = false; p.locked = true;
            for (uint32_t s : solids) {
                p.visible |= s >= solid_hidden_.size() || !solid_hidden_[s];
                p.locked &= s < solid_locked_.size() && solid_locked_[s];
            }
        }
        const auto tmp = target.string() + ".pending-" + std::to_string(stamp);
        if (!next.save(tmp, &err)) throw std::runtime_error(err);
        std::filesystem::rename(tmp, target);
    } catch (const std::exception& e) {
        err = e.what();
        hint_ = "SAVE FAILED: " + err;
        return false;
    }
    alu_ = std::move(next); alu_solids_ = std::move(next_map);
    hint_ = "SAVED " + std::filesystem::path(path).filename().string();
    dirty_ = false;
    return true;
}

void App::alu_open(const std::string& path) {
    const auto prior_doc = alu_;
    const alu::AluCatalog* cat = alu_catalog();
    if (!cat) {
        hint_ = "FRAME: CATALOG MISSING";
        return;
    }
    alu::AluDoc doc;
    std::string err;
    if (!alu::AluDoc::load(path, &doc, &err)) {
        std::fprintf(stderr, "[carbon] %s\n", err.c_str());
        hint_ = "LOAD FAILED: " + err;
        return;
    }
    // Regenerate every record into a fresh document (records own the truth).
    EditMesh acc;
    std::vector<std::pair<uint32_t, uint32_t>> map;
    int failed = 0, missing = 0;
    for (const alu::AluRail& r : doc.rails) {
        geom::ExtrudeProfile op;
        if (!alu::make_rail_op(r, *cat, &op)) {
            ++failed;
            continue;
        }
        geom::OperationResult res = geom::evaluate(acc, op);
        if (!res.ok()) {
            ++failed;
            continue;
        }
        acc = std::move(res.mesh);
        for (uint32_t s : res.new_bodies) map.push_back({r.id, s});
    }
    for (const alu::AluConnector& c : doc.connectors) {
        geom::ExtrudeProfile op;
        if (!alu::make_connector_op(c, *cat, &op)) continue; // hidden sets are fine
        geom::OperationResult res = geom::evaluate(acc, op);
        if (!res.ok()) {
            ++failed;
            continue;
        }
        acc = std::move(res.mesh);
        for (uint32_t s : res.new_bodies) map.push_back({c.id, s});
    }
    const std::filesystem::path base = std::filesystem::path(path).parent_path();
    // alu_ must hold the records BEFORE seating mounts (seat math reads rails).
    alu_ = doc;
    for (const alu::AluMount& m : doc.mounts) {
        if (std::any_of(doc.parts.begin(), doc.parts.end(), [&](const auto& p) { return p.id == m.id; })) continue;
        EditMesh part;
        std::string perr;
        std::filesystem::path src(m.source);
        if (src.is_relative()) src = base / src;
        bool loaded = false;
        const std::string spath = src.string();
        if (std::filesystem::exists(src)) {
            if (file_is_step(spath)) loaded = load_step_cached(spath, &part, &perr);
            else if (file_is_rich(spath)) loaded = load_rich(spath, &part, &perr);
            else {
                Mesh mm = load_mesh(spath, &perr);
                if (!mm.empty()) {
                    part = EditMesh::from_mesh(mm);
                    loaded = true;
                }
            }
        }
        if (!loaded) {
            ++missing; // placeholder box marks the seat without lying about shape
            part = EditMesh::from_mesh(make_box(20.0f, 20.0f, 20.0f));
        }
        glm::dmat4 M;
        if (!alu_mount_seat(m, &M)) {
            ++failed;
            continue;
        }
        std::vector<uint32_t> all(part.pos.size());
        for (uint32_t i = 0; i < (uint32_t)all.size(); ++i) all[i] = i;
        part.transform_verts(all, glm::mat4(M));
        const uint32_t sbase = acc.solid_count;
        if (acc.empty()) acc = std::move(part);
        else acc.append(part);
        for (uint32_t s = sbase; s < acc.solid_count; ++s) map.push_back({m.id, s});
    }

    std::vector<uint8_t> hidden(acc.solid_count, 0), locked(acc.solid_count, 0);
    for (const auto& p : doc.parts) {
        std::filesystem::path src(p.geometry);
        if (src.is_relative()) src = base / src;
        EditMesh part;
        std::string perr;
        bool ok = false;
        if (src.extension() == ".carpart") ok = alu::load_part_mesh(src.string(), &part, &perr);
        else if (file_is_step(src.string())) ok = load_step_cached(src.string(), &part, &perr);
        else if (file_is_rich(src.string())) ok = load_rich(src.string(), &part, &perr);
        else {
            auto mm = load_mesh(src.string(), &perr);
            if (!mm.empty()) { part = EditMesh::from_mesh(mm); ok = true; }
        }
        if (!ok) {
            alu_ = prior_doc; // never publish a partial assembly
            hint_ = "PART LOAD FAILED: " + p.name;
            std::fprintf(stderr, "[carbon] %s: %s\n", hint_.c_str(), perr.c_str());
            return;
        }
        if (src.extension() != ".carpart") {
            // A component record is one selectable item, even when its
            // source mesh has separate pins, LEDs, or connector shells.
            auto seeds = part.tri_face;
            std::fill(part.tri_solid.begin(), part.tri_solid.end(), 0);
            part.solid_count = 1;
            part.rebuild_topology(30, &seeds);
            std::fill(part.tri_material.begin(), part.tri_material.end(), std::clamp(p.material, 0, kMaterialCount - 1));
        }
        uint32_t first = acc.solid_count;
        if (acc.empty()) acc = std::move(part); else acc.append(part);
        hidden.resize(acc.solid_count, !p.visible); locked.resize(acc.solid_count, p.locked);
        for (uint32_t s = first; s < acc.solid_count; ++s) map.push_back({p.id, s});
    }
    if (failed || missing) {
        alu_ = prior_doc;
        hint_ = "FRAME INCOMPLETE - ORIGINAL DOCUMENT KEPT";
        std::fprintf(stderr, "[carbon] frame rejected: %d failed, %d missing\n", failed, missing);
        return;
    }
    for (const auto& r : doc.rails) for (const auto& [id, s] : map) if (id == r.id) {
        hidden[s] = !r.visible; locked[s] = r.locked;
    }

    sketch_clear();
    part_clear();
    sel_.clear();
    hover_ = -1;
    reset_transform_state();
    undo_stack_.clear();
    redo_stack_.clear();
    alu_undo_.clear();
    alu_redo_.clear();
    solid_hidden_.clear();
    solid_locked_.clear();
    solid_hidden_ = std::move(hidden);
    solid_locked_ = std::move(locked);
    import_src_.clear();
    for (const auto& p : doc.parts)
        for (const auto& [id, s] : map) if (id == p.id) import_src_.push_back({s, p.source});
    catalog_import_meta_.clear();
    dirty_ = false;
    emesh_ = std::move(acc);
    alu_solids_ = std::move(map);
    rebuild_render_data();
    current_path_ = path;
    file_name_ = std::filesystem::path(path).filename().string();
    for (auto& ch : file_name_) ch = (char)std::toupper((unsigned char)ch);
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    refit();
    char buf[128];
    std::snprintf(buf, sizeof buf,
                  "FRAME: %zu RAILS \xC2\xB7 %zu PARTS \xC2\xB7 %zu MOUNTS%s%s",
                  alu_.rails.size(), alu_.parts.size(), alu_.mounts.size(),
                  failed ? " \xC2\xB7 SOME FAILED" : "",
                  missing ? " \xC2\xB7 MISSING SOURCES BOXED" : "");
    hint_ = buf;
    // Headless smoke hooks (SIXP_SELECT0 precedent): auto-seat brackets on
    // every open joint / export the BOM so --shot exercises those pipelines.
    if (std::getenv("SIXP_ALU_BRACKET")) {
        for (int guard = 0; guard < 64 && !alu_open_joints().empty(); ++guard) {
            start_frame_command(Cmd::FrBracket);
            if (cmd_ != Cmd::FrBracket) break; // refused (no catalog match)
            frame_enter();
            if (is_frame_cmd(cmd_)) cancel_command(false);
        }
    }
    if (std::getenv("SIXP_ALU_BOM")) alu_export_bom();
    std::printf("[carbon] %s: %zu rails, %zu components, %zu mounts (%d failed, %d "
                "missing sources)\n",
                path.c_str(), alu_.rails.size(), alu_.parts.size(),
                alu_.mounts.size(), failed, missing);
}

void App::alu_export_bom() {
    const alu::AluCatalog* cat = alu_catalog();
    if (!cat || alu_.empty()) {
        hint_ = "BOM: NO FRAME IN THE DOCUMENT";
        return;
    }
    std::filesystem::path base = current_path_.empty() ? "frame" : current_path_;
    base.replace_extension(); // foo.aluframe -> foo
    const std::string csv = base.string() + ".bom.csv";
    const std::string md = base.string() + ".bom.md";
    const alu::Bom bom = alu::make_bom(alu_, *cat);
    std::string err;
    if (!alu::write_bom_csv(csv, bom, &err) ||
        !alu::write_bom_md(md, bom, *cat, base.filename().string(), &err)) {
        hint_ = "BOM: " + err;
        return;
    }
    char buf[160];
    if (bom.total_eur > 0.0)
        std::snprintf(buf, sizeof buf,
                      "BOM \xE2\x86\x92 %s (+.md) \xC2\xB7 %.2f EUR KNOWN%s", csv.c_str(),
                      bom.total_eur,
                      bom.unverified ? " \xC2\xB7 VERIFY MARKS INSIDE" : "");
    else
        std::snprintf(buf, sizeof buf, "BOM \xE2\x86\x92 %s (+.md)%s", csv.c_str(),
                      bom.unverified ? " \xC2\xB7 VERIFY MARKS INSIDE" : "");
    hint_ = buf;
}

bool App::alu_seat_bracket(const alu::JointHit& hit, size_t left) {
    const alu::AluCatalog* cat = alu_catalog();
    if (!cat) return false;
    const alu::AluRail* ra = alu_.rail(hit.rail_a);
    const alu::AluRail* rb = alu_.rail(hit.rail_b);
    const alu::AluProfileSpec* pa = ra ? cat->profile(ra->profile) : nullptr;
    const alu::AluPartSpec* part = pa ? cat->find("angle-set", pa->line) : nullptr;
    if (!ra || !rb || !part) {
        hint_ = "BRACKET: NO MATCHING ANGLE SET IN THE CATALOG";
        return false;
    }
    // Corner frame: legs run up A (away from the joint) and along B.
    const glm::dvec3 up = glm::normalize(glm::dvec3(ra->place.axis) *
                                         (hit.end_a ? -1.0 : 1.0));
    glm::dvec3 along = glm::normalize(glm::dvec3(rb->place.axis));
    const glm::dvec3 cap = glm::dvec3(ra->place.origin) +
                           glm::dvec3(ra->place.axis) *
                               (hit.end_a ? ra->length_mm : 0.0);
    // Take the side of A with room on B for the bracket leg (a cap near
    // B's end must not hang the bracket off it).
    {
        const double t = glm::dot(cap - glm::dvec3(rb->place.origin), along);
        if (rb->length_mm - t < t) along = -along;
    }
    // Bracket sits against A's side face, on B's surface: inner corner =
    // cap shifted off A by its true extent along the leg (support of A's
    // section rect in that direction — exact for any roll/rectangle).
    const geom::PlaneFrame fa = ra->place.plane();
    const double half_a = std::fabs(glm::dot(fa.x, along)) * pa->w_mm * 0.5 +
                          std::fabs(glm::dot(fa.y, along)) * pa->h_mm * 0.5;
    const glm::dvec3 corner_pos = cap + along * half_a;
    alu::AluConnector conn;
    conn.id = alu_.next_id;
    conn.part = part->key;
    conn.joint_rail_a = hit.rail_a;
    conn.joint_end_a = hit.end_a;
    conn.joint_rail_b = hit.rail_b;
    conn.place.origin = corner_pos;
    // Plane: x = along B, y = up A, z = x cross y (extrusion, centered by
    // shifting half the bracket width against z).
    const glm::dvec3 z = glm::normalize(glm::cross(along, up));
    conn.place.axis = z;
    // Encode the in-plane axes via roll: from_normal gives a deterministic
    // x; roll carries it onto `along`.
    {
        const geom::PlaneFrame f0 = geom::PlaneFrame::from_normal(corner_pos, z);
        const double cx = glm::dot(along, f0.x), cy = glm::dot(along, f0.y);
        conn.place.roll_deg = std::atan2(cy, cx) * 180.0 / 3.14159265358979323846;
    }
    conn.place.origin = corner_pos - z * (part->b_mm * 0.5);
    geom::ExtrudeProfile op;
    if (!alu::make_connector_op(conn, *cat, &op)) {
        hint_ = "BRACKET: SOLID GENERATION FAILED";
        return false;
    }
    char buf[96];
    std::snprintf(buf, sizeof buf, "%s \xC2\xB7 %zu LEFT", part->name.c_str(), left);
    if (!commit_geom_op(op, buf)) return false;
    conn.id = alu_.take_id();
    alu_.connectors.push_back(conn);
    alu_bind(conn.id);
    return true;
}

const alu::AluPartSpec* App::connector_part(const std::string& kind) const {
    if (alu_cat_state_ != 1) return nullptr;
    const alu::AluProfileSpec* prof = alu_cat_.profile(alu_.active_profile);
    const int line = prof ? prof->line : 8;
    // Prefer the part whose footprint matches the active section; fall back
    // to any part of that kind on the same slot line.
    const alu::AluPartSpec* any = nullptr;
    for (const alu::AluPartSpec& p : alu_cat_.parts) {
        if (p.kind != kind || p.line != line) continue;
        if (!any) any = &p;
        if (prof && std::abs(p.a_mm - prof->w_mm) < 1e-6 &&
            (p.b_mm <= 0.0 || std::abs(p.b_mm - prof->h_mm) < 1e-6))
            return &p;
    }
    return any;
}

bool App::pick_rail_end(uint32_t* rail, int* end, glm::vec3* world) const {
    double mx = 0, my = 0;
    cursor_pos(&mx, &my);
    const glm::vec2 cur((float)mx, (float)my);
    float best = 28.0f; // pick tolerance, window px
    bool found = false;
    for (const alu::AluRail& r : alu_.rails)
        for (int e = 0; e < 2; ++e) {
            const glm::dvec3 cap = glm::dvec3(r.place.origin) +
                                   glm::dvec3(r.place.axis) * (e ? r.length_mm : 0.0);
            glm::vec2 p;
            if (!project_px(last_vp_, last_viewport_, glm::vec3(cap), &p)) continue;
            const float d = glm::length(p - cur);
            if (d >= best) continue;
            best = d;
            found = true;
            if (rail) *rail = r.id;
            if (end) *end = e;
            if (world) *world = glm::vec3(cap);
        }
    return found;
}

bool App::alu_place_end_connector(uint32_t rail_id, int end, const alu::AluPartSpec& part) {
    const alu::AluCatalog* cat = alu_catalog();
    const alu::AluRail* r = alu_.rail(rail_id);
    const alu::AluProfileSpec* spec = (cat && r) ? cat->profile(r->profile) : nullptr;
    if (!cat || !r || !spec) {
        hint_ = "CONNECT: RAIL OR PROFILE MISSING";
        return false;
    }
    alu::AluConnector conn;
    conn.id = alu_.next_id; // taken for real only on success
    conn.part = part.key;
    conn.joint_rail_a = rail_id;
    conn.joint_end_a = end;
    conn.joint_rail_b = 0;
    geom::ExtrudeProfile op;
    if (!alu::end_connector_placement(*r, end, *spec, &conn.place) ||
        !alu::make_connector_op(conn, *cat, &op)) {
        hint_ = "CONNECT: SOLID GENERATION FAILED";
        return false;
    }
    char buf[96];
    std::snprintf(buf, sizeof buf, "%s ON RAIL %u", part.name.c_str(), rail_id);
    if (!commit_geom_op(op, buf)) return false;
    conn.id = alu_.take_id();
    alu_.connectors.push_back(conn);
    alu_bind(conn.id);
    return true;
}

void App::start_connector(const std::string& kind) {
    // A palette click during an idle frame run (RAIL/CONNECT waiting for a
    // click) switches tools instead of being swallowed.
    if (is_frame_cmd(cmd_) && cmd_stage_ == 0) cancel_command(false);
    connect_kind_ = kind;
    start_command(Cmd::FrConnect);
}

void App::rearm_rail_run(const std::string& lead) {
    // The committed mesh is the restore point for the Escape that ends the run.
    sel_.clear();
    hover_ = -1;
    cmd_ = Cmd::FrRail;
    cmd_stage_ = 0;
    rail_snap_host_ = 0;
    numbuf_.clear();
    backup_ = emesh_;
    const size_t open = alu_open_joints().size();
    std::string h = lead;
    if (open) {
        char j[48];
        std::snprintf(j, sizeof j, " \xC2\xB7 ENTER SEATS BRACKET (%zu OPEN)", open);
        h += j;
    }
    h += " \xC2\xB7 CLICK NEXT START \xC2\xB7 ESC DONE";
    hint_ = h;
}

void App::rearm_connect(const std::string& lead) {
    sel_.clear();
    hover_ = -1;
    cmd_ = Cmd::FrConnect;
    cmd_stage_ = 0;
    numbuf_.clear();
    backup_ = emesh_;
    const alu::AluPartSpec* part = connector_part(connect_kind_);
    const bool angle = part && part->kind == "angle-set";
    hint_ = lead + (angle ? " \xC2\xB7 CLICK ANOTHER JOINT OR ENTER \xC2\xB7 ESC DONE"
                          : " \xC2\xB7 CLICK ANOTHER RAIL END \xC2\xB7 ESC DONE");
}

bool App::set_frame_function(uint32_t solid, const std::string& function) {
    if (!alu::valid_function(function) || transform_active()) return false;
    const uint32_t aid = alu_of_solid(solid);
    alu::AluRail* r = aid ? alu_.rail(aid) : nullptr;
    alu::AluConnector* c = nullptr;
    if (!r) for (alu::AluConnector& k : alu_.connectors) if (k.id == aid) { c = &k; break; }
    if (!r && !c) return false;
    std::string& slot = r ? r->function : c->function;
    if (slot == function) return true;
    // A tag is a record edit: one undo step, no geometry change.
    backup_ = emesh_;
    push_undo();
    slot = function;
    std::string tag = function.empty() ? "UNTAGGED" : function;
    for (char& ch : tag) ch = (char)std::toupper((unsigned char)ch);
    hint_ = (r ? (r->name.empty() ? "RAIL " + std::to_string(r->id) : r->name)
               : "CONNECTOR " + std::to_string(c->id)) + " \xC2\xB7 " + tag;
    return true;
}

} // namespace photon
