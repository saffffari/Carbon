// Geometry-command half of the editor: the modal commands that lower to typed
// Photon Geometry operations (geom::evaluate) instead of matrix previews —
// chamfer, hole, inset (pocket/boss), booleans, mirror, split, and patterns.
// Flow: start_geom_command gathers what the selection already provides,
// geom_click consumes face/point picks, geom_enter consumes typed numbers,
// commit_geom_op publishes the validated revision (one undo step) or reports
// the stable failure label without touching the document.
#include "app.hpp"

#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cstdio>

namespace photon {

namespace {

using geom::PlaneFrame;

PlaneFrame face_frame(const EditMesh& em, uint32_t face) {
    const EditMesh::Face& F = em.faces[face];
    return PlaneFrame::from_normal(glm::dvec3(F.center), glm::dvec3(F.normal));
}

std::string fmt_val(double scene_units, float unit_scale, const char* unit) {
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.2f %s", scene_units / unit_scale, unit);
    return buf;
}

} // namespace

bool App::is_geom_cmd(Cmd c) {
    switch (c) {
        case Cmd::Chamfer:
        case Cmd::Hole:
        case Cmd::Inset:
        case Cmd::Union:
        case Cmd::Subtract:
        case Cmd::Intersect:
        case Cmd::Mirror:
        case Cmd::Split:
        case Cmd::LinPattern:
        case Cmd::CircPattern:
            return true;
        default:
            return false;
    }
}

// Visible, unlocked object-mode selection in click order.
static void selected_bodies(const App&, const EditMesh& em,
                            const std::vector<uint32_t>& sel, EditMode kind,
                            const std::vector<uint8_t>& hidden,
                            const std::vector<uint8_t>& locked,
                            std::vector<uint32_t>* out) {
    out->clear();
    if (kind != EditMode::Object) return;
    for (uint32_t s : sel) {
        if (s >= em.solid_count) continue;
        if (s < hidden.size() && hidden[s]) continue;
        if (s < locked.size() && locked[s]) continue;
        if (std::find(out->begin(), out->end(), s) == out->end()) out->push_back(s);
    }
}

bool App::commit_geom_op(const geom::GeometryOp& op, const std::string& ok_hint,
                         const EditMesh* base) {
    // An exact document commits the same command as a timeline feature.
    if (cad_mode_) return cad_commit_geom_op(op, ok_hint);
    EditMesh snapshot = base ? *base : emesh_;
    geom::OperationResult r = geom::evaluate(snapshot, op);
    if (!r.ok()) {
        hint_ = geom::status_label(r.status);
        return false;
    }

    const bool was_empty = emesh_.empty();
    const float old_radius = scene_radius_;
    backup_ = std::move(snapshot);
    push_undo();
    emesh_ = std::move(r.mesh);
    if (was_empty && !emesh_.empty()) {
        current_path_ = "untitled.stl"; // a grid sketch just became a part
        file_name_ = "UNTITLED";
    }

    // New bodies become the object-mode selection (mirror copies, pattern
    // instances, split halves land ready to move); otherwise clear — face and
    // edge ids may have changed meaning.
    sel_.clear();
    hover_ = -1;
    if (!r.new_bodies.empty()) {
        edit_mode_ = EditMode::Object;
        sel_kind_ = EditMode::Object;
        std::vector<uint8_t> live(emesh_.solid_count, 0);
        for (uint32_t s : emesh_.tri_solid)
            if (s < live.size()) live[s] = 1;
        for (uint32_t s : r.new_bodies)
            if (s < live.size() && live[s]) sel_.push_back(s);
    }

    reset_transform_state();
    char timing[32];
    std::snprintf(timing, sizeof timing, " \xC2\xB7 %d MS", (int)(r.timing.total_ms + 0.5));
    hint_ = ok_hint + timing;
    scene_radius_ = std::max(emesh_.radius(), 1e-4f);
    camera_.set_scene_scale(scene_radius_);
    rebuild_grid();
    rebuild_render_data();
    // The first body of a document, or one that dwarfs what was there (a
    // 400 mm rail beside a 10 mm part), would otherwise land off screen or
    // fill the view with one face. Frame it; the camera eases over.
    if (was_empty || scene_radius_ > old_radius * 3.0f) refit();
    return true;
}

void App::start_geom_command(Cmd c) {
    if (emesh_.empty() || transform_active()) return;
    numbuf_.clear();
    op_face_ = EditMesh::kNone;
    op_dval_[0] = op_dval_[1] = 0.0;
    op_count_ = 0;

    std::vector<uint32_t> bodies;
    selected_bodies(*this, emesh_, sel_, sel_kind_, solid_hidden_, solid_locked_,
                    &bodies);

    switch (c) {
        case Cmd::Chamfer:
            if (sel_kind_ != EditMode::Edge || sel_.empty()) {
                hint_ = "CHAMFER: SELECT EDGES FIRST (TAB TO EDG)";
                return;
            }
            backup_ = emesh_;
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = std::string("CHAMFER: DISTANCE ") + unit_label() + " + ENTER";
            return;

        case Cmd::Union:
        case Cmd::Subtract:
        case Cmd::Intersect: {
            if (bodies.size() < 2) {
                hint_ = "BOOLEAN: SELECT 2+ OBJECTS (TAB TO OBJ)";
                return;
            }
            // First pick is the body that survives; the rest are the tool.
            geom::BooleanBodies op;
            op.lhs = {bodies.front()};
            op.rhs.assign(bodies.begin() + 1, bodies.end());
            op.mode = c == Cmd::Union      ? geom::BodyBool::Union
                      : c == Cmd::Subtract ? geom::BodyBool::Difference
                                           : geom::BodyBool::Intersection;
            commit_geom_op(op, c == Cmd::Union      ? "UNION"
                               : c == Cmd::Subtract ? "SUBTRACT"
                                                    : "INTERSECT");
            return;
        }

        case Cmd::Mirror:
            if (bodies.empty()) {
                hint_ = "MIRROR: SELECT OBJECTS FIRST (TAB TO OBJ)";
                return;
            }
            backup_ = emesh_;
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = "MIRROR: CLICK A PLANAR FACE = MIRROR PLANE";
            return;

        case Cmd::Split:
            backup_ = emesh_;
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = bodies.empty() ? "SPLIT: CLICK A PLANAR FACE = CUT PLANE"
                                   : "SPLIT SELECTION: CLICK A PLANAR FACE = CUT PLANE";
            return;

        case Cmd::Hole:
            backup_ = emesh_;
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = "HOLE: CLICK CENTER ON A FACE";
            return;

        case Cmd::Inset: {
            // Face from the face-mode selection, else whatever face is hovered
            // (same convention as PushPull).
            int face = -1;
            if (sel_kind_ == EditMode::Face && !sel_.empty())
                face = (int)sel_[0];
            else
                face = pick(EditMode::Face);
            if (face >= 0 && (uint32_t)face < emesh_.faces.size()) {
                const uint32_t solid = emesh_.faces[face].solid;
                if ((solid < solid_hidden_.size() && solid_hidden_[solid]) ||
                    (solid < solid_locked_.size() && solid_locked_[solid]))
                    face = -1;
            }
            if (face < 0 || !emesh_.faces[face].planar) {
                hint_ = "INSET: HOVER OR SELECT A PLANAR FACE";
                return;
            }
            backup_ = emesh_;
            op_face_ = (uint32_t)face;
            cmd_ = c;
            cmd_stage_ = 1;
            hint_ = std::string("INSET: WIDTH ") + unit_label() +
                    " + ENTER (0 = WHOLE FACE)";
            return;
        }

        case Cmd::LinPattern:
        case Cmd::CircPattern:
            if (bodies.empty()) {
                hint_ = "PATTERN: SELECT OBJECTS FIRST (TAB TO OBJ)";
                return;
            }
            backup_ = emesh_;
            cmd_ = c;
            cmd_stage_ = 0;
            hint_ = c == Cmd::LinPattern ? "ARRAY: COUNT + ENTER"
                                         : "POLAR: COUNT + ENTER";
            return;

        default:
            return;
    }
}

void App::geom_click() {
    std::vector<uint32_t> bodies;
    selected_bodies(*this, emesh_, sel_, sel_kind_, solid_hidden_, solid_locked_,
                    &bodies);

    auto picked_planar_face = [&]() -> int {
        int face = pick(EditMode::Face);
        if (face < 0 || (uint32_t)face >= emesh_.faces.size()) return -1;
        if (!emesh_.faces[face].planar) {
            hint_ = "SELECT A PLANAR FACE";
            return -1;
        }
        return face;
    };

    switch (cmd_) {
        case Cmd::Mirror: {
            const int face = picked_planar_face();
            if (face < 0) return;
            geom::MirrorBodies op;
            op.bodies = bodies;
            op.plane = face_frame(emesh_, (uint32_t)face);
            op.keep_original = true;
            commit_geom_op(op, "MIRRORED");
            return;
        }

        case Cmd::Split: {
            const int face = picked_planar_face();
            if (face < 0) return;
            geom::SplitBodies op;
            op.plane = face_frame(emesh_, (uint32_t)face);
            if (!bodies.empty()) {
                op.bodies = bodies;
            } else {
                // No selection: offer every body — the plane only actually
                // splits the ones it crosses (grazed bodies pass through).
                std::vector<uint8_t> live(emesh_.solid_count, 0);
                for (uint32_t s : emesh_.tri_solid)
                    if (s < live.size()) live[s] = 1;
                for (uint32_t s = 0; s < emesh_.solid_count; ++s)
                    if (live[s]) op.bodies.push_back(s);
            }
            commit_geom_op(op, "SPLIT");
            return;
        }

        case Cmd::Hole: {
            if (cmd_stage_ != 0) return;
            const int face = picked_planar_face();
            if (face < 0) return;
            const EditMesh::Face& F = emesh_.faces[face];
            // Snapped point (END/MID/CEN glyphs show what grabbed), projected
            // onto the face plane so an edge snap cannot tilt the drill start.
            glm::vec3 ro, rd;
            cursor_ray(&ro, &rd);
            glm::dvec3 p = cur_snap_.valid() ? glm::dvec3(cur_snap_.point)
                                             : glm::dvec3(0.0);
            if (!cur_snap_.valid()) {
                EditMesh::RayHit rh;
                if (!emesh_.raycast(ro, rd, &rh)) return;
                p = glm::dvec3(rh.point);
            }
            const glm::dvec3 n(F.normal);
            p -= n * glm::dot(p - glm::dvec3(F.center), n);
            op_origin_ = p;
            op_normal_ = n;
            op_face_ = (uint32_t)face;
            cmd_stage_ = 1;
            numbuf_.clear();
            hint_ = std::string("HOLE: DIAMETER ") + unit_label() + " + ENTER";
            return;
        }

        case Cmd::LinPattern:
            if (cmd_stage_ == 1) {
                if (!cur_snap_.valid()) return;
                op_origin_ = glm::dvec3(cur_snap_.point);
                cmd_stage_ = 2;
                hint_ = "ARRAY: CLICK OFFSET POINT";
            } else if (cmd_stage_ == 2) {
                if (!cur_snap_.valid()) return;
                geom::LinearPattern op;
                op.bodies = bodies;
                op.step = glm::dvec3(cur_snap_.point) - op_origin_;
                op.count = op_count_;
                commit_geom_op(op, "ARRAY \xC3\x97" + std::to_string(op_count_));
            }
            return;

        case Cmd::CircPattern:
            if (cmd_stage_ == 1) {
                if (!cur_snap_.valid()) return;
                geom::CircularPattern op;
                op.bodies = bodies;
                op.axis_origin = glm::dvec3(cur_snap_.point);
                op.axis_dir = {0.0, 0.0, 1.0}; // world Z axis through the pick
                op.count = op_count_;
                op.step_deg = 360.0 / (double)op_count_;
                commit_geom_op(op, "POLAR \xC3\x97" + std::to_string(op_count_));
            }
            return;

        default:
            return;
    }
}

void App::geom_enter() {
    const bool have_number = !numbuf_.empty();
    const double typed = have_number ? std::atof(numbuf_.c_str()) : 0.0;
    const double v = typed * (double)unit_scale(); // lengths in document units
    numbuf_.clear();

    switch (cmd_) {
        case Cmd::Chamfer: {
            if (!have_number || v <= 0.0) {
                hint_ = "CHAMFER: DISTANCE MUST BE > 0";
                return;
            }
            geom::ChamferEdges op;
            op.edges = sel_;
            op.distance = v;
            commit_geom_op(op, "CHAMFER " + fmt_val(v, unit_scale(), unit_label()));
            return;
        }

        case Cmd::Hole:
            if (cmd_stage_ == 1) {
                if (!have_number || v <= 0.0) {
                    hint_ = "HOLE: DIAMETER MUST BE > 0";
                    return;
                }
                op_dval_[0] = v;
                cmd_stage_ = 2;
                hint_ = std::string("HOLE: DEPTH ") + unit_label() +
                        " + ENTER (ENTER = THROUGH)";
            } else if (cmd_stage_ == 2) {
                if (have_number && v <= 0.0) {
                    hint_ = "HOLE: DEPTH MUST BE > 0";
                    return;
                }
                geom::Hole op;
                op.frame = PlaneFrame::from_normal(op_origin_, op_normal_);
                op.diameter = op_dval_[0];
                op.through = !have_number;
                op.depth = have_number ? v : 0.0;
                if (op_face_ < emesh_.faces.size())
                    op.targets = {emesh_.faces[op_face_].solid};
                commit_geom_op(op, "HOLE \xC3\x98" +
                                       fmt_val(op.diameter, unit_scale(), unit_label()));
            }
            return;

        case Cmd::Inset:
            if (cmd_stage_ == 1) {
                if (v < 0.0) {
                    hint_ = "INSET: WIDTH MUST BE >= 0";
                    return;
                }
                op_dval_[0] = v;
                cmd_stage_ = 2;
                hint_ = std::string("INSET: DEPTH ") + unit_label() +
                        " + ENTER (+ RAISE / - SINK)";
            } else if (cmd_stage_ == 2) {
                if (!have_number || v == 0.0) {
                    hint_ = "INSET: DEPTH MUST BE NON-ZERO";
                    return;
                }
                if (op_face_ >= emesh_.faces.size()) {
                    hint_ = "INSET: FACE IS GONE";
                    cancel_command(false);
                    return;
                }
                PlaneFrame frame;
                geom::Profile prof = geom::face_profile(emesh_, op_face_, &frame);
                if (prof.empty()) {
                    hint_ = "INSET: FACE BOUNDARY NOT EXTRACTABLE";
                    cancel_command(false);
                    return;
                }
                if (op_dval_[0] > 0.0) {
                    prof = geom::offset(prof, -op_dval_[0]);
                    if (prof.empty()) {
                        hint_ = "INSET: WIDTH SWALLOWS THE FACE";
                        return;
                    }
                }
                const uint32_t body = emesh_.faces[op_face_].solid;
                if (v > 0.0) {
                    geom::ExtrudeProfile op;
                    op.profile = std::move(prof);
                    op.frame = frame;
                    op.distance = v;
                    op.mode = geom::BoolMode::Add;
                    op.targets = {body};
                    commit_geom_op(op, "BOSS " + fmt_val(v, unit_scale(), unit_label()));
                } else {
                    geom::Pocket op;
                    op.profile = std::move(prof);
                    op.frame = frame;
                    op.depth = -v;
                    op.targets = {body};
                    commit_geom_op(op,
                                   "POCKET " + fmt_val(-v, unit_scale(), unit_label()));
                }
            }
            return;

        case Cmd::LinPattern:
        case Cmd::CircPattern:
            if (cmd_stage_ == 0) {
                const int count = have_number ? (int)(typed + 0.5) : 0;
                if (count < 2 || count > 1000) {
                    hint_ = "PATTERN: COUNT MUST BE 2..1000";
                    return;
                }
                op_count_ = (uint32_t)count;
                cmd_stage_ = 1;
                hint_ = cmd_ == Cmd::LinPattern ? "ARRAY: CLICK BASE POINT"
                                                : "POLAR: CLICK AXIS POINT (WORLD Z)";
            }
            return;

        default:
            return;
    }
}

} // namespace photon
