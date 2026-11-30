#pragma once
// The Carbon document: an ordered timeline of features over exact bodies
// (GEOMETRY.md "Exact modeling core"). This is the source of truth for an
// exact document. Bodies, meshes, edges and everything the viewport shows
// are derived by replaying it (cad/model.hpp).
//
// Two traditions meet here, deliberately in one list:
//   * Fusion: sketches with solved relations, features with typed and
//     named parameters, a rollback marker, edit-anything-later replay.
//   * Rhino: free 3D NURBS curves and surfaces, direct moves and booleans.
//     A direct edit is still a timeline step, so nothing ever "detaches".
//
// Pure data: no kernel types, no UI. Numbers are Exprs in canonical units
// (mm, degrees). Faces and edges are referenced by stable topological names
// that the evaluator derives from feature history, plus a point hint used
// only to choose between pieces when a name has split.
#include "expr.hpp"

#include "../geom/profile.hpp"
#include "../materials.hpp"
#include "../sketch/sketch.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <variant>
#include <vector>

namespace photon::cad {

constexpr uint32_t kNone = 0xffffffffu;

// A body is named by the feature that made it and a piece index (a split, a
// pattern or a mirror makes several). Never a raw index into a body list.
struct BodyKey {
    uint32_t feature = 0;
    uint32_t piece = 0;
    bool valid() const { return feature != 0; }
    friend bool operator==(const BodyKey&, const BodyKey&) = default;
    friend bool operator<(const BodyKey& a, const BodyKey& b) {
        return a.feature != b.feature ? a.feature < b.feature : a.piece < b.piece;
    }
};
std::string body_label(BodyKey k); // "B3", "B3.1"
bool parse_body_label(const std::string& s, BodyKey* out);

// --- topological references ---------------------------------------------
struct FaceRef {
    BodyKey body;
    std::string name;          // "F3.side.L2", "F5.fillet.F3.end|F3.side.L1"
    glm::dvec3 point{0.0};     // a point on the face when it was picked
    glm::dvec3 normal{0.0};
    friend bool operator==(const FaceRef&, const FaceRef&) = default;
};

struct EdgeRef {
    BodyKey body;
    std::string name;          // "<face>|<face>" sorted, "#k" when repeated
    glm::dvec3 point{0.0};     // a point on the edge when it was picked
    friend bool operator==(const EdgeRef&, const EdgeRef&) = default;
};

// Numeric values of every enum below are part of the .carbon contract:
// append only.
enum class PlaneKind : uint32_t { XY = 0, XZ = 1, YZ = 2, Face = 3, Fixed = 4 };
struct PlaneRef {
    PlaneKind kind = PlaneKind::XY;
    FaceRef face;              // Face: a planar face; its plane follows edits
    geom::PlaneFrame fixed;    // Fixed: captured numbers
    Expr offset;               // along the resolved normal
    bool flip = false;         // reverse the resolved normal
};

enum class AxisKind : uint32_t { X = 0, Y = 1, Z = 2, SketchLine = 3, Edge = 4, Fixed = 5 };
struct AxisRef {
    AxisKind kind = AxisKind::Z;
    uint32_t sketch = 0;       // SketchLine: the sketch feature
    uint32_t entity = 0;       //             and its line entity
    EdgeRef edge;              // Edge: a straight or circular edge
    glm::dvec3 origin{0.0};    // Fixed
    glm::dvec3 dir{0.0, 0.0, 1.0};
    bool flip = false;
};

// Regions of one sketch. With no picks, every region that lies inside an odd
// number of closed loops (a plate with holes). Picks name regions by a point
// inside them, in sketch-plane millimetres.
struct ProfileRef {
    uint32_t sketch = 0;
    std::vector<glm::dvec2> picks;
};

// A curve input for sweeps, rails and surfaces: a curve feature, one chain
// of a sketch (the chain through `entity`, or the first chain when 0), or
// edges of a body.
struct CurveRef {
    uint32_t feature = 0;
    uint32_t entity = 0;
    std::vector<EdgeRef> edges;
};

enum class Op : uint32_t { NewBody = 0, Join = 1, Cut = 2, Intersect = 3 };
const char* op_word(Op op); // "NEW BODY", "JOIN", "CUT", "INTERSECT"

// --- features --------------------------------------------------------------
struct SketchF {
    PlaneRef plane;
    sketch::Sketch sketch;
    // Closed loops the solver does not own (Offset / Trim results), in the
    // same plane coordinates. Exact lines between their points.
    std::vector<std::vector<glm::dvec2>> fixed_loops;
};

enum class Extent : uint32_t { Distance = 0, Symmetric = 1, TwoSides = 2, Through = 3 };
const char* extent_word(Extent e);

struct ExtrudeF {
    ProfileRef profile;
    Extent extent = Extent::Distance;
    Expr distance{10.0};       // signed along the sketch normal
    Expr distance2{0.0};       // TwoSides: the other way
    Expr taper{0.0};           // degrees, positive narrows
    Op op = Op::NewBody;
    std::vector<BodyKey> targets; // Join/Cut/Intersect; empty = every body it meets
};

struct RevolveF {
    ProfileRef profile;
    AxisRef axis;
    Expr angle{360.0};
    bool symmetric = false;
    Op op = Op::NewBody;
    std::vector<BodyKey> targets;
};

struct SweepF {
    ProfileRef profile;
    CurveRef path;
    Op op = Op::NewBody;
    std::vector<BodyKey> targets;
};

struct LoftF {
    std::vector<ProfileRef> sections; // two or more, in order
    bool ruled = false;
    Op op = Op::NewBody;
    std::vector<BodyKey> targets;
};

struct FilletF {
    std::vector<EdgeRef> edges;
    Expr radius{1.0};
};

struct ChamferF {
    std::vector<EdgeRef> edges;
    Expr distance{1.0};
};

struct ShellF {
    BodyKey body;
    std::vector<FaceRef> faces; // removed (opened); none = hollow closed body
    Expr thickness{1.0};
    bool outward = false;
};

struct DraftF {
    std::vector<FaceRef> faces;
    PlaneRef neutral;           // pull direction = its normal
    Expr angle{3.0};
};

enum class HoleHead : uint32_t { Simple = 0, Counterbore = 1, Countersink = 2 };
struct HoleF {
    FaceRef face;               // a planar face; the hole drills along -normal
    std::vector<glm::dvec3> points; // centres, projected onto the face at replay
    Expr diameter{5.0};
    Expr depth{10.0};
    bool through = true;
    HoleHead head = HoleHead::Simple;
    Expr head_diameter{9.0};
    Expr head_depth{3.0};
    Expr head_angle{90.0};
    std::string thread;         // "M5x0.8": a recorded designation (cosmetic)
};

struct CombineF {
    BodyKey target;
    std::vector<BodyKey> tools;
    Op op = Op::Join;           // Join / Cut / Intersect
    bool keep_tools = false;
};

struct MirrorF {
    std::vector<BodyKey> bodies;
    PlaneRef plane;
    bool join = false;          // fuse each copy with its original
};

enum class PatternKind : uint32_t { Linear = 0, Circular = 1 };
struct PatternF {
    std::vector<BodyKey> bodies;
    PatternKind kind = PatternKind::Linear;
    glm::dvec3 direction{1.0, 0.0, 0.0}; // Linear
    Expr spacing{20.0};
    Expr count{3.0};            // total, including the original
    AxisRef axis;               // Circular
    Expr angle{360.0};          // Circular: total sweep (360 spreads evenly)
    bool join = false;
};

// Rhino-style direct transform, recorded: the gumball and M/R/S commit here.
struct MoveF {
    std::vector<BodyKey> bodies;
    glm::dmat4 matrix{1.0};
    bool copy = false;
};

struct SplitF {
    BodyKey body;
    PlaneRef plane;
};

// Remove faces and heal the gap (Fusion "Delete", the imported-part fixer).
struct DeleteFaceF {
    std::vector<FaceRef> faces;
};

// Push or pull a planar face along its normal.
struct PressPullF {
    FaceRef face;
    Expr distance{1.0};
};

enum class PrimitiveKind : uint32_t { Box = 0, Cylinder = 1, Sphere = 2, Cone = 3, Torus = 4 };
const char* primitive_word(PrimitiveKind k);
struct PrimitiveF {
    PrimitiveKind kind = PrimitiveKind::Box;
    geom::PlaneFrame frame;     // base corner/centre and orientation
    // Box: x, y, z. Cylinder: diameter, height. Sphere: diameter.
    // Cone: base diameter, height, top diameter. Torus: ring diameter, tube diameter.
    Expr a{10.0}, b{10.0}, c{10.0};
    Op op = Op::NewBody;
    std::vector<BodyKey> targets;
};

struct DeleteBodyF {
    std::vector<BodyKey> bodies;
};

// Exact bodies brought in from STEP/IGES/BREP, stored in the document as
// OpenCASCADE BREP text so the file stands alone.
struct ImportF {
    std::string source;         // where it came from (provenance only)
    std::string brep;
    // A mesh (OBJ, STL, PLY, FBX, ...): faces that carry only a triangulation,
    // one per object or material group of the file, each its own body. They
    // move, hide and export like any body; the kernel cannot cut them.
    bool mesh = false;
};

enum class CurveKind : uint32_t {
    Interpolate = 0, ControlPoints = 1, Polyline = 2, Circle = 3, Arc = 4, Helix = 5
};
const char* curve_word(CurveKind k);
struct CurveF {
    CurveKind kind = CurveKind::Interpolate;
    std::vector<glm::dvec3> points; // Arc: start, through, end
    bool closed = false;
    int degree = 3;
    geom::PlaneFrame frame;     // Circle / Helix placement
    Expr radius{10.0};
    Expr pitch{5.0};            // Helix
    Expr turns{4.0};
};

enum class SurfaceKind : uint32_t {
    Loft = 0, Sweep1 = 1, Sweep2 = 2, Revolve = 3, Extrude = 4, Planar = 5,
    Patch = 6, EdgeSurface = 7, Offset = 8
};
const char* surface_word(SurfaceKind k);
struct SurfaceF {
    SurfaceKind kind = SurfaceKind::Loft;
    std::vector<CurveRef> curves; // sections / profiles / boundary
    std::vector<CurveRef> rails;  // Sweep1: one, Sweep2: two
    AxisRef axis;                 // Revolve
    Expr angle{360.0};
    Expr distance{10.0};          // Extrude / Offset
    glm::dvec3 direction{0.0, 0.0, 1.0}; // Extrude
    BodyKey body;                 // Offset: the surface body
    bool ruled = false;
};

// Sew surfaces into one polysurface; a closed result becomes a solid.
struct JoinF {
    std::vector<BodyKey> bodies;
};

// Close planar openings of a polysurface with flat faces (Rhino Cap).
struct CapF {
    std::vector<BodyKey> bodies;
};

// Give a surface body thickness (Fusion Thicken).
struct ThickenF {
    BodyKey body;
    Expr thickness{2.0};
    bool both = false;
};

using FeatureData =
    std::variant<SketchF, ExtrudeF, RevolveF, SweepF, LoftF, FilletF, ChamferF, ShellF,
                 DraftF, HoleF, CombineF, MirrorF, PatternF, MoveF, SplitF, DeleteFaceF,
                 PressPullF, PrimitiveF, DeleteBodyF, ImportF, CurveF, SurfaceF, JoinF,
                 CapF, ThickenF>;

const char* kind_word(const FeatureData& d); // "EXTRUDE", "FILLET", ...
const char* kind_key(const FeatureData& d);  // "extrude", "fillet", ... (file key)

struct Feature {
    uint32_t id = 0;
    std::string name;           // "Extrude3"; renameable
    bool suppressed = false;
    FeatureData data;
};

// Organization and appearance that is not geometry: never replayed.
struct BodyStyle {
    BodyKey body;
    std::string name;
    int material = -1;          // materials.hpp preset; >= kMaterialCount: Document::materials; -1 default
    bool hidden = false;
};

struct Document {
    std::string name;
    // Materials that came in with imported files (an OBJ's MTL), read-only:
    // BodyStyle::material ids from kMaterialCount up index this table.
    std::vector<ImportedMaterial> materials;
    int units = 0;              // 0 mm, 1 in, 2 m: display and bare numbers
    std::vector<Parameter> params;
    std::vector<Feature> features;
    // Features before this index are evaluated (the rollback marker). Equal
    // to features.size() when the marker is at the end.
    size_t marker = 0;
    uint32_t next_id = 1;
    std::vector<BodyStyle> styles;

    double unit_mm() const { return units == 1 ? 25.4 : (units == 2 ? 1000.0 : 1.0); }
    bool empty() const { return features.empty(); }
    bool at_end() const { return marker >= features.size(); }

    const Feature* feature(uint32_t id) const;
    Feature* feature(uint32_t id);
    int index_of(uint32_t id) const; // -1 when absent

    // Insert at the marker (after the last active feature), give it an id
    // and a name ("Fillet4"), and move the marker past it. Returns the id.
    uint32_t add(Feature f);
    // Remove a feature. Refused while another active feature refers to it.
    bool remove(uint32_t id, std::string* error = nullptr);
    // Features (anywhere in the list) whose inputs name feature `id`'s
    // sketch, curve or bodies.
    std::vector<uint32_t> dependents(uint32_t id) const;

    const BodyStyle* style(BodyKey b) const;
    BodyStyle& style_for(BodyKey b); // creates on demand

    const Parameter* param(const std::string& name) const;
};

// Visit every Expr of a feature with what it measures and a short label
// ("distance", "radius"); the editor builds its fields from this.
void for_each_expr(FeatureData& d, const std::function<void(Expr&, Dim, const char*)>& fn);
void for_each_expr(const FeatureData& d,
                   const std::function<void(const Expr&, Dim, const char*)>& fn);

// Resolve parameters, then every Expr of every feature. Per-feature failures
// land in `feature_errors` (feature id -> message) and do not stop the rest;
// a parameter table failure returns false.
bool resolve(Document* doc, std::vector<std::pair<uint32_t, std::string>>* feature_errors,
             std::string* error = nullptr);

// Body keys a feature consumes as inputs (targets, tools, bodies, refs).
std::vector<BodyKey> input_bodies(const FeatureData& d);
// Sketch / curve features a feature reads.
std::vector<uint32_t> input_features(const FeatureData& d);

} // namespace photon::cad
