#version 450

layout(location = 0) in vec4 in_pos; // xyz = world, w = moving flag

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 color;  // linear HDR line color (rgb) * intensity, a = alpha
    vec4 params; // x = NDC depth bias (pulls lines toward the eye; z-fight guard)
    mat4 preview;
} pc;

void main() {
    vec3 wp = (in_pos.w > 0.5) ? vec3(pc.preview * vec4(in_pos.xyz, 1.0)) : in_pos.xyz;
    vec4 p = pc.mvp * vec4(wp, 1.0);
    // Vulkan depth bias only covers polygons, so bias line depth in-shader.
    p.z -= pc.params.x * p.w;
    gl_Position = p;
}
