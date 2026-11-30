#pragma once
// The Aluframe document (ALUFRAME.md): parametric records for rails,
// connectors, and mounted parts. This is the source of truth — the EditMesh
// solids these records materialize are derived caches, rebuilt on load or
// whenever a record changes. Serialized as flat `.aluframe` JSON
// (schema 2photon.aluframe/v1); saving never bakes meshes.
#include "catalog.hpp"

#include "../geom/profile.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace photon::alu {

// Placement: origin + extrusion axis (+z of the work plane) + roll about it.
struct AluPlacement {
    glm::dvec3 origin{0.0};
    glm::dvec3 axis{0.0, 0.0, 1.0};
    double roll_deg = 0.0;
    geom::PlaneFrame plane() const; // deterministic x/y, rolled about axis
};

struct RailSourcing {
    bool captured = false;
    std::string profile_key, name, supplier, article_no, product_url;
    std::string catalog_revision, price_captured_at_utc, price_region;
    std::string technical_drawing_url;
    double price_eur_m = 0.0, weight_kg_m = 0.0;
    bool verified = false;
};

struct AluRail {
    uint32_t id = 0;
    std::string profile;      // catalog profile key
    double length_mm = 0.0;
    AluPlacement place;       // section plane; extrudes along +axis
    std::string name, group;
    bool visible = true, locked = false;
    RailSourcing sourcing; // immutable supplier snapshot, independent of length
    std::string function;  // "", "fixed", "slides", "powered" — a tag, not a solver
};

// The function vocabulary. A tag is one word the BOM and Workshop can read;
// it never changes geometry.
inline constexpr const char* kFunctions[] = {"fixed", "slides", "powered"};
inline bool valid_function(const std::string& f) {
    if (f.empty()) return true;
    for (const char* k : kFunctions) if (f == k) return true;
    return false;
}

// Capture once at creation. Older files retain explicit catalog fallback until
// first save captures it; known snapshots are never silently refreshed.
bool capture_rail_sourcing(AluRail& rail, const AluCatalog& catalog);
RailSourcing rail_sourcing(const AluRail& rail, const AluCatalog& catalog);
std::string rail_sourcing_text(const AluRail& rail, const AluCatalog& catalog);

// A connector is a recorded placement, never a live constraint (ALUFRAME.md).
// joint_* remember which rails it was seated between so a later edit can
// re-seat it or report `JOINT GONE`.
struct AluConnector {
    uint32_t id = 0;
    std::string part;         // catalog part key
    uint32_t joint_rail_a = 0;
    int joint_end_a = 0;      // 0 = start face, 1 = end face of rail_a
    uint32_t joint_rail_b = 0;    // 0 for end connectors (cap, cube, foot)
    AluPlacement place;
    std::string function;         // see kFunctions
};

struct AluBolt {
    glm::dvec3 pos{0.0};      // bolt point in the source part's local space
    glm::dvec3 axis{0.0, 0.0, 1.0};
    double dia_mm = 0.0;
    std::string thread;       // "M6"; guessed from dia, user-overridable
};

struct AluMount {
    uint32_t id = 0;
    std::string source;       // imported part path (source stays sacred)
    uint32_t rail = 0;
    int face = 0, slot = 0;   // which T-slot line on the rail
    double t_mm = 0.0;        // position along the slot
    bool flip = false;        // 180° about the bolt axis
    std::vector<AluBolt> bolts;
};

// A free component. Source is provenance; geometry is a project-owned mesh
// snapshot (or an initial STL/STEP). It may contain several CAD bodies.
struct AluPart {
    uint32_t id = 0;
    std::string name, group, source, geometry;
    bool visible = true, locked = false;
    int material = 0;
};

struct AluDoc {
    uint32_t next_id = 1;
    std::string catalog_ref = "item";
    std::string active_profile = "item-8-4040";
    std::vector<AluRail> rails;
    std::vector<AluConnector> connectors;
    std::vector<AluMount> mounts;
    std::vector<AluPart> parts;

    bool empty() const { return rails.empty() && connectors.empty() && mounts.empty() && parts.empty(); }
    uint32_t take_id() { return next_id++; }
    AluRail* rail(uint32_t id);
    const AluRail* rail(uint32_t id) const;

    bool save(const std::string& path, std::string* err) const;
    static bool load(const std::string& path, AluDoc* out, std::string* err);
};

// End-of-rail-A lands on a face of rail B (axis-aligned butt joint) when the
// end cap plane sits within `tol_mm` of B's surface and the footprints
// overlap. Returns matches for connector auto-suggestion.
struct JointHit {
    uint32_t rail_a = 0;
    int end_a = 0;
    uint32_t rail_b = 0;
};
std::vector<JointHit> detect_joints(const AluDoc& doc, const AluCatalog& cat,
                                    double tol_mm = 0.5);

// The same rule for one pair: end `end_a` of rail `a` butts head-on onto a
// face of rail `b` (`spec_b` is b's profile). A connector seated on a joint
// stays seated while this holds after an edit.
bool joint_holds(const AluRail& a, int end_a, const AluRail& b, const AluProfileSpec& spec_b,
                 double tol_mm = 0.5);

} // namespace photon::alu
