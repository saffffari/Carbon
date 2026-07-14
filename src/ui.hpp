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

// Footer telemetry (auto-hide command strip along the bottom edge).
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

// Everything the sidebar shows/edits in one frame. Pointer fields are
// live-edited app state; `clicked_solid` reports an object-tree click.
struct SidebarState {
    std::string file_name;
    size_t tri_count = 0;
    float fps = 0.0f;
    std::vector<std::pair<std::string, uint32_t>> solids; // label, tri count
    const std::vector<uint32_t>* selected_solids = nullptr;

    EditMode* edit_mode = nullptr;
    DisplayMode* display = nullptr;
    bool* snap_on = nullptr;
    class HdriLibrary* hdri = nullptr;
    float* env_rot_deg = nullptr;
    float* env_gain = nullptr;

    int clicked_solid = -1;
    bool clicked_shift = false;
    // Material swatch click (materials.hpp preset id): app applies it to the
    // selection (or everything) — presets only, nothing to edit.
    int clicked_material = -1;
};

// Dear ImGui shell: owns ImGui init/shutdown + descriptor pool, applies the
// OP-1 theme (theme.hpp), and draws the chrome: the left sidebar (identity,
// modes, object tree, environment) and the auto-hide footer command strip.
class Ui {
public:
    void init(VkContext& ctx, GLFWwindow* window);
    void shutdown(VkContext& ctx);

    void begin_frame();
    void end_frame(VkCommandBuffer cmd); // ImGui::Render + draw-data submit

    // Left sidebar: all of the GUI. Call between begin_frame and end_frame.
    void sidebar(SidebarState& s, bool visible);
    float sidebar_width() const { return sidebar_w_; }

    // Auto-hide footer (command line + status). Draw only while visible.
    void footer(const HudState& s, bool visible);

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
    float sidebar_w_ = 0.0f; // 0 while hidden
    bool inited_ = false;
};

} // namespace photon
