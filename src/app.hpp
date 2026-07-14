#pragma once
#include "camera.hpp"
#include "edit_mesh.hpp"
#include "hdri.hpp"
#include "line_renderer.hpp"
#include "mesh.hpp"
#include "mesh_renderer.hpp"
#include "post.hpp"
#include "ssao.hpp"
#include "ui.hpp"
#include "vk_context.hpp"

#include <string>
#include <vector>

struct GLFWwindow;

namespace photon {

// The 6Photon application: one window, the Vulkan context, a mesh renderer, an
// orbit camera, the OP-1 HUD, and the frame loop. A CLI arg or drag-and-drop
// opens a model. Built as a lightweight default opener for STEP/STL/OBJ/PLY
// that can also nudge geometry (tab-cycled edit modes, Rhino-style commands).
class App {
public:
    // autoshot: render a few frames, save one PNG, then exit (headless smoke test).
    // start_mode: initial display mode (for --mode smoke tests); -1 = default.
    void run(const std::string& initial_file, bool autoshot = false, int start_mode = -1);

private:
    void init_window();
    void main_loop();
    void cleanup();

    void load_file(const std::string& path);
    void refit(); // C: frame the whole scene

    // Re-derive GPU data from the EditMesh (render soup + feature edges) after
    // any geometry or topology change.
    void rebuild_render_data();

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
    LineRenderer lines_;
    SsaoPass ssao_;
    HdriLibrary hdri_;
    TonemapPass tonemap_;
    Ui ui_;
    Camera camera_;

    EditMesh emesh_;                      // CAD source of truth
    Mesh mesh_;                           // derived render soup (uploaded)
    std::vector<uint32_t> render_tri_src_; // render tri -> EditMesh tri (picking)

    DisplayMode display_ = DisplayMode::Shaded;
    EditMode edit_mode_ = EditMode::Object;
    bool snap_on_ = true; // snapping is ON by default — the whole point
    GradeParams grade_;
    bool show_env_panel_ = false;
    float env_rot_deg_ = 0.0f;
    float env_gain_ = 1.0f;

    std::string current_path_; // full path of the open file
    std::string file_name_;    // stem, for the HUD
    float scene_radius_ = 1.0f;

    bool autoshot_ = false;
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
