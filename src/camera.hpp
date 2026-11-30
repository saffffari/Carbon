#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace photon {

// Orthographic view presets the camera-cube widget can snap to. The first six
// are identity-mapped to the cube's faces (see set_view_preset); Iso is the
// classic 3/4 turntable angle (right-click the cube). None = no preset.
enum class ViewPreset { None = -1, Front, Back, Right, Left, Top, Bottom, Iso };

// Orbit camera, Blender-style "buttery" navigation (Direction B: quaternion
// trackball + smoothing).
//
// The camera keeps a TARGET state (where the input wants it) and a CURRENT
// state (where it actually is). update(dt) eases current -> target every frame
// with framerate-independent exponential smoothing on the orientation (slerp),
// the pivot (lerp) and the distance (log-lerp). That easing is what makes
// flicks feel fluid rather than jerky.
//
// Orientation is a unit quaternion mapping CAMERA-LOCAL axes to WORLD axes:
//   world_right = q*(+X), world_up = q*(+Y), world_back = q*(+Z).
// The eye sits at  pivot + (q*+Z)*distance  and looks at the pivot. Composing
// incremental rotations as quaternions means there is NO gimbal lock and no
// pole flip when looking straight up/down — the whole point of the trackball.
//
// Roll: a free trackball lets roll creep. We re-level CURRENT toward +Y up each
// frame (lock_roll_, on by default) for a turntable feel with a level horizon,
// but because it is done on quaternions there is never a singularity. The
// re-level is hemisphere-preserving: orbiting over a pole leaves the view
// upside-down (like Blender's turntable) instead of snapping it 180° back, so
// a full vertical orbit passes the poles cleanly; turntable yaw reverses while
// upside-down so drags keep following the cursor. Set lock_roll_ = false for
// Blender's free "Trackball" roll.
//
// Public API used by the app is preserved: view(), proj(aspect),
// fit(center,radius,aspect), set_pivot(p), position(), fov_y().
class Camera {
public:
    // --- input-driven target setters (orbit/pan/dolly feed these) -----------

    // Trackball orbit from a screen-space drag delta in pixels (GLFW convention:
    // dx>0 cursor moves right, dy>0 cursor moves down). Accumulates onto the
    // target quaternion in the camera's CURRENT frame, so any orientation is
    // reachable with no gimbal lock.
    void orbit(float dx_px, float dy_px);

    // Pan the pivot in the view plane. dx/dy in pixels; depth-correct so the
    // point under the cursor tracks the cursor 1:1. Uses pan_depth_ (the eye-
    // space distance to the point under the cursor) when set, else the pivot
    // distance.
    void pan(float dx_px, float dy_px, float viewport_h);

    // Dolly toward/away from the pivot, exponentially (scroll = constant ratio).
    void dolly(float scroll);
    // Dolly while zooming toward a world-space cursor point: the pivot slides so
    // the point under the cursor stays put on screen (Blender "zoom to mouse").
    void dolly_to(float scroll, const glm::vec3& cursor_world, bool have_cursor);

    // Tell the camera the scene radius so dolly can floor its distance at a
    // scene-relative minimum (zoom never sticks; it flies through past the floor).
    void set_scene_scale(float radius);

    // Frame a sphere. Snaps current==target (no easing on an explicit fit).
    void fit(const glm::vec3& center, float radius, float aspect);

    // Re-pivot around a world point WITHOUT moving the eye (orbit-around-cursor).
    // Eases by default so a freshly-picked pivot slides in smoothly.
    void set_pivot(const glm::vec3& p);

    // Retarget the turntable orientation to a canonical ortho view (top/front/
    // right/...), keeping the current pivot + distance. Only the TARGET quaternion
    // is set, so update() eases the current orientation into place — the snap
    // glides rather than cutting. Any coasting spin is cancelled so it lands clean.
    void set_view_preset(ViewPreset preset);
    // The same glide, to any view: the eye ends up on `back` from the pivot
    // (optionally a new one) with `up` up on screen. Used to face a sketch.
    void look_along(const glm::vec3& back, const glm::vec3& up, const glm::vec3* pivot = nullptr);

    // Eye-space distance a pan pixel should track (distance to the point under
    // the cursor). <= 0 => fall back to the pivot distance.
    void set_pan_depth(float view_space_dist);

    // Mark the start/end of an orbit drag. On end, the last drag's angular
    // velocity is released as inertia (the target coasts and decays in update()).
    // On start, any residual inertia is cancelled so the grab is dead-on.
    void set_orbiting(bool on);

    // Ease current state toward target state (call once per frame, dt seconds).
    void update(float dt);

    // Instant cut: current := target, no easing (e.g. headless capture).
    void snap();

    // True while still settling — a caller may want to keep redrawing.
    bool settling() const;

    glm::mat4 view() const;       // from CURRENT (smoothed) state
    glm::mat4 proj(float aspect) const;
    glm::vec3 position() const;   // CURRENT (smoothed) eye
    glm::vec3 pivot() const { return t_pivot_; }
    float distance() const { return t_distance_; }

    float fov_y() const { return fov_; }

    // Horizontal NDC shift baked into proj() (+x moves the image right) — used
    // to center the model in the viewport area right of the sidebar. Because it
    // lives inside the projection, everything derived from inverse(proj*view)
    // (picking, snapping, SSAO, path tracing) stays consistent for free.
    void set_ndc_shift(float sx) { ndc_shift_x_ = sx; }

    // Orthographic projection toggle (true ortho — parallel rays, no perspective
    // divergence on pan). The frustum is sized to match the perspective framing at
    // the pivot, so toggling doesn't jump the scale.
    void set_ortho(bool o) { ortho_ = o; }
    bool ortho() const { return ortho_; }

    // True when the view direction is (within tol) straight down a principal axis —
    // i.e. the camera is snapped to one of the six canonical orthographic views, not
    // mid-orbit. Used to gate the X-ray overlay (on-top only in the literal axis views).
    bool is_axis_aligned(float tol_deg = 2.5f) const;

    // Whole-pose serialization (scene files). get returns the TARGET state; set
    // writes the target and snaps so a restored view lands exactly, no easing.
    struct State {
        glm::quat orient{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 pivot{0.0f};
        float distance = 3.0f;
    };
    State get_state() const { return {t_orient_, t_pivot_, t_distance_}; }
    void set_state(const State& s);
    // Recompute near/far for the current distance + a scene radius (the same
    // formula fit() uses). A restored pose (set_state) needs this — otherwise the
    // clip planes are whatever the previous scene left behind.
    void fit_clip(float scene_radius);

    // Rigid shift of the whole rig (pivot AND eye, target AND current) — for edits
    // that translate the world under the camera (origin tools): the view of the
    // moved geometry stays visually identical.
    void translate_rig(const glm::vec3& d);

private:
    // Basis vectors of an orientation quaternion (camera-local -> world).
    static glm::vec3 right_of(const glm::quat& q);
    static glm::vec3 up_of(const glm::quat& q);
    static glm::vec3 back_of(const glm::quat& q);  // view-back: eye = pivot + back*dist
    glm::vec3 cur_position() const;
    void relevel(glm::quat& q) const; // remove roll: keep horizon level (+Y up)

    // --- TARGET state (input writes here) ---
    // Identity placeholder; the app snaps to ViewPreset::Iso (Z-up) at startup.
    glm::quat t_orient_ = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    glm::vec3 t_pivot_{0.0f};
    float t_distance_ = 3.0f;

    // --- CURRENT state (render reads here); eased toward target each frame ---
    glm::quat c_orient_ = t_orient_;
    glm::vec3 c_pivot_ = t_pivot_;
    float c_distance_ = t_distance_;

    // Eye-space distance a pan pixel tracks; <= 0 => use distance.
    float pan_depth_ = 0.0f;

    // --- orbit inertia (Direction C feel layer) -----------------------------
    // A smoothed estimate of the drag's angular velocity, expressed as a rotation
    // axis*rate in the CURRENT camera frame (axis = unit, rate = rad/sec). On
    // release update() keeps applying it to t_orient_, decaying exponentially, so
    // a flick coasts to a stop. Re-armed each orbit() event, cleared on snap/pivot.
    glm::vec3 spin_axis_{0.0f, 1.0f, 0.0f};
    float spin_rate_ = 0.0f;     // rad/sec of residual angular velocity
    bool orbit_active_ = false;  // true between orbit() events within a drag

    // Projection params (not smoothed; fit() sets near/far).
    float fov_ = 0.9f;   // ~51 deg vertical
    bool ortho_ = false; // orthographic projection (vs perspective)
    float near_ = 0.01f;
    float far_ = 2000.0f;
    float ndc_shift_x_ = 0.0f; // post-projection NDC x offset (sidebar framing)

    // Scene radius (set via set_scene_scale); scales the dolly floor so zoom can't stick.
    float scene_scale_ = 1.0f;

    // --- feel knobs ---------------------------------------------------------
    float orbit_rate_ = 0.007f;  // radians of rotation per pixel of drag (matches the app's tuned feel)
    float dolly_rate_ = 0.12f;   // zoom ratio per scroll notch (exponential)
    // Smoothing half-life in seconds: time to close half the gap. Smaller =
    // snappier. ~0.045s gives a responsive but visibly smooth settle.
    float smooth_half_life_ = 0.045f;
    bool lock_roll_ = true;      // re-level to +Y up each frame (turntable feel)
};

} // namespace photon
