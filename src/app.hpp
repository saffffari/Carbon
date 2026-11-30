#pragma once
#include "alu/doc.hpp"
#include "alu/drag.hpp"
#include "blender_export.hpp"
#include "camera.hpp"
#include "edit_mesh.hpp"
#include "geom/ops.hpp"
#include "hdri.hpp"
#include "item_browser.hpp"
#include "item_catalog.hpp"
#include "bg_pass.hpp"
#include "line_renderer.hpp"
#include "grid_renderer.hpp"
#include "mesh.hpp"
#include "accum_pass.hpp"
#include "mesh_renderer.hpp"
#include "rt.hpp"
#include "post.hpp"
#include "snap.hpp"
#include "ssao.hpp"
#include "sketch/part.hpp"
#include "cad/model.hpp"
#include "step_import_job.hpp"
#include "ui.hpp"
#include "workshop.hpp"
#include "agent_bridge.hpp"
#include "inspection.hpp"
#include "drawing_export.hpp"
#include "nurbs_panel.hpp"
#include "rechner/tree.hpp"
#include "vk_context.hpp"

#include <atomic>
#include <cstdint>
#include <map>
#include <future>
#include <array>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct GLFWwindow;

namespace photon {

// Rhino-style modal commands. Nicknames: M move, C copy, R rotate, alt+R
// rotate3d, S scale, alt+S scale1d, P pushpull. The geometry commands (from
// Chamfer on) run through the Photon Geometry operation boundary
// (geom::evaluate) instead of the matrix-preview machinery: X chamfer,
// D hole, I inset, U union, alt+U subtract, alt+I intersect, alt+M mirror,
// V split, alt+P linear pattern, alt+C circular pattern.
// Sketch commands (editor_sketch.cpp) draw closed 2D profiles on a work
// plane pinned from a planar face (or the world grid): L line/polyline,
// B rectangle, K circle, T slot, A arc (continues the polyline), alt+O
// offset profile, alt+T trim (last loop cuts the others), E extrude.
// Q asks for the work plane first (an origin plane or a flat face, with an
// optional typed offset) and pins it for the whole sketch.
// Frame commands (editor_frame.cpp, ALUFRAME.md) build aluminum-profile
// constructions: W rail (click-drag along a snapped axis; on a selected rail:
// retype length), J angle bracket on an open butt joint, N mount a part's
// hole onto a T-slot.
enum class Cmd {
    None, Move, Copy, Rotate, Rotate3D, Scale, Scale1D, PushPull,
    Chamfer, Hole, Inset, Union, Subtract, Intersect, Mirror, Split,
    LinPattern, CircPattern,
    SkLine, SkRect, SkCircle, SkSlot, SkArc, SkOffset, SkTrim, Extrude,
    SkSpline, SkPolygon, SkFillet, SkProject,
    FrRail, FrBracket, FrMount, FrConnect, FrGap,
    SkPlane,
    Cad // an exact-timeline tool (editor_cad.cpp); the tool itself is cad_tool_
};

// Exact-document tools that are not lowered from the mesh commands
// (editor_cad.cpp). Each one gathers picks and typed values, then commits one
// timeline feature.
enum class CadTool {
    None, Fillet, Shell, Draft, Revolve, Sweep, Loft,
    Curve, Polyline, ControlCurve, Circle3D, Helix,
    Box, Cylinder, Sphere, Cone, Torus,
    LoftSrf, PlanarSrf, Patch, EdgeSrf, ExtrudeCrv, RevolveSrf, Sweep1,
    Thicken, OffsetSrf
};

// The Carbon application: one window, the Vulkan context, a mesh renderer, an
// orbit camera, the OP-1 HUD, and the frame loop. A CLI arg or drag-and-drop
// opens a model. Built as a lightweight default opener for STEP/STL/OBJ/PLY
// that can also nudge geometry (tab-cycled edit modes, Rhino-style commands).
namespace icons { enum class Icon : uint8_t; }
void draw_icon_sheet(); // CARBON_ICON_SHEET=1: every glyph, for review (app_toolbar.cpp)

class App {
public:
    // autoshot: render a few frames, save one PNG, then exit (headless smoke test).
    // start_mode: initial display mode (for --mode smoke tests); -1 = default.
    // mat_all: assign this material preset to everything on load (--mat smoke
    // tests; -1 = leave DEFAULT).
    void run(const std::string& initial_file, bool autoshot = false, int start_mode = -1,
             const std::string& start_env = "", int start_emode = -1, int mat_all = -1);

private:
    Shortcuts shortcuts_;
    Workshop workshop_;
    bool environment_open_ = false;
    bool render_denoise_ = true;
    NurbsPanel nurbs_panel_;
    bool nurbs_open_ = false;
    struct NurbsRevision {
        nurbs::Surface surface;
        bool active = false;
        uint32_t solid = EditMesh::kNone;
        std::string source;
    };
    NurbsRevision nurbs_state_;
    std::vector<NurbsRevision> nurbs_undo_, nurbs_redo_;
    uint64_t nurbs_geometry_revision_ = ~0ull;
    void draw_nurbs_editor();
    bool open_nurbs(const std::string& path);
    bool publish_nurbs(bool new_surface, const std::string& source = {});
    bool pick_nurbs_control();
    void nurbs_capture_undo();
    void nurbs_restore_undo(bool redo);
    void nurbs_finish_restore();
    AgentBridge agent_bridge_;
    alu::JValue agent_request(const alu::JValue& request);
    std::string last_screenshot_path_;
    int gizmo_space_ = 0; // 0 face on a face selection, 1 world, 2 geometric object frame
    std::array<glm::vec3,3> gum_axes_{{{1,0,0},{0,1,0},{0,0,1}}};
    uint64_t gum_basis_revision_ = ~0ull;
    uint64_t gum_basis_selection_ = 0;
    int gum_basis_space_ = -1;
    glm::vec3 gum_cached_center_{};
    bool gum_cached_selection_valid_ = false;
    Inspection inspection_;
    DrawingExport drawing_export_;
    bool workshop_bound_ = false;
    uint64_t workshop_geometry_revision_ = 0;
    std::vector<uint8_t> workshop_base_materials_;
    std::vector<SolidRow> ui_solid_cache_;
    uint64_t ui_stats_revision_ = ~0ull;
    std::string ui_bom_summary_, ui_bom_detail_;
    size_t ui_alu_open_joints_ = 0;
    uint64_t inspection_revision_ = ~0ull, inspection_selection_ = 0;
    bool click_ctrl_ = false;
    void init_window();
    void main_loop();
    void cleanup();

    struct PendingStepLoad;
    void load_file(const std::string& path);
    void poll_step_load();
    // Drag and drop (app_drop.cpp): a dropped file comes in where it was
    // dropped; a .carbon, or anything dropped on an empty window, opens.
    struct DropResult {
        bool ok = false;
        cad::ImportF im;
        std::string err;
    };
    struct DropJob {
        std::string path, name;
        glm::vec3 at{0.0f};
        double t0 = 0.0;
        std::future<DropResult> result;
    };
    std::vector<DropJob> drop_jobs_; // exact imports being read off the main thread
    void drop_files(const std::vector<std::string>& files);
    bool drop_point(glm::vec3* out) const;
    bool insert_dropped(const std::string& path, const glm::vec3& at, float* width);
    void place_on(EditMesh* m, const glm::vec3& at) const;
    bool cad_insert_import(const cad::ImportF& im, const std::string& name, const glm::vec3& at, float* width,
                           const std::vector<int>* piece_material = nullptr,
                           const std::vector<ImportedMaterial>* table = nullptr);
    bool cad_insert_mesh(const std::string& path, const glm::vec3& at, float* width);
    void poll_drops();
    void cancel_step_load(const std::string& status = {});
    bool begin_step_load(PendingStepLoad request);
    void finish_loaded_file(const std::string& path, EditMesh loaded,
                            bool append_to_frame);
    void finish_prepared_file(const std::string& path,
                              PreparedStepMesh prepared);
    void finish_inserted_item(EditMesh loaded, const PendingStepLoad& request);
    void refit();
    void refit_selection(); // frame the selection, or everything if none
    void select_all();
    void invert_selection();
    void copy_selection();
    void paste_clipboard();
    void open_file_dialog();
    void poll_file_dialog();
    // Save / Save As / Export. Save writes straight back to the current file
    // when it is an on-disk mesh we can author (.stl/.ply); everything else —
    // new documents, Save As, exports, and non-writable sources like STEP —
    // opens a native save dialog (kdialog/zenity, same worker thread as Open).
    void save_document(bool save_as);
    void export_dialog(bool ply);
    // `directory` (optional) is the new package directory to write; without it
    // the package lands beside the document as <document>-blender.
    bool export_blender_package(const std::string& directory = {});
    void init_item_catalog();
    void apply_item_catalog_filters();
    void insert_selected_item(bool begin_move = false);
    void save_file_dialog(const std::string& suggest, int purpose);
    bool write_mesh_file(const std::string& path, bool update_current);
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
    void rebuild_solid_runs(); // solid -> index runs for the selection / hover tint

    // --- editor (editor.cpp) -------------------------------------------------
    void update_editor(int fb_w, int fb_h);   // hover + snap + clicks + preview
    void draw_editor_overlay();               // ImGui glyphs: selection, snaps, readout
    void start_command(Cmd c);
    void advance_command();                   // click / enter progresses the stage
    void cancel_command(bool restore);
    void commit_edit(const glm::mat4& M, bool keep_selection = false);
    // --- geometry commands (editor_ops.cpp): typed ops through geom::evaluate
    static bool is_geom_cmd(Cmd c);
    void start_geom_command(Cmd c);   // stage setup + argument gathering
    void geom_click();                // LMB advances face/point stages
    void geom_enter();                // ENTER consumes numbuf_ (may be empty)
    // Evaluate + publish: on success swaps in the new revision, pushes one
    // undo entry, selects new bodies, reports timing; on failure shows the
    // stable status label and keeps the command alive. `base` overrides the
    // input snapshot (PushPull evaluates against its pre-prepare backup).
    bool commit_geom_op(const geom::GeometryOp& op, const std::string& ok_hint,
                        const EditMesh* base = nullptr);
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
    // Window-space cursor. Reads GLFW unless an agent injected a position
    // (carbon_input), which lets scripted sessions drive the real pick,
    // marquee and command paths without a physical pointer.
    void cursor_pos(double* x, double* y) const;
    bool agent_cursor_ = false;
    double agent_cursor_x_ = 0.0, agent_cursor_y_ = 0.0;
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
    GridRenderer grid_;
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

    // Tiny key=value settings at ~/.config/carbon/settings.
    void load_settings();
    void save_settings();
    SsaoPass ssao_;
    HdriLibrary hdri_;
    RtPass rt_;
    AccumPass accum_;
    bool rt_ok_ = false;
    TonemapPass tonemap_;
    Ui ui_;
    item24::ItemCatalog item_catalog_;
    item24::ItemBrowser item_browser_{60};
    std::array<char, 192> item_query_{};
    int item_category_ = 0; // 0 = all; browser categories are 1-based in UI
    bool item_ready_only_ = false;
    std::string item_catalog_status_;
    Camera camera_;

    struct PendingStepLoad {
        enum class Kind { None, OpenFile, InsertItem } kind = Kind::None;
        enum class Phase { CacheProbe, Worker, CacheRestore } phase =
            Phase::CacheProbe;
        std::string path;
        std::uint64_t geometry_revision = 0;
        bool append_to_frame = false;
        bool begin_move = false;
        bool place = false;          // dropped: set its footprint on place_at
        glm::vec3 place_at{0.0f};
        std::string item_name;
        std::string item_category;
        std::string item_supplier;
        std::string item_definition_id;
        std::string item_part_number;

        bool active() const { return kind != Kind::None; }
    };
    PendingStepLoad pending_step_;
    StepImportJob step_process_;
    StepMeshDecodeJob step_decode_;

    EditMesh emesh_;                      // CAD source of truth
    Mesh mesh_;                           // derived render soup (uploaded)
    std::vector<uint32_t> render_tri_src_; // render tri -> EditMesh tri (picking)
    std::vector<std::vector<glm::uvec2>> solid_runs_; // solid -> its index runs (tints)
    std::vector<glm::uvec2> tint_runs_;               // scratch for one tint draw
    std::vector<uint32_t> vert_src_;       // render vert -> EditMesh vert (flags)
    std::vector<uint32_t> feature_verts_;  // grabbable corners (point mode)
    SnapEngine snap_;

    // --- selection -------------------------------------------------------------
    uint64_t selection_epoch_ = 0;
    std::vector<uint32_t> sel_;           // ids; meaning depends on sel_kind_
    EditMesh clip_mesh_;                  // ctrl+C geometry snapshot (cross-file safe)
    std::atomic<bool> dialog_active_{false}; // file picker (background thread)
    std::thread dialog_thread_;
    std::mutex dialog_mx_;
    std::string dialog_path_;
    // What the completed dialog result means: 0 open, 1 save (rebinds the
    // document to the chosen path), 2 export STL copy, 3 export PLY copy.
    int dialog_purpose_ = 0;
    bool quit_after_save_ = false; // exit-prompt SAVE & QUIT path
    EditMode sel_kind_ = EditMode::Object;
    int hover_ = -1;
    int mat_drag_ = -1; // material swatch mid-drag toward the viewport

    // --- modal command state -----------------------------------------------------
    Cmd cmd_ = Cmd::None;
    int cmd_stage_ = 0;
    glm::vec3 cmd_base_{0.0f};   // base/center/origin point
    glm::vec3 cmd_dir_{0.0f};    // pushpull normal / live move direction
    glm::vec3 cmd_axis_{0.0f, 0.0f, 1.0f}; // rotate/scale1d axis
    glm::vec3 cmd_ref_{0.0f};    // rotate/scale reference point
    float cmd_value_ = 0.0f;     // live readout (dist / deg / factor)
    // Geometry-command scratch: target face, staged values (dia/width...),
    // instance count, and a picked frame — double precision (canonical op
    // intent), converted from typed units at entry.
    uint32_t op_face_ = 0xffffffffu;
    double op_dval_[2] = {0.0, 0.0};
    uint32_t op_count_ = 0;
    glm::dvec3 op_origin_{0.0};
    glm::dvec3 op_normal_{0.0, 0.0, 1.0};

    // --- aluframe state (editor_frame.cpp, ALUFRAME.md) ------------------------
    // Parametric records are the source of truth; the solids they materialize
    // in emesh_ are derived caches tracked by alu_solids_. Records ride the
    // undo stack in lockstep with the mesh revisions.
    alu::AluDoc alu_;
    alu::AluCatalog alu_cat_;
    int alu_cat_state_ = 0; // 0 not tried, 1 ok, -1 failed (warned once)
    std::vector<std::pair<uint32_t, uint32_t>> alu_solids_; // {alu id, solid id}
    struct AluRev {
        alu::AluDoc doc;
        std::vector<std::pair<uint32_t, uint32_t>> map;
    };
    std::vector<AluRev> alu_undo_, alu_redo_;
    alu::AluMount mount_pending_;      // FrMount staging (bolts, then seat)
    uint32_t mount_solid_ = 0xffffffffu;
    glm::dmat4 mount_xf_{1.0};         // live seating transform (preview)
    bool mount_hits_ = false;          // AABB overlap warning this frame
    uint32_t rail_snap_host_ = 0;       // rail owning a new-rail start snap
    std::string connect_kind_;          // FrConnect: catalog part kind being placed
    // Solid -> source file of the import that brought it in (mount records
    // persist the path so .aluframe reloads can re-import the part).
    std::vector<std::pair<uint32_t, std::string>> import_src_;
    // Catalog identity for inserted supplier parts. Geometry still lives in
    // EditMesh, but per-solid provenance survives the Blender hand-off.
    std::vector<BlenderEntityMetadata> catalog_import_meta_;
    static bool is_frame_cmd(Cmd c);
    const alu::AluCatalog* alu_catalog();     // lazy-loads; warns once on failure
    void start_frame_command(Cmd c);
    void frame_click();
    void frame_enter();
    void draw_frame_overlay(struct ImDrawList* dl);
    uint32_t alu_of_solid(uint32_t solid) const; // alu id or 0
    void alu_bind(uint32_t alu_id);              // map alu id -> new bodies (sel_)
    void alu_on_delete(const std::vector<uint32_t>& solids);
    void alu_on_matrix(const std::vector<uint32_t>& solids, const glm::mat4& M);
    void alu_clear();
    void alu_register_import(uint32_t first_solid, const std::string& path);
    void alu_open(const std::string& path);      // .aluframe -> regenerated scene
    bool alu_save(const std::string& path);
    void alu_export_bom();
    std::vector<alu::JointHit> alu_open_joints() const; // joints without brackets
    // Seat one angle-bracket set on `hit` (one undo step); `left` feeds the hint.
    bool alu_seat_bracket(const alu::JointHit& hit, size_t left);
    // Catalog part of `kind` for the active profile's line (dims matched when possible).
    const alu::AluPartSpec* connector_part(const std::string& kind) const;
    bool alu_place_end_connector(uint32_t rail_id, int end, const alu::AluPartSpec& part);
    // Rail end under the cursor (within a pick tolerance); false when none.
    bool pick_rail_end(uint32_t* rail, int* end, glm::vec3* world) const;
    void start_connector(const std::string& kind); // palette: angle-set, cube, cap, foot
    void rearm_rail_run(const std::string& lead);  // RAIL stays armed after a commit
    void rearm_connect(const std::string& lead);   // CONNECT stays armed after a placement
    bool set_frame_function(uint32_t solid, const std::string& function); // tag, one undo step
    bool alu_mount_seat(const alu::AluMount& m, glm::dmat4* out) const;
    void solid_verts(uint32_t solid, std::vector<uint32_t>* out) const;
    // Rail edits (a handle drag, a retyped length, GAP) through one record
    // path: alu::plan_rail_edit says what follows, the solids move through
    // the geometry boundary, records and mesh publish as one undo step.
    bool alu_commit_rails(const std::vector<alu::AluRail>& edited, const std::string& label,
                          bool keep_selection);

    // --- rail handles (editor_frame.cpp, ALUFRAME.md "Handles") ---------------
    // A selected rail, and any rail under the pointer, shows a handle at each
    // end (stretch along its axis) and one on its body (slide along it and
    // across the plane it was laid in). Like the gumball this needs no
    // command: LMB grabs, the flagged verts ride preview_ on the GPU (records
    // are untouched until release), a typed number is exact, Escape restores.
    struct RailDrag {
        bool active = false;    // a handle is held
        bool moved = false;     // past the drag threshold: the preview runs
        uint32_t rail = 0;      // alu id of the dragged rail
        int handle = 0;         // 0 start end, 1 far end, 2 body
        glm::vec2 press_px{0.0f};
        glm::dvec3 grab{0.0};   // end: the end point; body: where the ray met the slide plane
        double grab_t = 0.0;    // end: pointer parameter along the axis at the press
        glm::dvec3 d1{0.0}, d2{0.0}, n{0.0}; // end: d1 = outward axis; body: slide plane
        alu::AluRail before, now; // the record at the press, and as previewed now
        std::vector<alu::RailSnap> targets; // end drag: fixed for the whole drag
        alu::RailSnap snap, snap2;          // what the preview landed on (body: along, across)
        double value = 0.0;     // end: length; body: offset along the dominant direction
        int dominant = 0;       // body: 0 along d1, 1 along d2
        int lead = 0;           // which snap the glyph, the pulse and the words show (0 snap, 1 snap2)
        bool typed = false;     // the value came from numbuf_
        glm::dvec3 offset{0.0}; // body: applied displacement
        double pulse_t0 = -1e9; // a magnetic snap engaged: when, and where
        glm::dvec3 pulse_at{0.0};
        int64_t pulse_key = 0;
        std::vector<uint32_t> watch; // brackets whose joint this drag can break
    };
    RailDrag rh_;
    bool rh_try_ = false;       // LMB pressed with no command: grab a handle if one is hot
    bool rh_release_ = false;   // LMB released during a handle drag
    uint32_t rh_hot_rail_ = 0;  // handle under the pointer (none: 0)
    int rh_hot_handle_ = -1;
    uint32_t rh_hover_rail_ = 0; // rail whose handles show because the pointer is on it
    float rh_grow_ = 0.0f;      // 0..1: the hot handle growing under the pointer
    int64_t rh_grow_key_ = -1;
    double rh_grow_t_ = 0.0;
    bool rail_handles_own_selection() const; // only rails selected: handles replace the gumball
    void update_rail_handles();              // hover, grab, live drag, release (update_editor)
    void rail_drag_begin(uint32_t rail, int handle);
    void rail_drag_update();
    void rail_drag_finish();
    void rail_drag_enter();                  // Enter during a drag commits it
    void draw_rail_handles(struct ImDrawList* dl);

    // --- sketch state (editor_sketch.cpp) --------------------------------------
    // A lightweight profile on a work plane — NOT a sketch workbench. The
    // plane pins on the first click (planar face under the cursor, else the
    // world grid at the snapped point). Closed loops persist until Escape
    // with no command active, a commit that consumes them, or a file load.
    bool sketch_active_ = false;
    bool sketch_construction_ = false; // next path is reference-only
    bool sketch_path_construction_ = false; // captured when a path starts
    std::vector<std::vector<glm::dvec2>> sketch_refs_; // open reference paths
    geom::PlaneFrame sketch_frame_;
    std::vector<std::vector<glm::dvec2>> sketch_loops_; // closed loops
    std::vector<glm::dvec2> sketch_pts_;                // in-progress polyline
    uint32_t sketch_body_ = 0xffffffffu; // body of the pinned face (kNone = grid)
    static bool is_sketch_cmd(Cmd c);
    void start_sketch_command(Cmd c);
    void sketch_click();
    void sketch_enter();
    void sketch_clear();
    // Pin the work plane from the cursor (face plane or grid). False = no pin.
    bool sketch_pin_plane();
    bool sketch_set_plane(int plane); // 0 XY, 1 XZ, 2 YZ; rejects occupied work planes
    void sketch_finish_path(std::vector<glm::dvec2> path, bool closed);
    glm::dvec2 sketch_cursor() const;  // cursor snapped + projected to the plane
    void draw_sketch_overlay(struct ImDrawList* dl);
    double extrude_drag_value() const; // cursor distance along the plane normal

    // --- parametric sketch (GEOMETRY.md "Parametric sketch features") ----------
    // sk_ holds the entities and solved relations of the sketch being drawn;
    // sketch_loops_ above keeps loops the solver does not own (arc polylines,
    // Offset/Trim results). sk_plane_ says WHAT the pinned plane is (an origin
    // plane, a cap or side of an earlier feature, or fixed numbers), so the
    // feature made from this sketch can follow its parent on replay.
    sketch::Sketch sk_;
    sketch::PlaneRef sk_plane_;
    std::vector<sketch::Sketch> sk_undo_;    // sketch-local undo while it is open
    std::vector<sketch::Ref> sk_sel_;        // clicked entities / points
    sketch::Ref sk_hot_;                     // what the cursor rests on
    glm::vec2 sk_hot_px_{0.0f};              // where the chips anchor
    uint32_t sk_hot_relation_ = 0;           // relation under the cursor or its row
    uint32_t sk_sel_relation_ = 0;           // clicked relation (retype / delete)
    // The dimension a key or chip just applied, and what it was applied to: a
    // number typed next, with the pointer still there, retypes that dimension.
    uint32_t sk_fresh_relation_ = 0;
    sketch::Ref sk_fresh_a_, sk_fresh_b_;
    struct SkGlyph { uint32_t relation; glm::vec4 rect; }; // x0, y0, x1, y1 in window px
    std::vector<SkGlyph> sk_glyphs_;         // where last frame drew each relation
    double sk_escape_armed_ = -1e9;          // time of an Escape that asked to confirm
    sketch::SolveReport sk_report_;          // degrees of freedom of the open sketch
    uint64_t sk_report_stamp_ = ~0ull;       // sk_ edit counter the report belongs to
    uint64_t sk_stamp_ = 0;                  // bumps on every sketch change
    uint32_t sk_edit_feature_ = 0;           // feature whose sketch is open (0: new)
    // A constraint button pressed with nothing fitting selected: the next
    // picks complete it (RelationKind value, -1 none).
    int sk_arm_ = -1;
    bool sk_try_armed(int kind);             // apply `kind` to the selection if it fits
    // The tools that came with arcs and splines (editor_sketch.cpp, end).
    bool sk_arc_tangent_ = false;            // the arc continues a line, tangent to it
    uint32_t sk_arc_from_point_ = sketch::kNone, sk_arc_from_line_ = sketch::kNone;
    glm::dvec2 sk_arc_dir_{1.0, 0.0};
    std::vector<glm::dvec2> sk_spline_pts_;  // fit points clicked so far
    std::vector<uint32_t> sk_spline_snap_;   // ...and the sketch point each landed on
    int sk_polygon_sides_ = 6;
    double sk_fillet_radius_ = 0.0;          // 0: a fifth of the shorter side
    sketch::Ref sk_drag_ref_;                // what a press in an idle sketch grabbed
    bool sk_drag_armed_ = false, sk_dragging_ = false, sk_drag_moved_ = false;
    glm::dvec2 sk_drag_last_{0.0};
    uint32_t sk_chain_start_ = sketch::kNone; // first point of a line chain that went through an arc
    bool sk_chain_after_arc_ = false;         // the line continues from an arc: Enter keeps it open
    void sk_commit_open_line();               // what the line tool has drawn, as open lines
    void sk_arc_click(const glm::dvec2& p, uint32_t on_point);
    bool sk_arc_from_line();
    void sk_spline_click(const glm::dvec2& p, uint32_t on_point);
    void sk_spline_finish(bool closed);
    void sk_polygon_click(const glm::dvec2& p, uint32_t on_point);
    uint32_t sk_corner_at(glm::vec2 cursor) const;
    void sk_fillet_click();
    uint32_t sk_entity_at(glm::vec2 cursor, glm::dvec2* at) const;
    void sk_trim_click();
    void sk_project_click();
    void sketch_drag_update();
    glm::dvec2 sketch_cursor_raw() const;
    void draw_sketch_tool_preview(struct ImDrawList* dl);
    // Polyline bookkeeping until the path is finished: which clicks landed on
    // an existing sketch point, which segments were typed or ortho-locked.
    std::vector<uint32_t> sketch_pts_snap_;  // per vertex: existing point id or kNone
    std::vector<double> sketch_pts_len_;     // per segment: typed length or 0
    std::vector<uint8_t> sketch_pts_ortho_;  // per segment: 0 free, 1 horizontal, 2 vertical
    bool sketch_pts_arc_ = false;            // an arc was inserted: finish as a fixed loop
    uint32_t sketch_snap_point_ = sketch::kNone; // sketch point under the last sketch_cursor()
    sketch::FeatureMode extrude_mode_ = sketch::FeatureMode::NewBody;
    bool extrude_mode_explicit_ = false;     // the user picked the mode (Tab / chip)
    bool extrude_through_ = false;
    int plane_hover_axis_ = -1;              // SkPlane: origin plane under the cursor
    int plane_hover_face_ = -1;              // SkPlane: flat face under the cursor
    bool sketch_begin(const sketch::PlaneRef& plane, uint32_t body);
    void sketch_finish();                    // close the sketch, keep nothing uncommitted
    bool sketch_has_content() const;
    void sk_push_undo();
    bool sk_undo();
    // What the pointer is on: a relation glyph (relation set), else a point,
    // else an entity. glyphs = false skips the glyphs (a drag grabs geometry).
    sketch::Ref sk_pick(glm::vec2 cursor, uint32_t* relation = nullptr, bool glyphs = true) const;
    bool sk_apply(const sketch::Relation& relation);     // add + solve, hint on refusal
    bool sk_apply_text(const std::string& row);
    bool sk_set_value(uint32_t relation, double value_mm_or_deg);
    void sk_delete_selected();
    bool sk_world(const glm::dvec2& p, glm::vec2* px) const;
    bool sk_anchor(sketch::Ref ref, glm::vec2* px) const; // where its chips and marks sit
    uint32_t sk_point_at(const glm::dvec2& p) const;      // existing sketch point there, or kNone
    const sketch::SolveReport& sk_report();
    void sk_bake_to_loops();                 // entities -> fixed loops (Offset / Trim)
    geom::Profile sketch_profile(int* open_paths = nullptr) const; // entities + fixed loops
    bool sketch_idle() const { return sketch_active_ && cmd_ == Cmd::None; }
    bool sketch_idle_click();                // true when the click was consumed
    bool sketch_idle_enter();                // typed number onto the hot entity
    bool sketch_idle_key(int key);           // one-key relation onto the hot entity / pair
    // The entity (or pair) relations are offered for: the clicked ones, the
    // second of a pair may be the one under the pointer.
    void sketch_context(sketch::Ref* a, sketch::Ref* b) const;
    void sketch_update_hover();
    void draw_sketch_entities(struct ImDrawList* dl);
    void draw_plane_picker(struct ImDrawList* dl);
    void draw_sketch_chips();                // ImGui: relation chips, extrude chips
    void plane_pick_click();
    void plane_pick_hover();
    void extrude_commit(double distance);

    // --- sketch features (editor_part.cpp) -------------------------------------
    // part_ is the ordered feature list; part_seed_ the mesh that existed
    // before the first feature. Both ride the undo stack in lockstep with the
    // mesh revision. A committed edit that does not come from the list
    // detaches it (part_detached_): the mesh stays, the features stop being
    // editable until that edit is undone.
    sketch::Part part_;
    std::shared_ptr<const EditMesh> part_seed_; // null = an empty seed
    std::vector<sketch::FeatureState> part_states_;
    bool part_detached_ = false;
    bool part_publishing_ = false;           // push_undo comes from the feature path
    bool part_open_ = true;                  // FEATURES / SKETCH panel visible
    uint32_t part_hot_feature_ = 0;
    std::array<char, 160> sk_row_{};         // "add a relation" text row
    std::string part_path_;                  // .carbon-part this list was opened from / saved to
    struct PartRev {
        sketch::Part part;
        std::shared_ptr<const EditMesh> seed;
        std::vector<sketch::FeatureState> states;
        bool detached = false;
    };
    // Named click targets of this frame's sketch chips and panel rows, in
    // window pixels, so a scripted session can aim real pointer events at
    // them (carbon_part status).
    std::vector<std::pair<std::string, glm::vec2>> ui_targets_;
    void ui_target(const std::string& name);  // records the last ImGui item
    std::string sketch_plane_name(double unit) const; // "XY", "BOX1 F1.TOP", ...
    std::vector<PartRev> part_undo_, part_redo_;
    void part_clear();
    // Replay `candidate` from the seed and publish mesh + list as one undo
    // step; on refusal nothing changes and the hint names the feature.
    // `reseed` makes the current mesh the seed (first feature of a list).
    bool part_publish(sketch::Part candidate, const std::string& ok_hint, bool reseed = false);
    const EditMesh& part_seed_mesh() const;
    bool part_editable() const { return !part_.empty() && !part_detached_; }
    bool part_owns(const std::vector<uint32_t>& solids) const;
    bool part_rename(uint32_t feature, const std::string& name);
    bool part_apply_sketch();                // write the open sketch back to its feature
    alu::JValue part_status_json();          // agent: sketch, features, click targets
    bool part_set_depth(uint32_t feature, double distance, bool through);
    bool part_set_mode(uint32_t feature, sketch::FeatureMode mode);
    bool part_set_dimension(uint32_t feature, uint32_t relation, double value);
    bool part_remove_feature(uint32_t feature);
    bool part_edit_sketch(uint32_t feature); // reopen a feature's sketch
    bool part_save(const std::string& path, bool replace);
    bool part_open(const std::string& path);
    void part_note_material(const std::vector<uint32_t>& solids, uint8_t material);
    sketch::PlaneRef part_plane_for_face(uint32_t face) const;
    void draw_part_panel();

    // --- component tree (editor_tree.cpp; DESIGN.md "One tree") ----------------
    // Lives only while a Workshop assembly is bound to the viewport. The
    // records stay in workshop_; this is the view state, and the bridge that
    // keeps the world-baked mesh in step when a pose changes.
    enum class TreeTool { None, HoldPart, HoldHolder, HoldKind };
    rechner::Id tree_active_ = 0;        // 0: the assembly itself
    std::vector<rechner::Id> tree_sel_;  // children of the active component
    rechner::TreeView tree_view_;
    std::unordered_map<rechner::Id, std::vector<uint32_t>> tree_solids_; // component -> own solids
    std::vector<uint8_t> tree_outside_;  // per solid: outside the active component
    std::vector<uint8_t> tree_skip_;     // per solid: a ray passes through (hidden or outside)
    bool tree_focus_ = false;            // something is outside: draw it ghosted
    TreeTool tree_tool_ = TreeTool::None;
    rechner::Id tree_hold_part_ = 0, tree_hold_holder_ = 0;
    glm::dvec3 tree_hold_origin_{0.0}, tree_hold_axis_{0.0, 0.0, 1.0};
    rechner::HoldKind tree_hold_kind_ = rechner::HoldKind::Rigid;
    rechner::Id tree_click_id_ = 0;      // last viewport click, for the double click
    double tree_click_time_ = 0.0;
    rechner::Id tree_row_click_ = 0;     // last row click
    double tree_row_click_time_ = 0.0;
    // The feature list of the made part that is active (read from its
    // .carbon-part; reloaded when the file changes).
    std::string tree_part_file_;
    long long tree_part_stamp_ = 0;
    sketch::Part tree_part_;
    const sketch::Part* tree_made_from(rechner::Id id, uint32_t* body_feature);
    char tree_cell_[3][32] = {};         // value / lower / upper text cells
    rechner::Id tree_cell_for_ = 0;
    std::uint64_t tree_cell_rev_ = ~0ull;
    // Records ride the undo stack with the mesh, like the frame and the part.
    struct WsRev {
        std::shared_ptr<const Workshop::Binding> binding; // null: not bound
        rechner::Id active = 0;
    };
    std::vector<WsRev> ws_undo_, ws_redo_;
    std::shared_ptr<const Workshop::Binding> ws_snapshot_;
    std::uint64_t ws_snapshot_rev_ = ~0ull;
    WsRev tree_snapshot();
    void tree_restore(const WsRev& rev); // after undo/redo swapped the mesh in
    void tree_bind();
    void tree_unbind();
    void tree_rebuild();                 // rebuild render data and stay bound
    void tree_apply_outside();
    std::vector<uint32_t> tree_component_solids(rechner::Id id) const;
    void tree_sync_selection();
    void tree_select(rechner::Id id, bool add);
    void tree_activate(rechner::Id id);
    bool tree_edit(const std::function<bool(rechner::AssemblyDocument&, std::string*)>& edit,
                   const std::string& ok_hint);
    bool tree_visible(rechner::Id id) const;
    void tree_set_visible(const std::vector<rechner::Id>& ids, bool visible);
    rechner::Id tree_value_target() const; // the one selected part that can move
    bool tree_click(bool shift);
    bool tree_key(int key, int mods);
    bool tree_enter();
    bool tree_escape();
    void tree_start_hold();
    bool tree_commit_hold();
    void draw_tree_panel();
    void draw_tree_overlay(); // link glyphs in the viewport
    void draw_tree_strip();   // where you are and how the selected part is held (sidebar)
    alu::JValue tree_status_json();
    glm::mat4 preview_{1.0f};
    bool preview_active_ = false;
    std::vector<uint32_t> cmd_verts_;
    std::vector<uint8_t> moving_flags_;   // per EditMesh vert
    EditMesh backup_;                     // pre-command state (cancel + undo)
    std::string numbuf_;                  // typed numeric entry
    std::string hint_;                    // command line hint
    SnapHit cur_snap_;
    // Tracking anchors acquired by resting the cursor on a snap point while a
    // command runs (most recent first), and the dwell that acquires one.
    std::vector<glm::vec3> snap_acquired_;
    glm::vec3 snap_dwell_p_{0.0f};
    double snap_dwell_t0_ = -1.0;
    Cmd snap_anchor_cmd_ = Cmd::None;
    SnapContext snap_context() const; // construction plane, grid and anchors for this frame
    // Ray accelerator over emesh_, rebuilt on the first cast after a geometry
    // change (hover pick, ON-FACE snap, occlusion, placing points).
    mutable RayBvh ray_bvh_;
    mutable uint64_t ray_bvh_rev_ = ~0ull;
    const RayBvh& bvh() const;
    void snap_dwell(const SnapHit& h);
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
    uint64_t rt_geometry_rev_ = ~0ull;
    uint64_t prev_geom_rev_ = ~0ull;
    glm::mat4 prev_pt_vp_{0.0f};
    int prev_env_ = -1;
    float prev_env_gain_ = -1.0f, prev_env_rot_ = -1.0f;
    float prev_env_sat_ = -1.0f, prev_env_amb_ = -1.0f;
    float prev_env_backdrop_ = -1.0f, prev_env_gscale_ = -1.0f;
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
    float env_backdrop_ = 1.0f;     // primary-ray sky brightness (0 hides it)
    float env_ground_scale_ = 1.0f; // ground-projection dome footprint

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
    // A right click that does not drag (and is not the first of a double
    // click) opens the viewport's context menu a moment after release.
    double rmb_press_t_ = -1e9, rmb_press_x_ = 0.0, rmb_press_y_ = 0.0;
    bool rmb_dragged_ = false, rmb_double_ = false;
    bool ctx_menu_armed_ = false;
    double ctx_menu_t_ = 0.0;
    float ctx_menu_x_ = 0.0f, ctx_menu_y_ = 0.0f;
    void draw_context_menu();
    double last_rclick_x_ = 0.0, last_rclick_y_ = 0.0;

    bool pivot_pick_pending_ = false;
    bool zoom_pick_pending_ = false;
    bool pan_depth_pending_ = false;

    int width_ = 1600;
    int height_ = 950;

    // --- exact document (editor_cad.cpp; GEOMETRY.md "Exact modeling core") ---
    // When cad_mode_ is on, cad_doc_ (the timeline) is the source of truth and
    // emesh_ is its tessellation: one solid per body, one logical face per
    // exact face (EditMesh::Face::seed indexes cad_face_body_/_local_). The
    // mesh commands keep their pointer flow and commit timeline features.
    bool cad_mode_ = false;
    cad::Document cad_doc_;
    std::unique_ptr<cad::Evaluator> cad_eval_;
    cad::Evaluation cad_ev_;
    std::vector<uint32_t> cad_face_body_, cad_face_local_;
    std::vector<cad::Tessellation::Curve> cad_curves_; // curve features and sketch outlines
    std::vector<ExactSnapPoint> cad_snap_points_;      // B-rep snap points of the bodies
    void cad_refresh_snaps();
    std::string cad_path_;                              // the .carbon this document lives in
    struct CadRev {
        cad::Document doc;
        cad::Evaluation ev;
        std::vector<uint32_t> face_body, face_local;
        std::vector<cad::Tessellation::Curve> curves;
        bool mode = false;
    };
    std::vector<CadRev> cad_undo_, cad_redo_;
    uint32_t cad_sel_feature_ = 0;   // the timeline chip that is selected
    uint32_t cad_edit_feature_ = 0;  // the feature whose fields are open
    uint32_t cad_sk_edit_ = 0;       // the sketch feature being re-edited
    cad::PlaneRef cad_sk_plane_;     // what the open sketch's plane is
    cad::PlaneRef cad_plane_pick_;   // a plane a running tool picked (draft neutral)
    CadTool cad_tool_ = CadTool::None;
    std::vector<glm::dvec3> cad_pts_;          // clicked points of the running tool
    std::vector<cad::CurveRef> cad_picks_;     // clicked curves of the running tool
    std::vector<double> cad_vals_;             // typed values of the running tool
    geom::PlaneFrame cad_place_;               // where a primitive or curve sits
    int cad_axis_ = 2;                         // X / Y / Z for revolve axes
    uint32_t cad_axis_entity_ = 0;             // a sketch line as the revolve axis
    int cad_hover_curve_ = -1;                 // index into cad_curves_
    std::array<char, 256> cad_line_{};         // the command line
    bool cad_line_focus_ = false;              // Space put the cursor there
    bool cad_line_open_ = false;
    int cad_line_open_frame_ = 0; // frame it was summoned (focus lands a frame later)
    int cad_line_pick_ = 0;                    // highlighted completion
    std::string cad_last_command_;
    std::vector<std::string> cad_history_;
    std::array<char, 128> cad_field_{};        // the edit panel's active text cell
    std::string cad_field_key_;
    bool cad_timeline_drag_ = false;
    bool cad_params_open_ = true;
    std::array<char, 160> cad_param_row_{};
    void cad_new();
    bool cad_open(const std::string& path);
    bool cad_save(const std::string& path, bool replace);
    bool cad_make_exact();
    // Evaluate `candidate` and publish it with one undo step. A new feature
    // (`added`) that does not build is refused and nothing changes; an edit
    // that breaks a later feature is published and the failure is named.
    bool cad_commit(cad::Document candidate, const std::string& ok_hint, uint32_t added = 0);
    void cad_publish(bool refit);
    void cad_restore(CadRev rev);
    bool cad_commit_geom_op(const geom::GeometryOp& op, const std::string& ok_hint);
    bool cad_commit_edit(const glm::mat4& M);
    bool cad_delete_selection();
    void cad_add_primitive(int kind, float a, float b, float c);
    cad::BodyKey cad_body_of_solid(uint32_t solid) const;
    bool cad_face_of(uint32_t emesh_face, uint32_t* body, uint32_t* face) const;
    bool cad_edge_ref_of(uint32_t emesh_edge, cad::EdgeRef* out) const;
    bool cad_face_ref_of(uint32_t emesh_face, const glm::dvec3& point, cad::FaceRef* out) const;
    std::vector<cad::BodyKey> cad_selected_bodies() const;
    bool cad_sketch_begin(const cad::PlaneRef& plane, uint32_t body);
    bool cad_pin_face(int face);
    bool cad_pin_origin(int axis, double offset);
    void cad_extrude_commit(double distance);
    bool cad_finish_sketch(uint32_t* id = nullptr);
    bool cad_edit_sketch(uint32_t feature);
    cad::SketchF cad_open_sketch() const;
    void start_cad_tool(CadTool t);
    void cad_click();
    void cad_enter();
    bool cad_key(int key, int mods);
    void cad_update_hover();
    bool cad_place_point(glm::dvec3* out) const;
    bool cad_value(double* out, cad::Dim dim);
    bool run_command(const std::string& text);
    double cad_height_at_cursor() const; // along the base normal, for sizing a primitive
    bool cad_size_by_click();            // a click sizes a box / cylinder / sphere
    glm::dvec3 cad_size_anchor_{0.0};    // the last sizing click (heights are measured above it)
    void draw_cad_ui();
    // --- toolbar and prompt (app_toolbar.cpp) -------------------------------------------
    static constexpr float kBottomBar = 34.0f; // timeline + prompt + command line, docked at the bottom
    void draw_tool_palette();   // every tool as a glyph, at the top of the sidebar
    void draw_extrude_options(); // the running extrude's modes, under the tools
    bool prompt_line(std::string* text, float* alpha, bool* running);
    bool toolbar_button(const char* id, icons::Icon icon, bool active, bool enabled, const char* tip,
                        const char* key);
    bool verb_running(const std::string& verb) const;
    void toolbar_run(const std::string& verb);
    std::map<std::string, int> toolbar_pick_; // which member of a tool group the button shows
    std::string hint_last_;                   // the prompt line fades a result after a while
    double hint_t0_ = 0.0;
    void draw_cad_browser();
    void draw_cad_editor();
    void draw_cad_overlay(struct ImDrawList* dl);
    alu::JValue cad_status_json();
    std::string cad_label(double mm) const;
    // Every mesh edge of the exact edge `e` lies on (same two exact faces): a
    // click or a hover means the whole edge, as in Rhino and Fusion.
    const std::vector<uint32_t>& cad_edge_group(uint32_t e) const;
    mutable std::unordered_map<uint64_t, std::vector<uint32_t>> cad_edge_groups_;
    mutable uint64_t cad_edge_groups_rev_ = ~0ull;
};

} // namespace photon
