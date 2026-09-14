#pragma once

#include "edit_mesh.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace photon {

// Optional assembly/catalog identity carried into Blender custom properties.
// Geometry stays owned by EditMesh; these records only give each solid a useful
// name and purchasing/source provenance in Blender's collection/object tree.
struct BlenderEntityMetadata {
    uint32_t solid_id = 0;
    uint32_t entity_id = 0; // Aluframe/catalog entity id; 0 for a plain body.
    std::string name;
    std::string kind = "body";
    std::string supplier;
    std::string catalog_key;
    std::string article_no;
    std::string source_path;
    bool article_verified = false;
};

struct BlenderExportOptions {
    // Carbon currently stores scene coordinates in millimeters regardless of
    // the UI display unit. Blender receives meter coordinates for predictable
    // Cycles lighting and camera behavior.
    double meters_per_unit = 0.001;
    std::string source_path;
    std::vector<BlenderEntityMetadata> entities;
    // Hidden Carbon bodies are preserved as hidden Blender objects instead of
    // being silently omitted. This vector is indexed by persistent solid id.
    std::vector<uint8_t> hidden_solids;
};

struct BlenderExportStats {
    uint32_t instance_count = 0;
    uint32_t unique_geometry_count = 0;
    uint64_t vertex_count = 0;
    uint64_t triangle_count = 0;
};

// Write a self-contained, non-destructive Blender hand-off directory:
//
//   scene.json             versioned scene/material/instance metadata
//   meshes/*.cmesh         compact little-endian triangle payloads
//   import_carbon.py       Blender importer + Cycles/material/light setup
//
// The target directory must not already exist. Exact translated duplicates
// share one geometry payload and one Blender Mesh datablock. The exporter does
// not claim or attempt automatic quad retopology: Carbon's evaluated triangle
// mesh is preserved, logical-face boundaries drive clean shading, and a small
// render-only bevel is recommended only for closed manifold solids.
bool save_blender_package(const std::string& directory, const EditMesh& mesh,
                          const BlenderExportOptions& options = {},
                          BlenderExportStats* stats = nullptr,
                          std::string* err = nullptr);

} // namespace photon
