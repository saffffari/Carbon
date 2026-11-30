#pragma once
// Evaluated exact model (GEOMETRY.md "Exact modeling core").
//
// evaluate() replays a resolved Document through the exact B-rep kernel
// (OpenCASCADE, isolated in src/cad/kernel_*.cpp) and returns an immutable
// Model: bodies with exact faces and edges, each face carrying the stable
// topological name later features refer to. Everything the viewport draws
// is derived from it with tessellate().
//
// No kernel type appears in this header; Model shares its state through a
// pimpl so it can be copied freely and kept on the undo stack.
#include "document.hpp"

#include "../edit_mesh.hpp"

#include <memory>
#include <string>
#include <vector>

namespace photon::cad {

// False when Carbon was built without OpenCASCADE: exact documents cannot be
// evaluated and every call below reports that.
bool kernel_available();

enum class BodyKind : uint8_t { Solid = 0, Surface = 1 };

struct BodyInfo {
    BodyKey key;
    std::string name;            // style name, or "Body3"
    BodyKind kind = BodyKind::Solid;
    uint32_t created_by = 0;     // feature ids
    uint32_t modified_by = 0;
    uint32_t faces = 0, edges = 0;
    double volume = 0.0;         // mm^3 (solids)
    double area = 0.0;           // mm^2
    glm::dvec3 centroid{0.0};
    glm::dvec3 bmin{0.0}, bmax{0.0};
    bool closed = false;         // a closed, valid solid
};

enum class FeatureState : uint8_t { Ok = 0, Failed = 1, Suppressed = 2, RolledBack = 3 };

struct FeatureResult {
    uint32_t feature = 0;
    FeatureState state = FeatureState::Ok;
    std::string message;         // short status text ("EDGE IS GONE")
    std::string detail;          // diagnostics for logs and tests
    double ms = 0.0;
    std::vector<BodyKey> bodies; // bodies this feature created or changed
};

enum class SurfaceType : uint8_t { Plane, Cylinder, Cone, Sphere, Torus, BSpline, Other };
enum class CurveType : uint8_t { Line, Circle, Ellipse, BSpline, Other };

struct FaceInfo {
    BodyKey body;
    uint32_t index = 0;          // face index within the body
    std::string name;
    SurfaceType type = SurfaceType::Other;
    geom::PlaneFrame frame;      // Plane: outward normal as z, origin at the projected world origin
    glm::dvec3 axis_origin{0.0}, axis_dir{0.0}; // Cylinder / Cone / Sphere centre
    double radius = 0.0;
    double area = 0.0;
    glm::dvec3 center{0.0};      // area centroid
};

struct EdgeInfo {
    BodyKey body;
    uint32_t index = 0;
    std::string name;
    CurveType type = CurveType::Other;
    glm::dvec3 a{0.0}, b{0.0};   // ends
    glm::dvec3 center{0.0}, axis{0.0}; // Circle
    double radius = 0.0;
    double length = 0.0;
    glm::dvec3 mid{0.0};
};

// What the viewport draws. One EditMesh solid per body (solid id = body
// index), one EditMesh logical face per exact face (EditMesh::Face::seed =
// global face index into face_body / face_local).
struct Tessellation {
    EditMesh mesh;
    std::vector<uint32_t> face_body;   // global face -> body index
    std::vector<uint32_t> face_local;  // global face -> face index in its body
    // Exact edges as polylines (crisp display, independent of triangles).
    struct Line {
        uint32_t body = 0, edge = 0;
        std::vector<glm::vec3> pts;
    };
    std::vector<Line> edges;
    // Curve features (wires that are not bodies) and sketch outlines.
    struct Curve {
        uint32_t feature = 0;
        std::vector<glm::vec3> pts;
    };
    std::vector<Curve> curves;
    double ms = 0.0;
};

// A point worth snapping to on the exact bodies: a B-rep vertex, the true
// midpoint of an edge, the centre of a circular or elliptical edge, a quadrant
// of a circle, or the area centroid of a planar face.
struct SnapPoint {
    enum Kind : uint8_t { Vertex, Mid, Center, Quadrant, FaceCenter };
    Kind kind = Vertex;
    glm::dvec3 p{0.0};
    uint32_t body = 0; // index into Model::bodies()
};

class Model {
public:
    struct Impl;

    Model();
    bool empty() const;
    const std::vector<BodyInfo>& bodies() const;
    int body_index(BodyKey k) const; // -1 when absent

    // --- faces and edges ---------------------------------------------------
    uint32_t face_count(uint32_t body) const;
    std::string face_name(uint32_t body, uint32_t face) const;
    bool face_info(uint32_t body, uint32_t face, FaceInfo* out) const;
    // A reference that will find this face again on replay.
    FaceRef face_ref(uint32_t body, uint32_t face, const glm::dvec3& point) const;
    // Resolve a stored reference to a face index of `body` (-1 when gone).
    int find_face(const FaceRef& ref, uint32_t* body = nullptr) const;

    uint32_t edge_count(uint32_t body) const;
    std::string edge_name(uint32_t body, uint32_t edge) const;
    bool edge_info(uint32_t body, uint32_t edge, EdgeInfo* out) const;
    // The edge shared by faces a and b of `body` nearest to `hint`.
    int edge_between(uint32_t body, uint32_t face_a, uint32_t face_b, const glm::dvec3& hint) const;
    EdgeRef edge_ref(uint32_t body, uint32_t edge, const glm::dvec3& point) const;
    int find_edge(const EdgeRef& ref, uint32_t* body = nullptr) const;

    // --- sketches and curves ------------------------------------------------
    // Resolved plane of a sketch feature that has been evaluated.
    bool sketch_frame(uint32_t sketch_feature, geom::PlaneFrame* out) const;
    // A plane reference resolved against this model (for sketch-on-face).
    bool resolve_plane(const PlaneRef& ref, geom::PlaneFrame* out, std::string* error = nullptr) const;

    // --- derived output ---------------------------------------------------------
    // quality 1 = viewport default; higher is finer.
    Tessellation tessellate(double quality = 1.0) const;
    // Snap points of every body (see SnapPoint).
    std::vector<SnapPoint> snap_points() const;
    // Exact export of every body (or only `only`). STEP AP214, millimetres.
    bool export_step(const std::string& path, const std::vector<BodyKey>& only = {},
                     std::string* error = nullptr) const;
    bool export_iges(const std::string& path, const std::vector<BodyKey>& only = {},
                     std::string* error = nullptr) const;
    bool export_brep(const std::string& path, const std::vector<BodyKey>& only = {},
                     std::string* error = nullptr) const;
    // Mesh export from the exact bodies at export quality.
    bool export_stl(const std::string& path, const std::vector<BodyKey>& only = {},
                    double quality = 3.0, std::string* error = nullptr) const;

    std::shared_ptr<const Impl> impl;
};

struct Evaluation {
    Model model;
    std::vector<FeatureResult> results; // one per feature, document order
    bool ok = true;                     // every active, unsuppressed feature built
    uint32_t failed = 0;                // first failed feature id
    std::string message;                // status line for the first failure
    double ms = 0.0;
    size_t replayed = 0;                // features actually evaluated (not cached)
};

// Replays documents and remembers the state after each feature, so retyping
// a late feature evaluates only from that feature on. Not thread-safe; one
// per document.
class Evaluator {
public:
    Evaluator();
    ~Evaluator();
    Evaluator(const Evaluator&) = delete;
    Evaluator& operator=(const Evaluator&) = delete;

    // `doc` must have been resolved (cad::resolve). Features failing to
    // resolve their expressions are reported as failed.
    Evaluation run(const Document& doc,
                   const std::vector<std::pair<uint32_t, std::string>>& expr_errors = {});
    void clear();

private:
    struct Cache;
    std::unique_ptr<Cache> cache_;
};

// One-shot convenience: resolve a copy of `doc` and evaluate it.
Evaluation evaluate(const Document& doc);

// Read STEP, IGES or BREP into an Import feature (exact).
bool import_file(const std::string& path, ImportF* out, std::string* error = nullptr);
// A triangle mesh as an Import: one mesh-only face (and body) per group id.
bool import_mesh(const std::vector<glm::vec3>& pos, const std::vector<glm::uvec3>& tris,
                 const std::vector<uint32_t>& group, const std::string& source, ImportF* out,
                 std::string* error = nullptr);

} // namespace photon::cad
