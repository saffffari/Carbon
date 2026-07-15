#version 450
// Fullscreen triangle that unprojects itself onto the world: near/far points
// are affine in NDC (camera-plane points are linear in screen x,y), so the
// rasterizer interpolates an EXACT ray for every pixel of the current view.
layout(push_constant) uniform PC {
    mat4 viewproj;
    vec4 cam;    // xyz = eye, w = grid plane z
    vec4 params; // x = scene radius, y = ink alpha, z/w unused
} pc;

layout(location = 0) out vec3 v_near;
layout(location = 1) out vec3 v_far;

void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    vec2 ndc = p * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);
    mat4 inv = inverse(pc.viewproj);
    vec4 n = inv * vec4(ndc, 0.0, 1.0);
    vec4 f = inv * vec4(ndc, 1.0, 1.0);
    v_near = n.xyz / n.w;
    v_far = f.xyz / f.w;
}
