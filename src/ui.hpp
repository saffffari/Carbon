#pragma once
#include "theme.hpp"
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

// Clickable command actions (the sidebar mirrors every shortcut — nothing
// relies on the keyboard alone).
enum class SidebarAction {
    None, Move, Copy, Rotate, Rotate3D, Scale, Scale1D, PushPull,
    Delete, Undo, Redo, Frame,
    // menu / help-palette actions
    Open, ExportStl, ExportPly, Screenshot, Quit,
    SelectAll, InvertSel, CopyClip, Paste, FrameAll, ToggleOrtho,
    Layout1, Layout2, Layout4, OpenRecovery, QuitDiscard, ExportStlQuit,
    CreatePrim
};

// One object-tree row.
struct SolidRow {
    uint32_t id = 0; // persistent EditMesh solid id (rows may skip deleted-id gaps)
    std::string label;
    uint32_t tris = 0;
    bool visible = true;
    bool locked = false;
};

// Everything the sidebar shows/edits in one frame. Pointer fields are
// live-edited app state; `clicked_solid` reports an object-tree click.
struct SidebarState {
    std::string file_name;
    size_t tri_count = 0;
    float fps = 0.0f;
    // Command line: last status/hint line, e.g. "PUSHPULL 14.50" mid-command.
    std::string command_hint; // "" = idle prompt
    bool ortho = false;
    std::vector<SolidRow> solids;
    const std::vector<uint32_t>* selected_solids = nullptr;

    EditMode* edit_mode = nullptr;
    DisplayMode* display = nullptr;
    bool* snap_on = nullptr;
    bool* gumball_on = nullptr;
    class HdriLibrary* hdri = nullptr;
    float* env_rot_deg = nullptr;
    float* env_gain = nullptr;
    float* env_sat = nullptr;
    float* env_ambient = nullptr;
    bool* env_ground = nullptr;
    float* env_ground_z_scale = nullptr;
    float* env_ground_z_offset = nullptr;
    bool* show_grid = nullptr;
    int view_layout = 1; // display only; switching goes through actions
    float* panel_obj_h = nullptr; // adjustable panel heights; <=0 = auto
    float* panel_mat_h = nullptr;
    float* panel_env_h = nullptr;
    bool* show_hidden = nullptr; // hidden-line overlay toggle
    int* units = nullptr;        // 0 mm, 1 in, 2 m
    float unit_scale = 1.0f;     // scene units per typed unit
    const char* unit_label = "MM";
    int create_prim = -1;        // out: primitive kind on CREATE (0 box .. 4 plane)
    float prim_dims[3] = {0, 0, 0}; // out: dimensions, SCENE units
    bool has_recovery = false;   // FILE > OPEN RECOVERY enabled
    bool exit_prompt = false;    // draw the unsaved-edits modal this frame

    int clicked_solid = -1;
    int toggled_visible = -1; // solid whose eye was clicked
    int toggled_locked = -1;  // solid whose lock was clicked
    SidebarAction action = SidebarAction::None;
    bool clicked_shift = false;
    // Material swatch click (materials.hpp preset id): app applies it to the
    // selection (or everything) — presets only, nothing to edit.
    int clicked_material = -1;
};

// Dear ImGui shell: owns ImGui init/shutdown + descriptor pool, applies the
// OP-1 theme (theme.hpp), and draws the chrome: the left sidebar (identity,
// command line, modes, object tree, environment, status) or — collapsed — a
// tiny reopen tab on the window's left edge.
class Ui {
public:
    void init(VkContext& ctx, GLFWwindow* window);
    void shutdown(VkContext& ctx);

    void begin_frame();
    void end_frame(VkCommandBuffer cmd); // ImGui::Render + draw-data submit

    // Left sidebar: all of the GUI. Call between begin_frame and end_frame.
    // `*open` drives (and is driven by) the disclosure chevron: true draws the
    // sidebar, false draws the floating reopen tab on the left edge.
    // width_px is caller-owned (persisted); the right edge drags to resize.
    void sidebar(SidebarState& s, bool* open, float* width_px);

    // OP-1 style rotary encoder (kitbashed from the cluster screen's dial
    // pots: colored dot + needle, four muted tick dashes). Vertical drag
    // edits; wrap=true treats the range as circular (angles). Returns true
    // while the value changes.
    // reset_to: right-click restores this value (pass NAN-ish 1e9 for none).
    bool knob(const char* label, float* v, float vmin, float vmax, theme::C col,
              const char* fmt = "%.0f", bool wrap = false, float reset_to = 1e9f);
    float sidebar_width() const { return sidebar_w_; } // 0 while collapsed
    float menu_height() const { return menu_h_; }
    int prim_pending_ = -1; // MODEL > ADD picked this frame
    int prim_kind_ = 0;

    // The space-invader orientation cube (top-right). az/el describe the live
    // camera pose; returns a clicked ViewPreset 0..5, -2 for iso reset (RMB),
    // -3 for ortho toggle (RMB on the invader), or -1 for none.
    int view_cube(float az, float el, bool moving, bool ortho, float left_x);
    bool platonic_button(const char* label, int kind, bool active, float w);
    // Top menu bar (FILE / EDIT / VIEW / MODEL / HELP with command search).
    // Sets s.action / live pointers like the sidebar; returns the bar height.
    float main_menu(SidebarState& s, bool* sidebar_open);
    void help_palette(SidebarState& s);

    bool wants_mouse() const { return ImGui::GetIO().WantCaptureMouse; }
    // Only while typing in a text field — nav focus must not eat shortcuts.
    bool wants_keyboard() const { return ImGui::GetIO().WantTextInput; }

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
    float menu_h_ = 0.0f;
    bool inited_ = false;
};

} // namespace photon
