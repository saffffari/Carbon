#include "ui_selection.hpp"
#pragma once
#include "theme.hpp"
#include "shortcuts.hpp"
#include "inspection.hpp"
#include "vk_context.hpp"

#include <glm/glm.hpp>

#include <imgui.h>

#include <array>
#include <cstdint>
#include <string>
#include <functional>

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
    Chamfer, Hole, Inset, BoolUnion, BoolSubtract, BoolIntersect,
    Mirror, Split, LinPattern, CircPattern,
    SkLine, SkRect, SkCircle, SkSlot, SkArc, SkOffset, SkTrim, Extrude,
    Delete, Undo, Redo, Frame,
    // menu / help-palette actions
    Open, Save, SaveAs, ExportStl, ExportPly, ExportBlender, Screenshot, Quit,
    SelectAll, InvertSel, CopyClip, Paste, FrameAll, ToggleOrtho,
    Layout1, Layout2, Layout4, OpenRecovery, QuitDiscard, ExportStlQuit,
    CreatePrim,
    // Embedded item24 component catalog.
    ItemRefresh, ItemPrevious, ItemNext, ItemInsert, ItemDrop,
    // FRAME (aluframe) actions
    FrRail, FrBracket, FrMount, FrExportBom, FrCycleProfile, FrConnect, FrGap, Workshop, Shortcuts, DrawingExport,
    ExportObj, ExportOff, ExportGlb, Export3mf, Nurbs,
    SkPlane,
    // exact timeline (editor_cad.cpp)
    NewExact, ExportStep, ExportIges
};

// One object-tree row.
struct SolidRow {
    uint32_t id = 0; // persistent EditMesh solid id (rows may skip deleted-id gaps)
    std::string label;
    std::string group;
    std::string source;
    std::string details;
    int material = -1; // -1 unknown, -2 mixed
    std::string material_name; // an imported material's own name (id >= kMaterialCount)
    uint32_t tris = 0;
    bool visible = true;
    bool locked = false;
    std::string function; // frame record tag ("", fixed, slides, powered)
    bool taggable = false; // rails and connectors carry a function tag
};

// One bounded result row from the embedded item24 SQLite catalog.
struct ComponentRow {
    std::string definition_id;
    std::string part_number;
    std::string name;
    std::string category;
    int asset_count = 0;
    int ready_asset_count = 0;
    bool ambiguous = false;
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
    uint64_t selection_epoch = 0;

    EditMode* edit_mode = nullptr;
    DisplayMode* display = nullptr;
    bool* snap_on = nullptr;
    bool* gumball_on = nullptr;
    class HdriLibrary* hdri = nullptr;
    float* env_rot_deg = nullptr;
    float* env_gain = nullptr;
    float* env_sat = nullptr;
    float* env_ambient = nullptr;
    // Backdrop visibility/brightness (RENDERED): primary rays only — 0 hides
    // the sky while the model keeps full HDRI lighting.
    float* env_backdrop = nullptr;
    bool* env_ground = nullptr;
    float* env_ground_scale = nullptr; // ground-projection footprint (dome XY)
    float* env_ground_z_scale = nullptr;
    float* env_ground_z_offset = nullptr;
    bool* render_denoise = nullptr;
    bool* environment_open = nullptr;
    Shortcuts* shortcuts = nullptr;
    int* gizmo_space = nullptr;
    bool face_selected = false;
    const Inspection* inspection = nullptr;
    bool* sketch_construction = nullptr;
    int sketch_plane = -1; // out: 0 XY,1 XZ,2 YZ
    int sketch_plane_active = -1; // in: origin plane the open sketch is pinned to
    bool sketch_open = false;     // in: a sketch is pinned (any plane)
    bool sketch_picking = false;  // in: waiting for the plane click
    std::function<void(uint32_t)> component_inspector;
    // When set, the app draws the component tree here instead of the flat
    // object list (a Workshop assembly is bound; DESIGN.md "One tree").
    std::function<void()> tree_panel;
    // The tool palette (every tool as a glyph), drawn at the top of the sidebar.
    std::function<void()> tool_panel;
    // Names the last ImGui item as a click target for agents and reviews.
    std::function<void(const std::string&)> target;
    // The open sketch (or a part's feature list), drawn under the tools while
    // there is one.
    std::function<void()> sketch_panel;
    // The selected timeline feature's values, drawn under the tools.
    std::function<void()> feature_panel;
    int tree_rows = 0;
    std::string tree_title = "COMPONENTS"; // header over tree_panel
    // Headline of the selection panel when the selection is a component.
    std::string selection_title, selection_note;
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

    // COMPONENTS / item24. App owns the query buffer and paged browser model;
    // the UI emits filter/page/insert actions and never owns catalog state.
    bool item_catalog_available = false;
    std::string item_catalog_status;
    char* item_query = nullptr;
    size_t item_query_capacity = 0;
    std::vector<std::string> item_categories;
    int* item_category = nullptr; // 0 = all; otherwise index + 1
    bool* item_ready_only = nullptr;
    std::vector<ComponentRow> item_rows;
    std::string item_selected;
    size_t item_page = 1;
    bool item_can_previous = false;
    bool item_can_next = false;
    bool item_filters_changed = false;
    int clicked_item = -1; // row index within this bounded result page
    // Set only when a catalog drag is delivered onto the 3D viewport.
    std::string item_dropped_definition;

    // FRAME (aluframe, ALUFRAME.md): record counts + active profile. The
    // panel hides itself while alu_available is false.
    bool alu_available = false;
    bool alu_frame_active = false; // a frame is being built: rails exist or a frame tool runs
    int alu_rails = 0, alu_brackets = 0, alu_mounts = 0, alu_open_joints = 0;
    int alu_parts = 0;
    std::string alu_profile;  // active profile display name
    std::string alu_bom_line; // one-line totals summary ("" = no frame yet)
    // Connector palette: which kinds the catalog has for the active line
    // (angle-set, cube, cap, foot). Out: the kind the user clicked.
    bool connector_kinds[4] = {false, false, false, false};
    std::string connector_kind;
    // Out: function tag chosen in the details panel for a frame record
    // (0 clears, 1 fixed, 2 slides, 3 powered; -1 untouched).
    int set_function = -1;
    uint32_t set_function_solid = 0;

    // Material swatch being dragged toward the viewport this frame (-1 =
    // none). The app applies it to whatever is under the cursor on release.
    int drag_material = -1;
    int clicked_solid = -1;
    int toggled_visible = -1; // solid whose eye was clicked
    int toggled_locked = -1;  // solid whose lock was clicked
    std::string toggled_group;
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
    // bottom_y: the lower edge of the viewport it sits in (< 0: the window's).
    int view_cube(float az, float el, bool moving, bool ortho, float left_x, float bottom_y = -1.0f);
    // The bar docked along the bottom of the viewport (timeline, prompt,
    // command line); drawers and the view cube sit above it.
    void set_bottom_bar(float h) { bottom_bar_ = h; }
    float bottom_bar() const { return bottom_bar_; }
    bool platonic_button(const char* label, int kind, bool active, float w,
                         bool show_label = true);
    // Modeling-tool button: a static isometric wireframe diagram of the tool
    // applied to a cube (kind = ToolIconKind in ui.cpp). Hover accents it.
    bool tool_icon(const char* label, const char* tip, int kind, float w,
                   bool show_label = true);
    // Viewport overlays: the four-color MODE strip (square buttons, left
    // edge) and the DISPLAY platonic icons (square, top-right).
    void viewport_overlays(SidebarState& s);
    // Top menu bar (FILE / EDIT / VIEW / MODEL / HELP with command search).
    // Sets s.action / live pointers like the sidebar; returns the bar height.
    float main_menu(SidebarState& s, bool* sidebar_open);
    void help_palette(SidebarState& s);
    void environment_drawer(SidebarState& s);
    void material_controls(SidebarState& s);
    void shortcuts_page(Shortcuts& shortcuts);
    bool shortcut_key(int key, int mods, Shortcuts& shortcuts);
    void toggle_shortcuts() { shortcuts_open_ = !shortcuts_open_; shortcut_capture_ = -1; }
    bool shortcuts_open() const { return shortcuts_open_; }

    bool wants_mouse() const { return ImGui::GetIO().WantCaptureMouse; }
    // Only while typing in a text field — nav focus must not eat shortcuts.
    bool wants_keyboard() const { return shortcuts_open_ || ImGui::GetIO().WantTextInput; }

    ImFont* mono() const { return font_mono_; }
    ImFont* mono_big() const { return font_big_; }
    float dpi() const { return dpi_; }

private:
    bool shortcuts_open_ = false;
    int shortcut_capture_ = -1;
    std::string shortcut_status_;
    SelectionReveal selection_reveal_;
    void selection_details(SidebarState& s); // the selection, as the sidebar's last section
    void view_row(SidebarState& s);         // selection modes, display modes, view layouts
    void apply_theme();
    // Segmented-control cell: solid when active, text-only when idle.
    bool segment(const char* label, bool active, const ImVec2& size = ImVec2(0, 0),
                 const theme::C* active_ink = nullptr);

    VkDevice device_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    ImFont* font_mono_ = nullptr;
    ImFont* font_big_ = nullptr;
    float dpi_ = 1.0f;
    float sidebar_w_ = 0.0f; // 0 while hidden
    float menu_h_ = 0.0f;
    float bottom_bar_ = 0.0f;
    bool inited_ = false;
};

} // namespace photon
