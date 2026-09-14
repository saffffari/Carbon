#pragma once
// Mandatory solid validation (GEOMETRY.md). Operations advertised as producing
// closed solids must pass before their result is published; failures leave the
// prior revision untouched.
#include <cstdint>
#include <string>
#include <vector>

namespace photon {
struct EditMesh;
}

namespace photon::geom {

struct SolidValidation {
    bool ok = false;
    uint32_t bodies = 0;
    uint32_t degenerate_tris = 0;
    uint32_t open_edges = 0;        // oriented edges missing their mate
    uint32_t nonmanifold_edges = 0; // oriented edges with >1 mate
    uint32_t negative_volume_bodies = 0;
    uint32_t nonfinite_values = 0;
    std::string detail;             // first failure, for logs/tests
};

// Checks: finite positions; nondegenerate triangles (relative tolerance);
// every oriented edge has exactly one opposite mate (closed 2-manifold,
// consistent winding); positive signed volume per body; no empty bodies;
// bookkeeping arrays (tri_material/tri_solid) sized to tris.
//
// `only_solids` (optional, indexed by solid id) restricts the solid checks to
// the flagged bodies: an operation must not fail because an UNTOUCHED imported
// mesh body was never closed. Finite/array checks always cover everything.
SolidValidation validate_solids(const EditMesh& em,
                                const std::vector<uint8_t>* only_solids = nullptr);

} // namespace photon::geom
