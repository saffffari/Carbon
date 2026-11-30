#pragma once
// Rail handles (ALUFRAME.md "Handles"): the pure rules behind grabbing a
// rail by an end (stretch it along its own axis) or by its body (slide it
// along that axis and across the plane it was laid in), on the rail grid,
// with magnetic targets. The app turns the pointer into a raw length or
// offset, asks these functions where it lands, previews that on the GPU, and
// on release commits the plan of plan_rail_edit as one undo step. Nothing
// here touches a mesh or the screen; tolerances arrive in millimetres.
#include "doc.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <string>
#include <vector>

namespace photon::alu {

// --- the rail grid -------------------------------------------------------------
// item's modular dimension of a profile line: Line 5 20 mm, Line 6 30,
// Line 8 40, Line 10 50, Line 12 60; an unknown line falls back to the
// smaller section side.
double line_module_mm(const AluProfileSpec& spec);
// The lattice a rail of this profile lives on: half the module (Line 8:
// 20 mm). A rail's centre line, its faces and its slot centre lines are all
// whole half-modules apart, so rails laid side by side, butted end-on-face or
// stacked stay on one lattice, and the cut lengths between them are
// multiples of it. On the full module (40) a butted rail's end would sit
// half a step off.
double rail_pitch_mm(const AluProfileSpec& spec);
inline double quantize(double v, double step) {
    return step > 0.0 ? std::round(v / step) * step : v;
}

// --- a rail record as geometry ------------------------------------------------------
glm::dvec3 rail_end_point(const AluRail& r, int end); // end-face centre: 0 start, 1 end
glm::dvec3 rail_mid_point(const AluRail& r);

// A rail as an oriented box: centre, unit axes (along the rail, section x,
// section y) and half sizes.
struct RailBox {
    glm::dvec3 c{0.0}, u{0.0, 0.0, 1.0}, x{1.0, 0.0, 0.0}, y{0.0, 1.0, 0.0};
    double hl = 0.0, hw = 0.0, hh = 0.0;
};
RailBox rail_box(const AluRail& r, const AluProfileSpec& spec);
void box_extent(const RailBox& b, const glm::dvec3& unit_dir, double* lo, double* hi);
// True when the boxes interpenetrate deeper than `slack`; faces that touch do not.
bool boxes_overlap(const RailBox& a, const RailBox& b, double slack = 0.5);

// The plane a body handle slides the rail in, for a pointer ray along
// `view_dir`: the rail's axis (d1) and the direction across it (d2) in the
// plane it was laid in. A horizontal rail slides on its horizontal plane,
// unless that plane is seen edge-on, then in the upright plane through its
// axis; an upright rail in whichever upright plane faces the viewer. A rail
// seen end-on slides across in both section directions (d1, d2 = section x,
// y; n = its axis). d1 and d2 point the positive way of their largest
// component, so a readout's sign is a world direction.
void rail_slide_plane(const AluRail& r, const glm::dvec3& view_dir, glm::dvec3* d1,
                      glm::dvec3* d2, glm::dvec3* n);

// The edited record: end `end` moved so the rail is `length` long (the other
// end stays where it is), or the whole rail moved by `delta`.
AluRail rail_with_length(const AluRail& r, int end, double length);
AluRail rail_moved(const AluRail& r, const glm::dvec3& delta);

// --- magnetic targets -----------------------------------------------------------------
// What a dragged rail lines up with. The words are the snap ladder's (END,
// MID, FACE, TRACK, GRID from src/snap.*) plus three that only rails have:
// JOINT (an end lands on a face and makes a butt joint), SLOT (a centre line
// lands on the centre line of a T-slot) and RECT (a length equal to the
// parallel rail opposite, which closes a rectangle).
enum class RailSnapKind { None, Grid, End, Mid, Joint, Face, Slot, Rect, Track };
const char* rail_snap_name(RailSnapKind kind);

struct RailSnap {
    RailSnapKind kind = RailSnapKind::None;
    double value = 0.0;   // end drag: the resulting length; slide: the offset along the direction
    uint32_t rail = 0;    // the rail it lines up with (0: the grid, or nothing)
    glm::dvec3 at{0.0};   // a point on that rail's feature (where the glyph's line points)
    glm::dvec3 mine{0.0}; // where the moving rail's feature lands (the glyph)
};

// Where the end `end` of `moving` (a record of doc's rail with the same id,
// possibly already offset) can land when stretched along its axis: flush
// with another rail's end (END) or middle (MID); butted on a face it runs
// into (JOINT, or FACE when the end touches the face off its joint
// footprint); on the centre line of a slot of a rail it rests on (SLOT);
// flush with a face of a rail it rests on (TRACK); and the length of each
// parallel rail beside it (RECT). `value` is the length; nothing shorter than
// 10 mm.
std::vector<RailSnap> rail_end_targets(const AluDoc& doc, const AluCatalog& cat,
                                       const AluRail& moving, int end);
// Every offset along unit `dir` (the rail's axis, or one across it) that
// lines `moving` up with another rail: ends flush (END), middles (MID), its
// end on another's face or another's end on its face (JOINT, FACE), side
// against side (FACE), its centre line on a slot (SLOT), faces or centre
// lines in line (TRACK).
std::vector<RailSnap> rail_slide_targets(const AluDoc& doc, const AluCatalog& cat,
                                         const AluRail& moving, const glm::dvec3& dir);

// The drag rule. The target nearest `raw` within `tol` that does not push
// the rail into another one wins (equal distances: JOINT, END, FACE, SLOT,
// MID, RECT, TRACK); without one the rail grid takes it: a length becomes a
// whole number of pitches (at least one), a slide puts the rail's start plane
// (along its axis) or centre line (across it) on the world lattice. `free`
// (Alt held) returns raw untouched, kind None.
RailSnap pick_end_snap(const AluDoc& doc, const AluCatalog& cat, const AluRail& moving, int end,
                       const std::vector<RailSnap>& targets, double raw_length, double tol,
                       bool free);
RailSnap pick_slide_snap(const AluDoc& doc, const AluCatalog& cat, const AluRail& moving,
                         const glm::dvec3& dir, const std::vector<RailSnap>& targets, double raw,
                         double tol, bool free);

// --- connectors and mounts follow --------------------------------------------------------
glm::dmat4 placement_matrix(const AluPlacement& p); // columns x, y, z, origin of p.plane()
// The motion that carries a rail's solid from record `from` to record `to`:
// the change of frame plus the stretch along its own axis.
glm::dmat4 rail_motion(const AluRail& from, const AluRail& to);

struct FollowReport {
    std::vector<uint32_t> moved;    // connectors re-placed: end parts, re-seated brackets
    std::vector<uint32_t> unseated; // brackets removed: their joint is gone
    std::vector<uint32_t> riding;   // mounts whose part moves with its rail
    std::vector<uint32_t> released; // mounts released: the seat is no longer on the rail
};
// `doc` already holds the edited rails; `before` is the same document before
// the edit. Every connector and mount that depends on a rail that changed is
// brought back in line: an end part (cap, cube, foot) re-places on its end;
// an angle set whose joint still holds re-seats on it, its leg on the same
// side; one whose joint is gone is removed (JOINT GONE — BRACKET UNSEATED);
// a mount rides a rail that moved without changing length, keeps its place
// when the rail changed length and the seat is still on it, and is released
// otherwise (its part stays where it is).
FollowReport follow_rails(AluDoc* doc, const AluDoc& before, const AluCatalog& cat);

// What the solids of record `id` (a rail, connector or mount) must do so the
// mesh matches the edited records: move by `matrix`, or go (`erase`).
struct BodyMotion {
    uint32_t id = 0;
    glm::dmat4 matrix{1.0};
    bool erase = false;
};
struct RailEditPlan {
    AluDoc after;
    std::vector<BodyMotion> motions; // rails first, then connectors and mounts, erases last
    FollowReport follow;
};
// The record edit path of every rail edit (a handle drag, a retyped length,
// GAP): `edited` replaces rails by id, follow_rails brings their dependents
// along, and `motions` says what each solid does. `before` is untouched: it
// is the undo snapshot. False (with `why` in status words) when an edited
// rail is unknown, shorter than 10 mm, or of an unknown profile.
bool plan_rail_edit(const AluDoc& before, const AluCatalog& cat,
                    const std::vector<AluRail>& edited, RailEditPlan* out, std::string* why);

} // namespace photon::alu
