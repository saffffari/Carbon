#pragma once
#include <imgui.h>

#include <cmath>

// Carbon visual language — see DESIGN.md. Flat vector on near-black, one
// selection orange, four encoder colors mapped to the four edit modes
// (object=ink, point=blue, edge=green, face=orange). Everything else stays in
// a dead-neutral grey monoramp: no blue cast, no tint, no translucency.
namespace photon::theme {

struct C {
    float r, g, b, a;
};

// sRGB u8 constructor (values as written in DESIGN.md).
constexpr C rgb(int r, int g, int b, float a = 1.0f) {
    return {r / 255.0f, g / 255.0f, b / 255.0f, a};
}

// NEUTRAL GREY monoramp, near-black. Panels are SOLID; structure comes from
// one hairline and value steps, never from borders around every control.
inline constexpr C BG_CANVAS  = rgb(0x0a, 0x0a, 0x0a); // input wells, deepest fill
inline constexpr C BG_WELL    = rgb(0x0d, 0x0d, 0x0d); // menu bar, popups (house void)
inline constexpr C BG_PANEL   = rgb(0x12, 0x12, 0x12);          // solid panel fill
inline constexpr C BG_RAISED  = rgb(0x1c, 0x1c, 0x1c); // flat buttons, inactive strokes
inline constexpr C BG_HOVER   = rgb(0x27, 0x27, 0x27);          // hover / active segment
inline constexpr C HAIRLINE   = rgb(0x24, 0x24, 0x24);          // the one border weight
// Viewport clear in LINEAR HDR, chosen so the ACES tonemap lands on the house
// #0d0d0d on screen instead of crushing to pure black.
inline constexpr float BG_VIEWPORT_LINEAR = 0.0105f;
inline constexpr C MUTE       = rgb(0x76, 0x76, 0x76); // secondary text
inline constexpr C INK        = rgb(0xf2, 0xf2, 0xf2); // lines, text, object mode
inline constexpr C ORANGE     = rgb(0xff, 0x7a, 0x2e); // selection + face mode (lifted TE orange)
inline constexpr C BLUE       = rgb(0x2f, 0x8f, 0xdd); // snap glyphs, point mode
inline constexpr C GREEN      = rgb(0x24, 0xbd, 0x7e); // edge mode, positive status
inline constexpr C RED        = rgb(0xe2, 0x4b, 0x4a); // destructive / gumball X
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
// Same color at another opacity (UI fills over the viewport).
inline ImU32 u32a(C c, float a) {
    ImVec4 v = lin(c);
    v.w = a;
    return ImGui::ColorConvertFloat4ToU32(v);
}
// Raw sRGB (for ImGui when the target is already linear, or CPU-side math).
inline ImVec4 raw(C c) { return ImVec4(c.r, c.g, c.b, c.a); }

} // namespace photon::theme
