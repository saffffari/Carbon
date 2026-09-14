#pragma once
#include <imgui.h>

#include <cmath>

// Carbon visual language — see DESIGN.md. OP-1 display aesthetic: flat vector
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

// NEUTRAL GREY monoramp — no blue cast anywhere. Matches the house palette
// (iconer: #F2F2F2 ink on #0D0D0D). The interface is LINEWORK: hairline
// strokes on ultra-dark (never pure black) surfaces; fills are the exception.
inline constexpr C BG_CANVAS  = rgb(0x0d, 0x0d, 0x0d); // UI void ("5% black")
// Viewport clear in LINEAR HDR, chosen so the ACES tonemap lands ~#0d0d0d on
// screen instead of crushing to pure black.
inline constexpr float BG_VIEWPORT_LINEAR = 0.012f; // deep grey, ~#141414 after ACES
inline constexpr C BG_WELL    = rgb(0x12, 0x12, 0x12); // UI wells / panels
inline constexpr C BG_RAISED  = rgb(0x2c, 0x2c, 0x2c); // grid, hairlines, inactive strokes
inline constexpr C BG_HOVER   = rgb(0x3f, 0x3f, 0x3f); // raised / hover
// Material surfaces sit over Carbon's app-internal blurred canvas. Their
// neutral wash preserves text contrast without making the window transparent.
inline constexpr C GLASS_WASH = rgb(0x14, 0x1c, 0x27, 0.64f);
inline constexpr C GLASS_EDGE = rgb(0x9c, 0xb2, 0xc8, 0.30f);
inline constexpr C MUTE       = rgb(0x7a, 0x7a, 0x7a); // secondary text
inline constexpr C INK        = rgb(0xf2, 0xf2, 0xf2); // lines, text, object mode
inline constexpr C ORANGE     = rgb(0xff, 0x66, 0x00); // selection + face mode (TE orange)
inline constexpr C BLUE       = rgb(0x2f, 0x8f, 0xdd); // snap glyphs, point mode
inline constexpr C GREEN      = rgb(0x24, 0xbd, 0x7e); // edge mode, positive status
inline constexpr C RED        = rgb(0xe2, 0x4b, 0x4a); // X axis / destructive
inline constexpr C VIOLET     = rgb(0xb4, 0x9b, 0xee); // patterns and assembly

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
