#pragma once
#include <imgui.h>

#include <cmath>

// 6Photon visual language — see DESIGN.md. OP-1 display aesthetic: flat vector
// on near-black, TE safety orange as THE selection color, four encoder colors
// mapped to the four edit modes (object=ink, point=blue, edge=green, face=orange).
// Everything else stays in the OP-XY gray monoramp.
namespace photon::theme {

struct C {
    float r, g, b, a;
};

// sRGB u8 constructor (values as written in DESIGN.md).
constexpr C rgb(int r, int g, int b, float a = 1.0f) {
    return {r / 255.0f, g / 255.0f, b / 255.0f, a};
}

inline constexpr C BG_CANVAS  = rgb(0x0b, 0x0b, 0x0e); // UI void (strips, wells)
// Viewport clear in LINEAR HDR, chosen so the ACES tonemap lands ~#0d0d0d on
// screen ("5% black", the iconer house tone) instead of crushing to pure black.
inline constexpr float BG_VIEWPORT_LINEAR = 0.019f;
inline constexpr C BG_WELL    = rgb(0x16, 0x16, 0x1d); // UI wells / panels
inline constexpr C BG_RAISED  = rgb(0x2f, 0x2f, 0x36); // grid, hairlines, inactive strokes
inline constexpr C BG_HOVER   = rgb(0x48, 0x48, 0x50); // raised / hover
inline constexpr C MUTE       = rgb(0x79, 0x79, 0x82); // secondary text
inline constexpr C INK        = rgb(0xf6, 0xf4, 0xf4); // lines, text, object mode
inline constexpr C ORANGE     = rgb(0xff, 0x66, 0x00); // selection + face mode (TE orange)
inline constexpr C BLUE       = rgb(0x2f, 0x8f, 0xdd); // snap glyphs, point mode
inline constexpr C GREEN      = rgb(0x24, 0xbd, 0x7e); // edge mode, positive status
inline constexpr C RED        = rgb(0xe2, 0x4b, 0x4a); // X axis / destructive

// The swapchain is sRGB: raw values written by ImGui get gamma-encoded on
// write, so feed it LINEAR values or the grays come out washed out.
inline float srgb_to_linear(float c) {
    return (c <= 0.04045f) ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
inline ImVec4 lin(C c) {
    return ImVec4(srgb_to_linear(c.r), srgb_to_linear(c.g), srgb_to_linear(c.b), c.a);
}
inline ImU32 u32(C c) { return ImGui::ColorConvertFloat4ToU32(lin(c)); }
// Raw sRGB (for ImGui when the target is already linear, or CPU-side math).
inline ImVec4 raw(C c) { return ImVec4(c.r, c.g, c.b, c.a); }

} // namespace photon::theme
