#version 450

layout(location = 0) in vec3 in_pos;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 color;  // linear HDR line color (rgb) * intensity, a = alpha
    vec4 params; // x = NDC depth bias (pulls lines toward the eye; z-fight guard)
} pc;

void main() {
    vec4 p = pc.mvp * vec4(in_pos, 1.0);
    // Vulkan depth bias only covers polygons, so bias line depth in-shader.
    p.z -= pc.params.x * p.w;
    gl_Position = p;
}
