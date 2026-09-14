#pragma once
#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <algorithm>
#include <cctype>

// Carbon materials — PRESET-ONLY, by design. No sliders, no pickers:
// fixed presets tuned around one palette so they always look good together,
// and EVERY preset runs through the imperfection layer (smudges / scratches /
// metal grain, assets/imperfections) so nothing gets the clean-room CG look.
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

inline constexpr MaterialPreset kMaterials[kMaterialCount] = {
    {"DEFAULT",    {0.78f, 0.78f, 0.80f},   0.0f,  0.55f, 0.25f},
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

} // namespace photon
