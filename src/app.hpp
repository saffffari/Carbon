#pragma once
#include "camera.hpp"
#include "edit_mesh.hpp"
#include "hdri.hpp"
#include "bg_pass.hpp"
#include "line_renderer.hpp"
#include "mesh.hpp"
#include "accum_pass.hpp"
#include "mesh_renderer.hpp"
#include "rt.hpp"
#include "post.hpp"
#include "snap.hpp"
#include "ssao.hpp"
#include "ui.hpp"
#include "vk_context.hpp"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct GLFWwindow;

namespace photon {

// Rhino-style modal commands. Nicknames: M move, C copy, R rotate, alt+R
// rotate3d, S scale, alt+S scale1d, P pushpull.
enum class Cmd { None, Move, Copy, Rotate, Rotate3D, Scale, Scale1D, PushPull };

// The 6Photon application: one window, the Vulkan context, a mesh renderer, an
// orbit camera, the OP-1 HUD, and the frame loop. A CLI arg or drag-and-drop
// opens a model. Built as a lightweight default opener for STEP/STL/OBJ/PLY
// that can also nudge geometry (tab-cycled edit modes, Rhino-style commands).
class App {
public:
    // autoshot: render a few frames, save one PNG, then exit (headless smoke test).
    // start_mode: initial display mode (for --mode smoke tests); -1 = default.
    // mat_all: assign this material preset to everything on load (--mat smoke
    // tests; -1 = leave DEFAULT).
    void run(const std::string& initial_file, bool autoshot = false, int start_mode = -1,
             const std::string& start_env = "", int start_emode = -1, int mat_all = -1);

private:
    void init_window();
    void main_loop();
    void cleanup();

    void load_file(const std::string& path);
    void refit();
    void refit_selection(); // frame the selection, or everything if none
    void select_all();
    void invert_selection();
    void copy_selection();
    void paste_clipboard();
    void open_file_dialog();
    void poll_file_dialog();
    void export_mesh(bool ply);
    // Crash insurance: every 5 min of dirty state, the WHOLE edit mesh dumps
    // to a single recovery slot (never the original file). FILE > OPEN
    // RECOVERY brings it back after a crash.
    void save_recovery();
    bool load_recovery();
    static std::string recovery_path();
    // Multi-view: 1 / 2 / 4 tiled views. camera_ IS the active view; the
    // others sleep in views_[] and swap in when the cursor enters their tile.
    void set_view_layout(int n);
    void compute_view_rects(int ww, int wh);
    int view_at(float x, float y) const;
    void switch_view(int i);
    void refresh_active_vp(int ww, int wh); // C: frame the whole scene

    // Re-derive GPU data from the EditMesh (render soup + feature edges) after
    // any geometry or topology change.
    void rebuild_render_data();

    // --- editor (editor.cpp) -------------------------------------------------
    void update_editor(int fb_w, int fb_h);   // hover + snap + clicks + preview
    void draw_editor_overlay();               // ImGui glyphs: selection, snaps, readout
    void start_command(Cmd c);
    void advance_command();                   // click / enter progresses the stage
    void cancel_command(bool restore);
    void commit_edit(const glm::mat4& M, bool keep_selection = false);
    bool transform_active() const;
    void reset_transform_state();
    void apply_numeric();
    void begin_drag_flags();
    void push_undo();
    void undo();
    void redo();
    void delete_selection();
    void selection_verts(std::vector<uint32_t>* out) const;
    void cursor_ray(glm::vec3* ro, glm::vec3* rd) const;
    int pick(EditMode mode) const;            // id under cursor (-1 = none)
    static void on_char(GLFWwindow*, unsigned int codepoint);

    // Navigation picks are serviced once per frame (a blocking depth read), not
    // in input callbacks — same contract as Photon's update_camera_nav.
    void update_camera_nav(int fb_w, int fb_h);
    bool cursor_world_point(int fb_w, int fb_h, glm::vec3* out);

    static void on_framebuffer_size(GLFWwindow*, int w, int h);
    static void on_drop(GLFWwindow*, int count, const char** paths);
    static void on_key(GLFWwindow*, int key, int scancode, int action, int mods);
    static void on_mouse_button(GLFWwindow*, int button, int action, int mods);
    static void on_cursor_pos(GLFWwindow*, double x, double y);
    static void on_scroll(GLFWwindow*, double xoff, double yoff);

    GLFWwindow* window_ = nullptr;
    VkContext ctx_;
    MeshRenderer mesh_renderer_;
    BgPass bg_;
    LineRenderer lines_;
    LineRenderer grid_;
    uint32_t grid_axis_x_first_ = 0; // vertex offsets of the colored axis segments
    uint32_t grid_axis_y_first_ = 0;
    bool show_grid_ = true;
    void rebuild_grid();
    float sidebar_w_px_ = 0.0f; // 0 = default (1/4 window); persisted
    bool show_gumball_ = true;  // persisted
    float grid_step_ = 1.0f;    // minor grid pitch (gumball snap quantum)

    // --- gumball: always-on transform gizmo riding the selection -------------
    struct GumballDrag {
        int kind = 0;            // 0 none, 1 move, 2 rotate, 3 scale
        int axis = 0;            // 0 X, 1 Y, 2 Z
        float grab_s = 0.0f;     // move: axis param at grab
        float grab_ang = 0.0f;   // rotate: cursor screen angle at grab
        float accum = 0.0f;      // rotate: accumulated angle
        float sign = 1.0f;       // rotate: screen-CCW orientation vs axis
        float grab_px = 1.0f;    // scale: cursor distance at grab
    };
    GumballDrag gum_;
    glm::vec3 gum_center_{0.0f};
    bool gum_valid_ = false;
    bool gum_try_ = false;      // LMB pressed: attempt a grab this frame
    bool gum_release_ = false;  // LMB released while dragging
    float gum_value_ = 0.0f;    // live readout
    void update_gumball();      // center + drag update + grab/release handling
    int gumball_hit(const glm::vec2& px) const; // kind*4+axis, or -1
    void draw_gumball(struct ImDrawList* dl);

    // Tiny key=value settings at ~/.config/6photon/settings.
    void load_settings();
    void save_settings();
    SsaoPass ssao_;
    HdriLibrary hdri_;
    RtPass rt_;
    AccumPass accum_;
    bool rt_ok_ = false;
    TonemapPass tonemap_;
    Ui ui_;
    Camera camera_;

    EditMesh emesh_;                      // CAD source of truth
    Mesh mesh_;                           // derived render soup (uploaded)
    std::vector<uint32_t> render_tri_src_; // render tri -> EditMesh tri (picking)
    std::vector<uint32_t> vert_src_;       // render vert -> EditMesh vert (flags)
    std::vector<uint32_t> feature_verts_;  // grabbable corners (point mode)
    SnapEngine snap_;

    // --- selection -------------------------------------------------------------
    std::vector<uint32_t> sel_;           // ids; meaning depends on sel_kind_
    EditMesh clip_mesh_;                  // ctrl+C geometry snapshot (cross-file safe)
    std::atomic<bool> dialog_active_{false}; // ctrl+O picker (background thread)
    std::thread dialog_thread_;
    std::mutex dialog_mx_;
    std::string dialog_path_;
    EditMode sel_kind_ = EditMode::Object;
    int hover_ = -1;

    // --- modal command state -----------------------------------------------------
    Cmd cmd_ = Cmd::None;
    int cmd_stage_ = 0;
    glm::vec3 cmd_base_{0.0f};   // base/center/origin point
    glm::vec3 cmd_dir_{0.0f};    // pushpull normal / live move direction
    glm::vec3 cmd_axis_{0.0f, 0.0f, 1.0f}; // rotate/scale1d axis
    glm::vec3 cmd_ref_{0.0f};    // rotate/scale reference point
    float cmd_value_ = 0.0f;     // live readout (dist / deg / factor)
    glm::mat4 preview_{1.0f};
    bool preview_active_ = false;
    std::vector<uint32_t> cmd_verts_;
    std::vector<uint8_t> moving_flags_;   // per EditMesh vert
    EditMesh backup_;                     // pre-command state (cancel + undo)
    std::string numbuf_;                  // typed numeric entry
    std::string hint_;                    // command line hint
    SnapHit cur_snap_;
    std::vector<EditMesh> undo_stack_, redo_stack_;

    bool click_pending_ = false;
    bool click_shift_ = false;
    // Rhino-style marquee: LMB drag on empty space. Left-to-right = window
    // (fully inside), right-to-left = crossing (touching). In window coords.
    bool lmb_down_ = false;
    bool marquee_ = false;
    bool marquee_finalize_ = false;
    glm::vec2 marquee_a_{0.0f}, marquee_b_{0.0f};
    glm::mat4 last_vp_{1.0f};
    glm::vec2 last_viewport_{1.0f, 1.0f};
    Camera views_[4];
    int active_view_ = 0;
    int view_layout_ = 1;       // 1 | 2 | 4 (persisted)
    bool show_hidden_ = true;   // hidden-line overlay, any display mode (persisted)
    int units_ = 0;             // 0 mm, 1 in, 2 m (persisted)
    float unit_scale() const { return units_ == 1 ? 25.4f : (units_ == 2 ? 1000.0f : 1.0f); }
    const char* unit_label() const { return units_ == 1 ? "IN" : (units_ == 2 ? "M" : "MM"); }
    void add_primitive(int kind, float a, float b, float c);
    float panel_obj_h_ = 0.0f;  // sidebar panel heights; 0 = auto (persisted)
    float panel_mat_h_ = 0.0f;
    float panel_env_h_ = 0.0f;
    int view_count_ = 1;        // effective this frame (PT forces 1)
    glm::vec4 view_rects_[4];   // logical window px: x, y, w, h

    // Occlusion flags for overlay glyphs (feature verts), so hidden points
    // draw dimmed instead of full-strength through surfaces. Recomputed when
    // the view or geometry changes (cheap ray casts, cached while orbiting
    // big models).
    // Per-solid visibility/lock (index = connectivity solid id; carried
    // best-effort across topology rebuilds — stable object identity is the
    // parenting task's job).
    std::vector<uint8_t> solid_hidden_;
    std::vector<uint8_t> solid_locked_;
    std::vector<uint32_t> vert_solid_; // vert -> owning solid (overlay filters)

    std::vector<uint8_t> vert_occluded_;
    glm::mat4 occl_vp_{0.0f};
    uint64_t occl_rev_ = ~0ull;
    void update_occlusion();

    // Path-trace accumulation: restart the average on ANY visible change.
    uint32_t accum_count_ = 0;
    uint64_t geometry_rev_ = 0;
    uint64_t prev_geom_rev_ = ~0ull;
    glm::mat4 prev_pt_vp_{0.0f};
    int prev_env_ = -1;
    float prev_env_gain_ = -1.0f, prev_env_rot_ = -1.0f;
    float prev_env_sat_ = -1.0f, prev_env_amb_ = -1.0f;
    bool prev_env_ground_ = false;
    float prev_env_ground_z_scale_ = -1.0f;
    float prev_env_ground_z_offset_ = 2.0f;
    uint32_t prev_pt_w_ = 0, prev_pt_h_ = 0;

    DisplayMode display_ = DisplayMode::Shaded;
    EditMode edit_mode_ = EditMode::Object;
    bool snap_on_ = true; // snapping is ON by default — the whole point
    GradeParams grade_;
    bool show_ui_ = true; // H (or the chevron) collapses the sidebar to an edge tab
    float env_rot_deg_ = 0.0f;
    float env_gain_ = 1.0f;
    bool env_ground_ = false;  // HDRI ground projection (dome + shadow floor)
    float env_ground_z_scale_ = 1.0f;  // projected floor footprint multiplier
    float env_ground_z_offset_ = 0.0f; // floor shift from model min, in scene radii
    float env_sat_ = 1.0f;     // HDRI saturation grade (1 = as shot)
    float env_ambient_ = 0.05f; // white dome fill; lifts shadows (env-scaled)

    std::string current_path_; // full path of the open file
    bool dirty_ = false;           // edits since load/export (gates autosave + exit prompt)
    bool exit_prompt_ = false;     // "unsaved edits" modal is up
    bool quit_confirmed_ = false;
    double last_autosave_ = 0.0;   // glfwGetTime of the last recovery write
    std::string file_name_;    // stem, for the HUD
    float scene_radius_ = 1.0f;
    bool light_object_ = true; // mean albedo is light -> edges draw in dark ink

    bool autoshot_ = false;
    int mat_all_ = -1; // --mat N: preset applied to everything on load
    bool screenshot_pending_ = false;
    uint64_t frame_no_ = 0;
    float fps_ema_ = 60.0f;

    // Mouse interaction: RMB/MMB orbit, Shift+orbit pans, scroll dollies.
    // LMB is reserved for selection/commands. Double-RMB re-pivots.
    bool orbiting_ = false;
    bool panning_ = false;
    double last_x_ = 0.0, last_y_ = 0.0;
    double last_rclick_time_ = -1e9;
    double last_rclick_x_ = 0.0, last_rclick_y_ = 0.0;

    bool pivot_pick_pending_ = false;
    bool zoom_pick_pending_ = false;
    bool pan_depth_pending_ = false;

    int width_ = 1600;
    int height_ = 950;
};

} // namespace photon
