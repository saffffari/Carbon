#pragma once
#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <algorithm>
#include <cctype>
#include <vector>

// Carbon materials — PRESET-ONLY, by design. No sliders, no pickers:
// fixed presets tuned around one palette so they always look good together,
// and EVERY preset runs through the imperfection layer (smudges / scratches /
// metal grain, assets/imperfections) so nothing gets the clean-room CG look.
// The one exception is a file that brings its own materials (an OBJ's MTL):
// those arrive read-only beside the presets (ImportedMaterial, below).
//
// KEEP IN SYNC: the path tracer carries a copy of this table in rt.rchit
// (GLSL has no include path here) — edit both or the modes disagree.
namespace photon {

struct MaterialPreset {
    const char* name;   // sidebar label, mono caps
    glm::vec3 albedo;   // sRGB floats (linearized for shading via material_albedo_linear)
    float metallic;
    float roughness;
    float imperfection; // metal-grain weight (bead-blasted aluminum leans on it hardest)
    float emission = 0.0f; // relative preview radiance, not calibrated lumens/nits
};

inline constexpr int kMaterialCount = 19;
inline constexpr uint8_t kMaterialLightWarm = 8;
inline constexpr uint8_t kMaterialLightCool = 9;
inline constexpr uint8_t kMaterialDisplay = 10;
inline constexpr uint8_t kMaterialSteel = 1;     // STEEL 304
inline constexpr uint8_t kMaterialAluminum = 3;  // satin aluminium: extrusions, cast brackets
inline constexpr uint8_t kMaterialAnodized = 6;  // dark anodised / black plastic caps

inline constexpr MaterialPreset kMaterials[kMaterialCount] = {
    {"DEFAULT",    {0.66f, 0.66f, 0.66f},   0.0f,  0.48f, 0.25f},
    {"STEEL 304",  {0.60f, 0.60f, 0.62f},   1.0f,  0.38f, 0.45f},
    {"STEEL 316L", {0.62f, 0.62f, 0.65f},   1.0f,  0.22f, 0.35f},
    {"ALUMINUM",   {0.91f, 0.92f, 0.92f},   1.0f,  0.45f, 1.00f},
    {"COPPER",     {0.95f, 0.54f, 0.43f},   1.0f,  0.28f, 0.40f},
    {"BRASS",      {0.89f, 0.72f, 0.35f},   1.0f,  0.32f, 0.40f},
    {"ANODIZED",   {0.05f, 0.05f, 0.055f},  0.55f, 0.50f, 0.30f},
    {"WOOD",       {0.36f, 0.22f, 0.12f},   0.0f,  0.68f, 0.25f},
    {"LIGHT WARM", {1.0f, 0.65f, 0.32f},   0.0f,  0.35f, 0.0f, 8.0f},
    {"LIGHT COOL", {0.65f, 0.82f, 1.0f},   0.0f,  0.35f, 0.0f, 8.0f},
    {"DISPLAY",    {0.25f, 0.70f, 1.0f},   0.0f,  0.20f, 0.0f, 3.0f},
    {"WIRE BLACK", {0.025f, 0.025f, 0.025f}, 0.0f, 0.55f, 0.0f},
    {"WIRE WHITE", {0.9f, 0.9f, 0.9f},       0.0f, 0.55f, 0.0f},
    {"WIRE RED", {0.8f, 0.04f, 0.03f},       0.0f, 0.55f, 0.0f},
    {"WIRE ORANGE", {1.0f, 0.3f, 0.025f},    0.0f, 0.55f, 0.0f},
    {"WIRE YELLOW", {1.0f, 0.8f, 0.03f},     0.0f, 0.55f, 0.0f},
    {"WIRE GREEN", {0.03f, 0.5f, 0.12f},     0.0f, 0.55f, 0.0f},
    {"WIRE BLUE", {0.03f, 0.25f, 0.85f},     0.0f, 0.55f, 0.0f},
    {"WIRE VIOLET", {0.5f, 0.1f, 0.7f},      0.0f, 0.55f, 0.0f},
};

inline uint8_t wire_material(std::string color, bool* recognized = nullptr) {
    std::transform(color.begin(), color.end(), color.begin(), [](unsigned char c) { return std::tolower(c); });
    const char* names[] = {"black", "white", "red", "orange", "yellow", "green", "blue", "violet"};
    const char* hex[] = {"#000000", "#ffffff", "#ff0000", "#ff8000", "#ffff00", "#00ff00", "#0000ff", "#8000ff"};
    for (unsigned i = 0; i < 8; ++i) if (color == names[i] || color == hex[i] || (i == 7 && color == "purple")) {
        if (recognized) *recognized = true;
        return uint8_t(11 + i);
    }
    if (recognized) *recognized = false;
    return 0;
}

// Exact sRGB EOTF — rt.rchit uses the identical piecewise formula on the same
// sRGB literals, so raster and path-traced albedos match bit-for-bit-ish.
inline float material_srgb_to_linear(float c) {
    return (c <= 0.04045f) ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline glm::vec3 material_albedo_linear(int i) {
    const glm::vec3& a = kMaterials[i].albedo;
    return {material_srgb_to_linear(a.x), material_srgb_to_linear(a.y),
            material_srgb_to_linear(a.z)};
}

inline float material_linear_to_srgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.0031308f) ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

// ---------------------------------------------------------------------------
// Imported materials: facts from the source file, not settings. An OBJ's MTL
// keeps its materials, read-only: nothing edits them, and applying a preset
// to a face or body replaces them. Ids kMaterialCount..255 in
// EditMesh::tri_material address one per-document table
// (EditMesh::imported_materials[id - kMaterialCount]), so the nineteen preset
// ids keep their meaning. An id past the table reads as DEFAULT everywhere.
inline constexpr int kImportedMaterialMax = 256 - kMaterialCount; // 237

enum class ImportedTexture : uint8_t {
    None = 0,      // no diffuse map
    Flattened = 1, // map_Kd was read: albedo is its mean colour (no UVs on the GPU)
    Missing = 2,   // map_Kd named but not readable: albedo is Kd
};

struct ImportedMaterial {
    std::string name;          // newmtl, as written
    glm::vec3 albedo{0.8f};    // LINEAR rgb
    float roughness = 0.55f;
    float metallic = 0.0f;
    float opacity = 1.0f;      // d (or 1 - Tr); kept, drawn opaque
    glm::vec3 emission{0.0f};  // LINEAR relative radiance (Ke)
    std::string texture;       // map_Kd as resolved on import; "" = none
    ImportedTexture texture_state = ImportedTexture::None;
    bool operator==(const ImportedMaterial&) const = default;
};

inline bool material_is_imported(int id) { return id >= kMaterialCount; }

// The imported entry an id names, or null (a preset, or past the table).
inline const ImportedMaterial* imported_material(const std::vector<ImportedMaterial>& table,
                                                 int id) {
    const int i = id - kMaterialCount;
    return (i >= 0 && i < (int)table.size()) ? &table[(size_t)i] : nullptr;
}

// Sidebar name for any id against a document's table.
inline const char* material_name(const std::vector<ImportedMaterial>& table, int id) {
    if (const ImportedMaterial* m = imported_material(table, id)) return m->name.c_str();
    return kMaterials[(id >= 0 && id < kMaterialCount) ? id : 0].name;
}

// Display albedo as sRGB floats (the preset table's convention) for any id.
inline glm::vec3 material_albedo_srgb(const std::vector<ImportedMaterial>& table, int id) {
    if (const ImportedMaterial* m = imported_material(table, id))
        return {material_linear_to_srgb(m->albedo.x), material_linear_to_srgb(m->albedo.y),
                material_linear_to_srgb(m->albedo.z)};
    return kMaterials[(id >= 0 && id < kMaterialCount) ? id : 0].albedo;
}

// Add a material to a table and return its id. An identical entry is reused;
// a new one is appended while there is room. A full table folds the material
// into the entry with the nearest albedo and sets *folded.
inline uint8_t intern_imported_material(std::vector<ImportedMaterial>& table,
                                        const ImportedMaterial& m, bool* folded = nullptr) {
    for (size_t i = 0; i < table.size(); ++i)
        if (table[i] == m) return (uint8_t)(kMaterialCount + i);
    if ((int)table.size() < kImportedMaterialMax) {
        table.push_back(m);
        return (uint8_t)(kMaterialCount + table.size() - 1);
    }
    if (folded) *folded = true;
    size_t best = 0;
    float best_d = 1e30f;
    for (size_t i = 0; i < table.size(); ++i) {
        const glm::vec3 d = table[i].albedo - m.albedo;
        const float dd = glm::dot(d, d);
        if (dd < best_d) { best_d = dd; best = i; }
    }
    return (uint8_t)(kMaterialCount + best);
}

// GPU form of the imported table (std430): mesh.frag set 0 binding 2 and
// rt.rchit binding 7 declare the same layout. KEEP IN SYNC with both.
struct GpuImportedMaterial {
    glm::vec4 albedo_rough;   // LINEAR rgb, roughness
    glm::vec4 emission_metal; // LINEAR rgb radiance, metallic
    glm::vec4 extra;          // x = opacity (not drawn yet), yzw spare
};
struct GpuImportedMaterials {
    glm::uvec4 count{0u};     // x = entries in use
    GpuImportedMaterial m[kImportedMaterialMax];
};
static_assert(sizeof(GpuImportedMaterial) == 48 && sizeof(GpuImportedMaterials) == 16 + 48 * 237,
              "std430 layout of the imported material table");

inline void pack_imported_materials(const std::vector<ImportedMaterial>& table,
                                    GpuImportedMaterials* out) {
    *out = GpuImportedMaterials{};
    const size_t n = std::min(table.size(), (size_t)kImportedMaterialMax);
    out->count.x = (uint32_t)n;
    for (size_t i = 0; i < n; ++i) {
        const ImportedMaterial& m = table[i];
        out->m[i].albedo_rough = glm::vec4(m.albedo, m.roughness);
        out->m[i].emission_metal = glm::vec4(m.emission, m.metallic);
        out->m[i].extra = glm::vec4(m.opacity, 0.0f, 0.0f, 0.0f);
    }
}

} // namespace photon
