#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec4 in_color; // R8G8B8A8_UNORM -> [0,1]

layout(push_constant) uniform PC {
    mat4 mvp;       // proj * view (model = identity)
    vec4 light_dir; // xyz = world-space direction TO the light
    vec4 params;    // x = ambient, y = light intensity, z = clip_y, w = alpha
    vec4 eye_mode;  // xyz = world-space eye, w = mode (0 lit, 1 contour)
    mat4 preview;   // live edit preview, applied to verts flagged alpha==0
} pc;

layout(location = 0) out vec3 v_normal; // world-space (model = identity)
layout(location = 1) out vec3 v_color;
layout(location = 2) out float v_clip;  // >0.5 => fragment discards (ceiling clip)
layout(location = 3) out vec3 v_world;

void main() {
    // Verts flagged by the editor (alpha == 0) ride the live preview transform;
    // everything else is world-space identity. Confirm bakes it on the CPU.
    bool moving = in_color.a < 0.5;
    vec3 wp = moving ? vec3(pc.preview * vec4(in_pos, 1.0)) : in_pos;
    gl_Position = pc.mvp * vec4(wp, 1.0);
    v_normal = moving ? mat3(pc.preview) * in_normal : in_normal;
    v_color = in_color.rgb;
    v_clip = (wp.z > pc.params.z) ? 1.0 : 0.0; // ceiling clip (world Z)
    v_world = wp;
}
