#pragma once
// Parametric 2D sketch (GEOMETRY.md "Parametric sketch features").
//
// A sketch is points, five entity kinds (line, circle, slot, arc, spline) and
// solved relations between them, all in plane-local millimetres and double
// precision. This file is pure: no UI, no third-party kernel, no document
// state. The solver is first-party damped least squares with a minimum-norm
// step, so geometry nobody constrained stays where it was drawn.
//
// Arcs are exact circle arcs (centre, start, end, counter-clockwise). Splines
// are exact cubic B-splines interpolating their fit points (see
// Sketch::spline_bspline); the exact kernel builds the same curve from the
// same poles and knots. What is deliberately NOT here: patterns, offsets,
// relations on spline shape (a spline follows its fit points). A polyline
// kept outside the solver is a fixed loop beside the sketch (see
// sketch::Feature::fixed_loops).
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

// Numeric values are part of the .carbon-part contract: append only.
enum class EntityKind : uint32_t { Line = 0, Circle = 1, Slot = 2, Arc = 3, Spline = 4 };

struct Entity {
    uint32_t id = 0;
    EntityKind kind = EntityKind::Line;
    // Line: end points. Circle: a = centre (b unused). Slot: cap centres.
    // Arc: a = start, b = end, counter-clockwise from a to b around c.
    // Spline: a = first fit point, b = last (a == b: a closed spline).
    uint32_t a = kNone, b = kNone;
    // Circle and arc: radius (an arc's radius is an unknown the solver keeps
    // equal to |a - c| and |b - c|). Slot: width. Unused for lines, splines.
    double size = 0.0;
    bool construction = false;
    uint32_t c = kNone;        // Arc: centre.
    std::vector<uint32_t> pts; // Spline: every fit point in order; pts.front()==a, pts.back()==b
};

// Numeric values are part of the .carbon-part contract: append only.
enum class RelationKind : uint32_t {
    Coincident = 0,   // point-point; point on a line's carrier; point on a circle or arc
                      // (its full circle); a circle/arc centre on a line
    Horizontal = 1,   // a line, or two points
    Vertical = 2,
    Parallel = 3,     // two lines
    Perpendicular = 4,
    Equal = 5,        // two lines (length), two circles/arcs (radius), two slots (width)
    Distance = 6,     // line (its length), point-point, point-line, line-line
    DistanceX = 7,    // x(b) - x(a) between two points, signed
    DistanceY = 8,    // y(b) - y(a), signed
    Angle = 9,        // degrees between two lines, 0..180, side kept
    Diameter = 10,    // circle, arc; slot width
    Radius = 11,      // circle, arc; half the slot width
    Tangent = 12,     // line-circle, line-arc, circle/arc-circle/arc; configuration kept
    Concentric = 13,  // two circles/arcs share a centre
    Midpoint = 14,    // a = point, b = line or arc
    Symmetric = 15,   // a, b points mirrored about line c
    Fix = 16,         // point a held at (value, value2)
    Collinear = 17,   // two lines on one carrier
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

// Wherever a relation expects a point, a circle or an arc may be named in its
// place and stands for its centre (dx O C3, distance C1 C2, symmetric C1 C2 L4),
// except Coincident of a plain point with a circle or arc, which puts the
// point on the curve.
struct Relation {
    uint32_t id = 0;
    RelationKind kind = RelationKind::Coincident;
    Ref a, b;
    double value = 0.0; // millimetres or degrees; see below for Tangent and Fix
    Ref c;              // Symmetric: the mirror line; unused otherwise
    double value2 = 0.0;
    // Tangent stores the configuration it was made in (not a dimension):
    //   line + circle/arc: value = +1 when the centre lies left of the line's
    //     direction a->b, -1 when right (value2 unused);
    //   circle/arc + circle/arc: value = +1 external, -1 internal; when
    //     internal, value2 = +1 if `a` is the larger (encloses `b`), -1 if `b` is.
    //   value 0 means "not chosen yet": add_relation, parse_relation and the
    //   loaders take it from the current geometry.
    // Fix: value = x, value2 = y, millimetres.
};

bool is_dimension(RelationKind kind); // carries a typed value (Tangent and Fix do not)
const char* relation_word(RelationKind kind);  // "distance", "horizontal", ...
const char* relation_glyph(RelationKind kind); // short viewport mark

struct SolveReport {
    bool ok = false;
    int unknowns = 0;
    int equations = 0;
    int rank = 0;       // -1 after drag(): a drag does not recompute rank (analyze() does)
    int dof = 0;        // unknowns - rank; -1 after drag()
    int redundant = 0;  // equations - rank (consistent duplicates); -1 after drag()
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
    // Arc around `centre` from `start` counter-clockwise to `end`. The radius
    // is |start - centre|; `end` is moved onto that circle (along its ray from
    // the centre). kNone for missing or coincident points.
    uint32_t add_arc(uint32_t centre, uint32_t start, uint32_t end, bool construction = false);
    // Spline through `pts` in order (at least 2; repeat the first id at the
    // end for a closed spline of at least 3 distinct points). Consecutive fit
    // points must be distinct, in id and in position.
    uint32_t add_spline(const std::vector<uint32_t>& pts, bool construction = false);
    // Four points, four lines, horizontal/vertical on each side. Returns the
    // four line ids in order bottom, right, top, left.
    std::vector<uint32_t> add_rectangle(const glm::dvec2& a, const glm::dvec2& b);
    // Regular n-gon: a centre point, a construction circle through `corner`,
    // `sides` corner points on it (Coincident) and `sides` lines chained
    // counter-clockwise from `corner`, each Equal to the next. Four degrees of
    // freedom remain (place, size, turn). Returns the line ids; empty for
    // sides < 3 or a zero radius.
    std::vector<uint32_t> add_polygon(const glm::dvec2& centre, const glm::dvec2& corner, int sides,
                                      bool construction = false);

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
    // How far the current geometry is from satisfying `r`: the largest
    // absolute residual in millimetres (angles scaled by the line lengths),
    // 0 when it holds; -1 when `r` does not resolve.
    double residual(const Relation& r) const;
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

    // --- direct manipulation -------------------------------------------------------
    // One pointer move. A point moves toward `to`; a line, slot or spline
    // (and so a polygon side) translates by to - from; a circle or arc rim
    // takes the radius |to - centre|. Every relation stays satisfied, free
    // geometry moves as little as it can, and the grabbed geometry goes as far
    // as the relations allow (a fully defined point does not move). Pass the
    // previous pointer position as `from`. Only the connected part of the
    // sketch the grab touches is solved. False (sketch unchanged) when the
    // grab names nothing movable or no solve completes.
    bool drag(Ref grabbed, const glm::dvec2& from, const glm::dvec2& to,
              SolveReport* report = nullptr);
    // Removes the piece of `entity` between the nearest intersections with
    // other non-construction entities on either side of `pick`. With no
    // intersection at all the whole entity is removed (and true returned).
    // Lines and arcs split into pieces (a split line stays Collinear, a split
    // arc keeps its centre point and gets Equal radii); a circle becomes an
    // arc with the same id. New cut ends get Coincident to the cutting line,
    // circle or arc (not to slots or splines). Relations that still hold on a
    // shorter piece carry over (direction, carrier, radius, centre, tangency);
    // lengths, Equal line lengths and midpoints are dropped. Slots and splines
    // that something crosses are refused. All-or-nothing.
    bool trim(uint32_t entity, const glm::dvec2& pick, std::string* error = nullptr);
    // Rounds the corner where two lines (or a line and an arc) meet at
    // `point` (the same point id): both are trimmed back, a tangent arc is
    // added with two Tangent relations and a Radius dimension. The corner
    // point stays (on both carriers, Coincident) when relations name it, and
    // a length dimension on a trimmed line becomes the distance from its far
    // end to that corner, so the design intent survives; otherwise it goes.
    // Other relations of the trimmed entities follow the trim rules. Refused
    // (sketch unchanged) if the radius does not fit. *arc receives the new
    // arc id.
    bool fillet(uint32_t point, double radius, uint32_t* arc = nullptr,
                std::string* error = nullptr);

    // --- geometry queries ------------------------------------------------------------
    // Where two entities' curves cross or touch (bounded: segments, arcs within
    // their sweep, slot outlines, splines). Empty for an entity with itself.
    std::vector<glm::dvec2> intersections(const Entity& a, const Entity& b) const;
    // Distance from `p` to the entity's curve (a slot: its outline).
    double distance_to(const Entity& e, const glm::dvec2& p) const;
    // Counter-clockwise sweep of an arc from a to b, radians in (0, 2pi].
    double arc_sweep(const Entity& e) const;
    // The exact cubic B-spline of a spline entity, in OpenCASCADE's
    // Geom_BSplineCurve convention: distinct `knots` with `mults`, degree 3.
    //  - Parameters are chord lengths between consecutive fit points
    //    (millimetres), starting at 0.
    //  - Open: clamped (end multiplicity 4, interior 1), n fit points give
    //    n + 2 poles; end conditions are natural (zero second derivative at
    //    both ends), so collinear fit points give a straight curve.
    //  - Closed (a == b): periodic and C2 everywhere; m distinct fit points
    //    give m poles, knots t0..tm with every multiplicity 1 (tm - t0 is the
    //    period).
    // False for a degenerate spline (coincident consecutive fit points).
    bool spline_bspline(const Entity& e, std::vector<glm::dvec2>* poles,
                        std::vector<double>* knots, std::vector<int>* mults) const;

    // --- geometry out ------------------------------------------------------------
    // Closed loops of the non-construction entities. Lines, arcs and open
    // splines chain end to end; circles, slots and closed splines are loops on
    // their own. `open_paths` counts chains that do not close (left out).
    geom::Profile profile(int* open_paths = nullptr) const;
    // Outline of one entity as a polyline for drawing and picking. Circles,
    // slots, arcs and splines are tessellated; `closed` tells whether the
    // last point joins the first (circles, slots, closed splines).
    std::vector<glm::dvec2> outline(const Entity& e, bool* closed = nullptr) const;
    // Axis-aligned extent of all points (and circle/slot/arc bodies; a spline
    // is bounded by its fit points).
    void bounds(glm::dvec2* lo, glm::dvec2* hi) const;
    double extent() const;
};

// --- text -------------------------------------------------------------------
// "P3", "O", "L1", "C2", "S4", "A5" (arc), "N6" (spline). Entity letters
// follow the kind.
std::string ref_label(const Sketch& s, Ref r);
bool parse_ref(const Sketch& s, const std::string& token, Ref* out);

// One relation as one row of text: "distance L1 305", "equal L1 L3",
// "horizontal L2", "tangent L1 A2", "symmetric P1 P2 L3", "fix P4 10 20".
// `unit_scale` is millimetres per displayed unit; angles are always degrees.
std::string format_relation(const Sketch& s, const Relation& r, double unit_scale = 1.0);
// Parse the same grammar (kind words may be abbreviated: h, v, par, perp, eq,
// d, dx, dy, ang, dia, r, co, tan, conc, mid, sym, col). A dimension without a
// value takes the current measurement; "fix P4" holds P4 where it is; a
// tangent takes its configuration from the current geometry. Does not add
// anything to the sketch.
bool parse_relation(const Sketch& s, const std::string& text, double unit_scale,
                    Relation* out, std::string* error = nullptr);
// One entity as one row: "L1 line P1 P2 305.000", "C2 circle P5 dia 3.400",
// "A3 arc P6 P7 centre P8 radius 10", "N4 spline P1 P2 P3".
std::string format_entity(const Sketch& s, const Entity& e, double unit_scale = 1.0);

// Relations that can be said about `a` alone (b none) or about the pair, in
// the order a person would reach for them, leaving out any the sketch
// already has. Dimension candidates carry the current measurement.
std::vector<Relation> candidates(const Sketch& s, Ref a, Ref b);

// The relation of `kind` this selection (points/entities, any order) can
// carry, refs ordered as the kind expects, a dimension's value measured, a
// tangent's configuration and a fix's position taken from the geometry.
// False if it does not apply or the sketch already has it. Nothing is added.
bool relation_for(const Sketch& s, RelationKind kind, const std::vector<Ref>& selection,
                  Relation* out);

} // namespace photon::sketch
