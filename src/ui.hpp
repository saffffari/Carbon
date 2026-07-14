#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>

#include <imgui.h>

#include <cstdint>
#include <string>

struct GLFWwindow;

namespace photon {

enum class DisplayMode : int { Wireframe = 0, Ghosted, Shaded, PathTraced };
enum class EditMode : int { Object = 0, Point, Edge, Face };

inline const char* display_mode_name(DisplayMode m) {
    switch (m) {
        case DisplayMode::Wireframe:  return "WIREFRAME";
        case DisplayMode::Ghosted:    return "GHOSTED";
        case DisplayMode::Shaded:     return "SHADED";
        case DisplayMode::PathTraced: return "RENDERED";
    }
    return "?";
}

// Everything the HUD needs to draw one frame. The app fills this immediately
// before Ui::hud(). Read-only telemetry — the HUD never mutates app state
// directly; interactions come back through the returned HudAction.
struct HudState {
    std::string file_name;      // stem of the open file ("" = nothing loaded)
    size_t tri_count = 0;
    EditMode edit_mode = EditMode::Object;
    DisplayMode display = DisplayMode::Shaded;
    bool snap_on = true;
    float fps = 0.0f;
    // Command line: current input buffer + last status/hint line.
    const char* command_hint = ""; // e.g. "PUSHPULL 14.50" while a command runs
    bool ortho = false;
    std::string env_name; // active HDRI stem ("" = none)
};

// Dear ImGui shell: owns ImGui init/shutdown + descriptor pool, applies the
// OP-1 theme (theme.hpp), and draws the two HUD strips (top: identity + edit
// modes; bottom: command line + status readout).
class Ui {
public:
    void init(VkContext& ctx, GLFWwindow* window);
    void shutdown(VkContext& ctx);

    void begin_frame();
    void end_frame(VkCommandBuffer cmd); // ImGui::Render + draw-data submit

    // Draw the HUD strips. Call between begin_frame and end_frame.
    void hud(const HudState& s);

    // easyhdri-style environment picker (thumbnail grid + rotate/gain).
    // Draw between begin_frame/end_frame while *open.
    void env_panel(class HdriLibrary& lib, bool* open, float* rot_deg, float* gain);

    // The space-invader orientation cube (top-right). az/el describe the live
    // camera pose; returns a clicked ViewPreset 0..5, -2 for iso reset (RMB),
    // -3 for ortho toggle (RMB on the invader), or -1 for none.
    int view_cube(float az, float el, bool moving, bool ortho);

    bool wants_mouse() const { return ImGui::GetIO().WantCaptureMouse; }
    bool wants_keyboard() const { return ImGui::GetIO().WantCaptureKeyboard; }

    ImFont* mono() const { return font_mono_; }
    ImFont* mono_big() const { return font_big_; }
    float dpi() const { return dpi_; }

private:
    void apply_theme();

    VkDevice device_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    ImFont* font_mono_ = nullptr;
    ImFont* font_big_ = nullptr;
    float dpi_ = 1.0f;
    bool inited_ = false;
};

} // namespace photon
