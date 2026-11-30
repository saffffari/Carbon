#include "camera.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp> // glm::angle, glm::axis (GLM_ENABLE_EXPERIMENTAL)
#include <algorithm>
#include <cmath>

namespace photon {

static constexpr float kPi = 3.14159265358979323846f;

// Smoothing: framerate-independent exponential easing. Given a half-life H (the
// time to close half the remaining gap), the per-frame blend factor is
//   a = 1 - 2^(-dt/H) = 1 - exp(-ln2 * dt / H).
// This makes the feel identical at 60, 120 or 144 fps.
static float ease_alpha(float dt, float half_life) {
    if (half_life <= 1e-6f) return 1.0f;
    return 1.0f - std::exp(-0.6931471805599453f * dt / half_life);
}

// --- orbit inertia tuning -------------------------------------------------
// Optional flick-coast. DISABLED by default (kInertiaGain = 0): Blender's
// viewport orbit stops dead on release, which is what "predictable / does what
// you want" means for precise point-cloud inspection — the buttery feel comes
// from the critically-damped smoothing in update(), not from drift. Set
// kInertiaGain in (0,1] (e.g. 0.85) to re-enable a coasting flick; all the
// machinery below stays correct either way.
static constexpr float kInertiaTau   = 0.40f;  // velocity decay time constant (s)
static constexpr float kInertiaGain  = 0.0f;   // fraction of drag speed kept on release (0 = off)
static constexpr float kInertiaStop  = 0.05f;  // rad/sec below which the spin snaps to rest
static constexpr float kVelBlend     = 0.5f;   // smoothing of the per-event velocity estimate
static constexpr float kNominalHz    = 60.0f;  // assumed event rate (no per-event dt in callbacks)

// --- orientation basis (camera-local axis -> world) -----------------------
glm::vec3 Camera::right_of(const glm::quat& q) { return q * glm::vec3(1, 0, 0); }
glm::vec3 Camera::up_of(const glm::quat& q)    { return q * glm::vec3(0, 1, 0); }
glm::vec3 Camera::back_of(const glm::quat& q)  { return q * glm::vec3(0, 0, 1); }

// Build a zero-roll (level-horizon) orientation looking along `fwd`, picking
// the horizontal right axis CLOSEST to `right_hint` rather than always the
// right-side-up one. This is the pole-flip fix: when an orbit carries the view
// over a pole the camera is legitimately upside-down, and re-leveling must
// keep it upside-down instead of snapping 180° around the view axis. Returns
// false (q untouched) when fwd is too close to world ±Z for "level" to mean
// anything. Carbon is a CAD app: the world is Z-UP (STEP/STL/Rhino convention).
static bool level_orient(const glm::vec3& fwd, const glm::vec3& right_hint, glm::quat& q) {
    const glm::vec3 wup{0, 0, 1};
    glm::vec3 right = glm::cross(fwd, wup);
    float rl = glm::length(right);
    if (rl < 1e-4f) return false;
    right /= rl;
    if (glm::dot(right, right_hint) < 0.0f) right = -right; // stay in the current hemisphere
    glm::vec3 up = glm::cross(right, fwd);       // orthonormal, zero roll
    // Columns of the camera-local->world rotation: (+X=right, +Y=up, +Z=back).
    glm::mat3 m(right, up, -fwd);
    q = glm::normalize(glm::quat_cast(m));
    return true;
}

glm::vec3 Camera::cur_position() const {
    return c_pivot_ + back_of(c_orient_) * c_distance_;
}

bool Camera::is_axis_aligned(float tol_deg) const {
    glm::vec3 f = -back_of(c_orient_); // forward (view direction)
    float m = std::max(std::fabs(f.x), std::max(std::fabs(f.y), std::fabs(f.z)));
    return m >= std::cos(glm::radians(tol_deg));
}

glm::vec3 Camera::position() const { return cur_position(); }

glm::mat4 Camera::view() const {
    // Build the view straight from the orientation so the up vector follows the
    // (possibly rolled) trackball — no lookAt(+Y) that would re-introduce a pole
    // singularity. lock_roll_ keeps c_orient_ level, so the horizon stays flat
    // while still being free of gimbal lock.
    glm::vec3 eye = cur_position();
    return glm::lookAt(eye, c_pivot_, up_of(c_orient_));
}

glm::mat4 Camera::proj(float aspect) const {
    // GLM_FORCE_DEPTH_ZERO_TO_ONE is set, so this yields Vulkan [0,1] depth.
    // Y is flipped via a negative-height viewport at draw time (not here).
    // The NDC x shift (sidebar framing) is applied POST-projection so both
    // branches — and every consumer of inverse(proj*view) — agree on it.
    glm::mat4 shift = glm::translate(glm::mat4(1.0f), glm::vec3(ndc_shift_x_, 0.0f, 0.0f));
    // Dolly changes the camera distance without calling fit(). Derive the
    // depth range from the CURRENT (smoothed) pose every frame so zooming out
    // can never carry the pivot or the scene through a stale far plane. Keep
    // the near plane proportional to distance for useful depth precision.
    const float clip_near = std::max(1e-3f, c_distance_ * 0.001f);
    const float clip_far = std::max(clip_near + 1.0f,
                                    c_distance_ + scene_scale_ * 6.0f + 10.0f);
    if (ortho_) {
        // Half-height of the ortho box = the perspective half-height at the pivot
        // distance, so switching projection keeps the framing (and zoom keeps working
        // via c_distance_). Same near/far so the depth range still brackets the scene.
        float h = c_distance_ * std::tan(fov_ * 0.5f);
        float w = h * aspect;
        return shift * glm::ortho(-w, w, -h, h, clip_near, clip_far);
    }
    return shift * glm::perspective(fov_, aspect, clip_near, clip_far);
}

void Camera::relevel(glm::quat& q) const {
    // Remove roll: keep the camera's right axis horizontal (no world-Y in it) so
    // the horizon stays level, without ever hitting a singularity. Hemisphere-
    // preserving (right_hint = the camera's actual right), so a view that has
    // orbited past a pole stays upside-down rather than flipping right-side-up —
    // a full vertical orbit passes the poles cleanly.
    glm::vec3 fwd = -back_of(q);                 // look direction (-Z in world)
    glm::quat lq;
    if (level_orient(fwd, right_of(q), lq)) q = lq;
    // else: looking straight up/down — leave as-is until the pole is passed
}

void Camera::snap() {
    c_orient_ = t_orient_;
    c_pivot_ = t_pivot_;
    c_distance_ = t_distance_;
    spin_rate_ = 0.0f;
    orbit_active_ = false;
}

void Camera::orbit(float dx_px, float dy_px) {
    // Trackball orbit: rotate about the camera's CURRENT local axes. A horizontal
    // drag yaws about world-up-ish (the local up), a vertical drag pitches about
    // the local right. Composing in the current frame and accumulating onto the
    // quaternion means there is no gimbal lock and the poles pass through cleanly.
    //
    // We drive the TARGET orientation; update() slerps the current toward it.
    float ax = -dy_px * orbit_rate_;  // pitch: drag down -> tilt view down
    float ay = -dx_px * orbit_rate_;  // yaw:   drag right -> orbit left (grab feel)

    glm::vec3 right = right_of(t_orient_);
    // For the yaw axis use world-up when roll is locked (turntable: spin stays
    // level no matter the pitch), else the local up (true free trackball).
    glm::vec3 yaw_axis = lock_roll_ ? glm::vec3(0, 0, 1) : up_of(t_orient_);
    // Upside-down (an orbit carried us past a pole): reverse the turntable yaw
    // so a horizontal drag still moves the scene with the cursor (Blender does
    // the same). Without this the yaw feels mirrored while over the top.
    if (lock_roll_ && up_of(t_orient_).z < 0.0f) ay = -ay;

    glm::quat qpitch = glm::angleAxis(ax, right);
    glm::quat qyaw   = glm::angleAxis(ay, yaw_axis);
    // The net rotation this event applies (pre-multiplied: rotates the world axes).
    glm::quat q_event = glm::normalize(qyaw * qpitch);
    t_orient_ = glm::normalize(q_event * t_orient_);

    // --- arm release inertia from this event's angular velocity -------------
    // Convert the event rotation to axis/angle, scale angle by the nominal event
    // rate to a rad/sec velocity, and smooth it. We don't have per-event dt in the
    // GLFW callbacks, so kNominalHz gives a stable, framerate-robust estimate.
    if (orbit_active_) {
        float angle = glm::angle(q_event);            // [0, pi]
        if (angle > 1e-6f) {
            glm::vec3 axis = glm::axis(q_event);       // unit
            float rate = angle * kNominalHz;
            // Blend in world frame: scale old by alignment so a direction change
            // doesn't add stale spin.
            glm::vec3 new_vel = axis * rate;
            glm::vec3 old_vel = spin_axis_ * spin_rate_;
            glm::vec3 vel = glm::mix(old_vel, new_vel, kVelBlend);
            spin_rate_ = glm::length(vel);
            spin_axis_ = (spin_rate_ > 1e-6f) ? vel / spin_rate_ : glm::vec3(0, 1, 0);
        }
    }
    orbit_active_ = true;
}

void Camera::set_orbiting(bool on) {
    if (on) {
        // Drag start: cancel residual coast so the grab is dead-on, and arm the
        // velocity estimator fresh.
        spin_rate_ = 0.0f;
        orbit_active_ = false; // first orbit() event of the drag won't seed velocity
    } else {
        // Drag end: keep a fraction of the last estimated velocity as inertia.
        orbit_active_ = false;
        spin_rate_ *= kInertiaGain;
        if (spin_rate_ < kInertiaStop) spin_rate_ = 0.0f;
    }
}

void Camera::pan(float dx_px, float dy_px, float viewport_h) {
    // Move the pivot in the camera's screen plane so a pixel of drag maps to a
    // consistent world distance. Depth-aware: track the point under the cursor if
    // we have its eye-space depth, else use the pivot distance. Use the TARGET
    // orientation's basis so the pan stays screen-aligned while the view eases.
    glm::vec3 right = right_of(t_orient_);
    glm::vec3 up    = up_of(t_orient_);

    float depth = (pan_depth_ > 0.0f) ? pan_depth_ : t_distance_;
    float world_per_px = 2.0f * depth * std::tan(fov_ * 0.5f) / std::max(viewport_h, 1.0f);

    // dx>0 (cursor right) should grab the scene right -> pivot moves left.
    // dy>0 (cursor down, GLFW) should grab the scene down -> pivot moves up.
    t_pivot_ += (-dx_px * right + dy_px * up) * world_per_px;
}

void Camera::dolly(float scroll) {
    // Exponential so each notch is a constant *ratio* of zoom; zoom speed scales
    // with distance automatically. Floor the distance at a SCENE-RELATIVE minimum
    // (not a tiny absolute) so zoom never asymptotically sticks. Once we reach the
    // floor and keep zooming IN, fly the pivot forward along the view direction so
    // the rig passes THROUGH the scene rather than jamming against the pivot.
    float min_d = scene_scale_ * 0.01f;
    float nd = t_distance_ * std::exp(-scroll * dolly_rate_);
    if (scroll > 0.0f && nd < min_d) {
        t_pivot_ += -back_of(t_orient_) * (min_d - nd); // push-through (view dir = -back)
        t_distance_ = min_d;
    } else {
        t_distance_ = std::max(nd, min_d);
    }
}

void Camera::set_scene_scale(float radius) {
    scene_scale_ = (radius > 1e-4f) ? radius : 1e-4f;
}

void Camera::dolly_to(float scroll, const glm::vec3& cursor_world, bool have_cursor) {
    float old_dist = t_distance_;
    float new_dist = std::max(old_dist * std::exp(-scroll * dolly_rate_), 1e-4f);

    if (!have_cursor) {
        t_distance_ = new_dist;
        return;
    }

    // Zoom toward the cursor: slide the pivot toward the cursor world point by the
    // same fraction we changed distance, so that point keeps its screen position.
    //   pivot' = cursor + ratio*(pivot - cursor)
    // Then re-derive distance/orientation about the new pivot from the UNCHANGED
    // current eye, so there is no pop, and let update() ease it in.
    float ratio = new_dist / std::max(old_dist, 1e-6f); // <1 when zooming in
    glm::vec3 eye = cur_position();
    glm::vec3 new_pivot = cursor_world + (t_pivot_ - cursor_world) * ratio;

    glm::vec3 v = eye - new_pivot;
    float d = glm::length(v);
    if (d < 1e-4f) { t_distance_ = new_dist; return; }

    t_pivot_ = new_pivot;
    t_distance_ = d;
    // Orientation that looks from eye toward new_pivot, preserving level roll
    // and the current hemisphere (no flip if we're zooming while upside-down).
    level_orient(-v / d, right_of(t_orient_), t_orient_);
}

void Camera::set_pivot(const glm::vec3& p) {
    // Re-pivot WITHOUT moving the eye: keep the current eye, recompute distance and
    // orientation about the new pivot. We retarget (not snap) so a freshly-picked
    // pivot eases in smoothly; because the eye is preserved there is no view jump.
    glm::vec3 eye = cur_position();
    glm::vec3 v = eye - p;
    float d = glm::length(v);
    if (d < 1e-4f) return;

    // A re-pivot shouldn't fling the view: cancel any coasting spin.
    spin_rate_ = 0.0f;

    t_pivot_ = p;
    t_distance_ = d;
    // Level-roll orientation toward the new pivot, hemisphere-preserving so a
    // pivot picked while the view is upside-down doesn't snap it right-side-up.
    level_orient(-v / d, right_of(t_orient_), t_orient_);
    // The CURRENT eye must stay exactly put this instant (no pop): solve the
    // current pivot/distance that reproduce the same eye under the current
    // orientation, then ease pivot/distance toward target over the next frames.
    glm::vec3 cv = eye - c_pivot_;
    float cd = glm::length(cv);
    if (cd > 1e-4f) {
        c_distance_ = cd;
        level_orient(-cv / cd, right_of(c_orient_), c_orient_);
    }
}

void Camera::set_view_preset(ViewPreset preset) {
    if (preset == ViewPreset::None) return;

    // The eye sits at pivot + back*distance, so `back` (= q*+Z) is the direction
    // from the pivot toward the eye. For each preset we want the eye to sit on a
    // canonical axis looking at the pivot — i.e. choose the back vector, then a
    // level-roll up that has no world-Y in the camera's right axis.
    // Z-up CAD presets (Rhino convention): Front looks from -Y, Top from +Z.
    glm::vec3 back{0, -1, 0};  // default = front (eye on -Y, looking +Y)
    glm::vec3 up{0, 0, 1};
    switch (preset) {
    case ViewPreset::Front:  back = {0, -1, 0}; up = {0, 0, 1}; break;
    case ViewPreset::Back:   back = {0, 1, 0};  up = {0, 0, 1}; break;
    case ViewPreset::Right:  back = {1, 0, 0};  up = {0, 0, 1}; break;
    case ViewPreset::Left:   back = {-1, 0, 0}; up = {0, 0, 1}; break;
    // For top/bottom the look direction is colinear with world-Z, so pick an
    // unambiguous up in the XY plane (+Y up on screen, matching Rhino's Top).
    case ViewPreset::Top:    back = {0, 0, 1};  up = {0, 1, 0}; break;
    case ViewPreset::Bottom: back = {0, 0, -1}; up = {0, 1, 0}; break;
    // Classic 3/4 turntable: eye front-right-above, looking down at the pivot.
    case ViewPreset::Iso:    back = glm::normalize(glm::vec3(1.0f, -1.0f, 0.8f));
                             up = {0, 0, 1}; break;
    default: break;
    }

    glm::vec3 fwd = -back;                       // view direction
    glm::vec3 right = glm::cross(fwd, up);
    float rl = glm::length(right);
    if (rl < 1e-4f) return;                      // degenerate (shouldn't happen)
    right /= rl;
    glm::vec3 ortho_up = glm::cross(right, fwd); // orthonormal, zero roll
    // Columns of camera-local -> world: (+X=right, +Y=up, +Z=back).
    glm::mat3 m(right, ortho_up, -fwd);
    glm::quat target = glm::normalize(glm::quat_cast(m));

    // Take the short way around: flip sign if it eases the long way (double-cover).
    if (glm::dot(c_orient_, target) < 0.0f) target = -target;

    spin_rate_ = 0.0f;     // don't fling past the preset
    orbit_active_ = false;
    t_orient_ = target;    // current eases toward this in update()
}

void Camera::look_along(const glm::vec3& back_in, const glm::vec3& up_in, const glm::vec3* pivot) {
    const float bl = glm::length(back_in);
    if (bl < 1e-6f) return;
    const glm::vec3 back = back_in / bl;
    glm::vec3 fwd = -back;
    glm::vec3 right = glm::cross(fwd, up_in);
    float rl = glm::length(right);
    if (rl < 1e-4f) { // up along the view: any perpendicular will do
        right = glm::cross(fwd, std::fabs(fwd.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0));
        rl = glm::length(right);
        if (rl < 1e-4f) return;
    }
    right /= rl;
    const glm::vec3 ortho_up = glm::cross(right, fwd);
    glm::quat target = glm::normalize(glm::quat_cast(glm::mat3(right, ortho_up, -fwd)));
    if (glm::dot(c_orient_, target) < 0.0f) target = -target;
    spin_rate_ = 0.0f;
    orbit_active_ = false;
    t_orient_ = target;
    if (pivot) t_pivot_ = *pivot;
}

void Camera::set_state(const State& s) {
    t_orient_ = glm::normalize(s.orient);
    t_pivot_ = s.pivot;
    t_distance_ = std::max(s.distance, 1e-4f);
    spin_rate_ = 0.0f;
    snap();
}

void Camera::fit_clip(float scene_radius) {
    if (scene_radius <= 0.0f) scene_radius = 1.0f;
    near_ = std::max(1e-3f, t_distance_ * 0.001f);
    far_ = t_distance_ + scene_radius * 6.0f + 10.0f;
}

void Camera::translate_rig(const glm::vec3& d) {
    t_pivot_ += d;
    c_pivot_ += d; // eye = pivot + back*distance, so the eye rides along exactly
}

void Camera::set_pan_depth(float view_space_dist) {
    if (std::isfinite(view_space_dist) && view_space_dist > 1e-3f)
        pan_depth_ = view_space_dist;
    else
        pan_depth_ = 0.0f;
}

void Camera::update(float dt) {
    if (dt <= 0.0f) dt = 1.0f / 60.0f;
    dt = std::min(dt, 0.1f); // clamp huge stalls (alt-tab) so easing can't lurch

    // --- orbit inertia: coast the TARGET orientation, decaying exponentially --
    // Only coasts after a release (set_orbiting(false)); during an active drag
    // orbit_active_ is true and the target is driven directly by orbit() instead.
    if (!orbit_active_ && spin_rate_ > kInertiaStop) {
        glm::quat q_coast = glm::angleAxis(spin_rate_ * dt, spin_axis_);
        t_orient_ = glm::normalize(q_coast * t_orient_);
        spin_rate_ *= std::exp(-dt / kInertiaTau);
        if (spin_rate_ < kInertiaStop) spin_rate_ = 0.0f;
    }

    float a = ease_alpha(dt, smooth_half_life_);

    // Orientation: slerp the short way (shortMix handles the double-cover sign).
    c_orient_ = glm::normalize(glm::slerp(c_orient_, t_orient_, a));
    if (lock_roll_) {
        // Keep both target and current level so roll can never creep in.
        relevel(t_orient_);
        relevel(c_orient_);
    }

    // Pivot: simple lerp.
    c_pivot_ += (t_pivot_ - c_pivot_) * a;

    // Distance: log-lerp so it eases as a constant ratio (exponential feel) and
    // stays strictly positive (never crosses through the pivot).
    if (c_distance_ > 0.0f && t_distance_ > 0.0f) {
        float lc = std::log(c_distance_);
        float lt = std::log(t_distance_);
        c_distance_ = std::exp(lc + (lt - lc) * a);
    } else {
        c_distance_ += (t_distance_ - c_distance_) * a;
    }
    c_distance_ = std::max(c_distance_, 1e-4f);
}

bool Camera::settling() const {
    const float eps_ang = 1e-4f;   // ~0.006 deg
    const float eps_pos = 1e-5f;
    if (spin_rate_ > kInertiaStop) return true;
    if (glm::abs(glm::dot(c_orient_, t_orient_)) < 1.0f - eps_ang) return true;
    if (glm::length(t_pivot_ - c_pivot_) > eps_pos) return true;
    if (std::fabs(t_distance_ - c_distance_) > c_distance_ * 1e-4f) return true;
    return false;
}

void Camera::fit(const glm::vec3& center, float radius, float aspect) {
    if (radius <= 0.0f) radius = 1.0f;
    // Fit the sphere to the tighter of vertical / horizontal FOV.
    float vfov = fov_;
    float hfov = 2.0f * std::atan(std::tan(vfov * 0.5f) * std::max(aspect, 0.01f));
    float fit_fov = std::min(vfov, hfov);

    t_pivot_ = center;
    t_distance_ = radius / std::sin(fit_fov * 0.5f) * 1.15f; // a little breathing room
    near_ = std::max(1e-3f, t_distance_ * 0.001f);
    far_ = t_distance_ + radius * 6.0f + 10.0f;

    spin_rate_ = 0.0f; // a fit shouldn't keep coasting
    if (lock_roll_) relevel(t_orient_);
    // An explicit fit eases in from wherever we are (keeps the viewing angle).
    // Call snap() instead of returning here if you want an instant cut.
}

} // namespace photon
