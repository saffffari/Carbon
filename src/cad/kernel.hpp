#pragma once
// Internal to the exact kernel adapter. The only header in Carbon that names
// OpenCASCADE types; included by src/cad/kernel_*.cpp and nothing else.
#include "model.hpp"

#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListOfShape.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax1.hxx>
#include <gp_Pln.hxx>

#include <functional>
#include <map>
#include <string>
#include <vector>

class BRepBuilderAPI_MakeShape;
class BRepTools_History;

namespace photon::cad::kernel {

// An exact body plus the stable name of each of its faces, aligned with
// TopExp::MapShapes(shape, TopAbs_FACE) order.
struct Body {
    BodyKey key;
    TopoDS_Shape shape;
    std::vector<std::string> face_names;
    BodyKind kind = BodyKind::Solid;
    uint32_t created_by = 0;
    uint32_t modified_by = 0;
};

// An edge of a sketch or curve with the label it is known by ("L3",
// "C1", "S2.0", "A4" arc, "N5" spline, "X0.4").
struct LabeledEdge {
    TopoDS_Edge edge;
    std::string label;
};

struct SketchGeo {
    geom::PlaneFrame frame;
    std::vector<LabeledEdge> edges;        // profile edges (not construction)
    std::vector<LabeledEdge> construction; // reference-only edges
    std::vector<std::vector<glm::dvec3>> outline; // for display
};

struct State {
    std::vector<Body> bodies;
    std::map<uint32_t, SketchGeo> sketches;      // by sketch feature id
    std::map<uint32_t, TopoDS_Wire> curves;      // curve features (3D wires)

    Body* body(BodyKey k);
    const Body* body(BodyKey k) const;
};

// --- failures -----------------------------------------------------------------
// Thrown by feature code with a short status text; the evaluator catches it
// and records the feature as failed without touching the state.
struct Refusal {
    std::string message;
    std::string detail;
};
[[noreturn]] void refuse(const std::string& message, const std::string& detail = {});

// --- small conversions -----------------------------------------------------------
gp_Pnt pnt(const glm::dvec3& v);
gp_Dir dir(const glm::dvec3& v);
gp_Vec vec(const glm::dvec3& v);
glm::dvec3 v3(const gp_Pnt& p);
glm::dvec3 v3(const gp_Dir& d);
glm::dvec3 v3(const gp_Vec& d);
gp_Ax2 ax2(const geom::PlaneFrame& f);
gp_Pln pln(const geom::PlaneFrame& f);

// --- naming (kernel_naming.cpp) ----------------------------------------------
// History of one algorithm step, as the remapper needs it.
struct History {
    std::function<const TopTools_ListOfShape&(const TopoDS_Shape&)> modified;
    std::function<const TopTools_ListOfShape&(const TopoDS_Shape&)> generated;
    std::function<bool(const TopoDS_Shape&)> deleted;
};
History history_of(BRepBuilderAPI_MakeShape& maker);
History history_of(const BRepTools_History& h);

// A named input of an algorithm: its shape and face names.
struct Named {
    TopoDS_Shape shape;
    std::vector<std::string> names; // aligned with MapShapes(FACE) of shape
};
Named named(const Body& b);

// Names for every face of `result`. Faces that come from a named input face
// keep its name (a face that split gets "#k" pieces ordered by position;
// merged faces keep the oldest name); faces that do not are named by
// `generated` (may return "") and finally "<fallback>.<k>".
std::vector<std::string> remap(const std::vector<Named>& inputs, const TopoDS_Shape& result,
                               const History& h,
                               const std::function<std::string(const TopoDS_Shape&)>& generated,
                               const std::string& fallback);

// Faces of a shape in MapShapes order.
void face_map(const TopoDS_Shape& s, TopTools_IndexedMapOfShape* out);
// Names of every edge of a body ("A|B", "#k" for repeats), in MapShapes order.
std::vector<std::string> edge_names(const Body& b, TopTools_IndexedMapOfShape* edges = nullptr);
// Resolve references against a body (index into its face / edge map, -1 when gone).
int resolve_face(const Body& b, const FaceRef& ref);
int resolve_edge(const Body& b, const EdgeRef& ref);
// Order names: the oldest feature first, then text.
bool older_name(const std::string& a, const std::string& b);
// A deterministic position key for ordering split pieces.
glm::dvec3 shape_center(const TopoDS_Shape& s);
// Shapes of the result made unique with "#k" when names repeat.
void make_unique(std::vector<std::string>* names, const TopTools_IndexedMapOfShape& faces);

// --- sketches, planes, axes, curves (kernel_sketch.cpp) ------------------------
bool resolve_plane(const State& st, const PlaneRef& ref, geom::PlaneFrame* out, std::string* error);
geom::PlaneFrame origin_frame(PlaneKind k);
// The sketch frame for a plane through `origin` with normal `n`: on faces
// that point along a world axis it matches the origin plane (a top face
// sketches like XY), elsewhere x runs level and y climbs the face.
geom::PlaneFrame face_frame(const glm::dvec3& origin, const glm::dvec3& n);
SketchGeo build_sketch(const State& st, const SketchF& sk);
// Faces of a profile in the sketch plane, with the label of every edge.
struct ProfileFaces {
    std::vector<TopoDS_Face> faces;
    std::vector<std::pair<TopoDS_Shape, std::string>> edge_labels; // edge -> label
    std::vector<std::string> region_tags;                          // per face
    geom::PlaneFrame frame;
};
ProfileFaces profile_faces(const State& st, const ProfileRef& ref);
gp_Ax1 resolve_axis(const State& st, const AxisRef& ref);
// A wire for a curve reference (curve feature, sketch chain or body edges).
TopoDS_Wire curve_wire(const State& st, const CurveRef& ref, std::vector<LabeledEdge>* labels = nullptr);
TopoDS_Wire build_curve(const CurveF& c);
std::string label_of(const std::vector<std::pair<TopoDS_Shape, std::string>>& labels,
                     const TopoDS_Shape& edge);

// --- features (kernel_features.cpp) ------------------------------------------
// Evaluate one feature on `st` in place; throws Refusal on failure (the
// caller restores the state). Returns the bodies it created or changed.
std::vector<BodyKey> apply(State* st, const Feature& f);

// Mandatory validation of a solid result; refuses with `what` when invalid.
TopoDS_Shape checked(const TopoDS_Shape& s, const char* what);
// Fuse / cut / common with history-tracked names. `target` keeps its key.
Body boolean(const Body& target, const std::vector<Named>& tools, Op op, uint32_t feature,
             bool unify = true);
// Split a shape into its solids (or shells/faces for surfaces), ordered by position.
std::vector<TopoDS_Shape> pieces(const TopoDS_Shape& s);

} // namespace photon::cad::kernel
