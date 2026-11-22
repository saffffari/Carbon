#pragma once
// Parametric 2D sketch (GEOMETRY.md "Parametric sketch features").
//
// A sketch is points, three entity kinds (line, circle, slot) and solved
// relations between them, all in plane-local millimetres and double
// precision. This file is pure: no UI, no third-party kernel, no document
// state. The solver is first-party damped least squares with a minimum-norm
// step, so geometry nobody constrained stays where it was drawn.
//
// What is deliberately NOT here: arcs, tangency, splines, symmetry, patterns.
// A polyline with an arc is kept by the caller as a fixed loop beside the
// sketch (see sketch::Feature::fixed_loops).
#include "../geom/profile.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace photon::sketch {

constexpr uint32_t kNone = 0xffffffffu;
// Point id 0 is the plane origin: always present, never an unknown.
constexpr uint32_t kOrigin = 0;

struct Point {
    uint32_t id = 0;
    glm::dvec2 p{0.0};
};

enum class EntityKind : uint32_t { Line = 0, Circle = 1, Slot = 2 };

struct Entity {
    uint32_t id = 0;
    EntityKind kind = EntityKind::Line;
    // Line: end points. Circle: a = centre (b unused). Slot: cap centres.
    uint32_t a = kNone, b = kNone;
    double size = 0.0; // circle radius, slot width; unused for lines
    bool construction = false;
};

// Numeric values are part of the .carbon-part contract: append only.
enum class RelationKind : uint32_t {
    Coincident = 0,   // point-point, or point on a line's carrier
    Horizontal = 1,   // a line, or two points
    Vertical = 2,
    Parallel = 3,     // two lines
    Perpendicular = 4,
    Equal = 5,        // two lines (length), two circles (radius), two slots (width)
    Distance = 6,     // line (its length), point-point, point-line, line-line
    DistanceX = 7,    // x(b) - x(a) between two points, signed
    DistanceY = 8,    // y(b) - y(a), signed
    Angle = 9,        // degrees between two lines, 0..180, side kept
    Diameter = 10,    // circle; slot width
    Radius = 11,      // circle; half the slot width
};

struct Ref {
    enum class Type : uint8_t { None = 0, Point = 1, Entity = 2 };
    Type type = Type::None;
    uint32_t id = 0;

    static Ref none() { return {}; }
    static Ref point(uint32_t id) { return {Type::Point, id}; }
    static Ref entity(uint32_t id) { return {Type::Entity, id}; }
    bool valid() const { return type != Type::None; }
    friend bool operator==(const Ref&, const Ref&) = default;
};

struct Relation {
    uint32_t id = 0;
    RelationKind kind = RelationKind::Coincident;
    Ref a, b;
    double value = 0.0; // millimetres or degrees; 0 for geometric relations
};

bool is_dimension(RelationKind kind); // carries a typed value
const char* relation_word(RelationKind kind);  // "distance", "horizontal", ...
const char* relation_glyph(RelationKind kind); // short viewport mark

struct SolveReport {
    bool ok = false;
    int unknowns = 0;
    int equations = 0;
    int rank = 0;
    int dof = 0;        // unknowns - rank
    int redundant = 0;  // equations - rank (consistent duplicates)
    int iterations = 0;
    double residual = 0.0; // largest |residual| at the end, millimetres
    std::string detail;    // diagnostics for logs and tests, not the HUD
};

struct Sketch {
    std::vector<Point> points; // points[0] is the origin
    std::vector<Entity> entities;
    std::vector<Relation> relations;
    uint32_t next_point = 1;
    uint32_t next_entity = 1;
    uint32_t next_relation = 1;

    Sketch();

    bool empty() const { return entities.empty(); }

    // --- lookup ---------------------------------------------------------
    const Point* point(uint32_t id) const;
    Point* point(uint32_t id);
    const Entity* entity(uint32_t id) const;
    Entity* entity(uint32_t id);
    const Relation* relation(uint32_t id) const;
    glm::dvec2 at(uint32_t point_id) const; // (0,0) for an unknown id

    // --- construction (no solve; ids are never reused) ---------------------
    uint32_t add_point(const glm::dvec2& p);
    uint32_t add_line(uint32_t a, uint32_t b, bool construction = false);
    uint32_t add_circle(uint32_t center, double radius, bool construction = false);
    uint32_t add_slot(uint32_t a, uint32_t b, double width, bool construction = false);
    // Four points, four lines, horizontal/vertical on each side. Returns the
    // four line ids in order bottom, right, top, left.
    std::vector<uint32_t> add_rectangle(const glm::dvec2& a, const glm::dvec2& b);

    // Remove an entity together with the relations that name it and the
    // points nothing else uses.
    bool remove_entity(uint32_t id);
    bool remove_relation(uint32_t id);

    // --- relations -----------------------------------------------------------
    // Structural check only: do the references exist and suit the kind?
    bool check(const Relation& r, std::string* error = nullptr) const;
    // Current measured value for a dimension kind on these references
    // (millimetres or degrees); 0 when it does not apply.
    double measure(RelationKind kind, Ref a, Ref b) const;
    // Add and solve. On a structural error or a solve the solver cannot
    // complete, the sketch is left exactly as it was and false is returned.
    // *id receives the new relation id on success.
    bool add_relation(Relation r, uint32_t* id = nullptr, SolveReport* report = nullptr,
                      std::string* error = nullptr);
    // Retype a dimension. Same all-or-nothing rule.
    bool set_value(uint32_t relation_id, double value, SolveReport* report = nullptr,
                   std::string* error = nullptr);

    // --- solve -----------------------------------------------------------------
    // Solve in place. On failure the geometry is restored to its state on entry.
    SolveReport solve();
    // Rank / degrees of freedom of the current state without moving anything.
    SolveReport analyze() const;

    // --- geometry out ------------------------------------------------------------
    // Closed loops of the non-construction entities. `open_paths` counts line
    // chains that do not close (they are left out).
    geom::Profile profile(int* open_paths = nullptr) const;
    // Outline of one entity as a polyline for drawing and picking. Circles
    // and slots are tessellated; `closed` tells whether the last point joins
    // the first.
    std::vector<glm::dvec2> outline(const Entity& e, bool* closed = nullptr) const;
    // Axis-aligned extent of all points (and circle/slot bodies).
    void bounds(glm::dvec2* lo, glm::dvec2* hi) const;
    double extent() const;
};

// --- text -------------------------------------------------------------------
// "P3", "O", "L1", "C2", "S4". Entity letters follow the kind.
std::string ref_label(const Sketch& s, Ref r);
bool parse_ref(const Sketch& s, const std::string& token, Ref* out);

// One relation as one row of text: "distance L1 305", "equal L1 L3",
// "horizontal L2". `unit_scale` is millimetres per displayed unit; angles are
// always degrees.
std::string format_relation(const Sketch& s, const Relation& r, double unit_scale = 1.0);
// Parse the same grammar (kind words may be abbreviated: h, v, par, perp, eq,
// d, dx, dy, ang, dia, r, co). A dimension without a value takes the current
// measurement. Does not add anything to the sketch.
bool parse_relation(const Sketch& s, const std::string& text, double unit_scale,
                    Relation* out, std::string* error = nullptr);
// One entity as one row: "L1 line P1 P2 305.000", "C2 circle P5 dia 3.400".
std::string format_entity(const Sketch& s, const Entity& e, double unit_scale = 1.0);

// Relations that can be said about `a` alone (b none) or about the pair, in
// the order a person would reach for them, leaving out any the sketch
// already has. Dimension candidates carry the current measurement.
std::vector<Relation> candidates(const Sketch& s, Ref a, Ref b);

} // namespace photon::sketch
