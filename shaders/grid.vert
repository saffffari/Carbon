#version 450
// Construction grid: one quad on the work plane, lines resolved analytically
// in the fragment shader (see grid.frag) so they stay antialiased at any
// zoom and gain a minor/major/axis hierarchy.
layout(location = 0) in vec2 in_uv; // unit quad, -1..1

layout(location = 0) out vec2 v_p;  // plane-local coordinates, world units

layout(push_constant) uniform PC {
    mat4 mvp;      // plane -> clip
    vec4 color;    // linear ink rgb, a = master opacity
    vec4 params;   // x = base pitch, y = half extent, z = NDC depth bias, w = axis alpha
    vec4 weights;  // alpha per level: base/10, base, base*10, base*100
} pc;

void main() {
    v_p = in_uv * pc.params.y;
    vec4 p = pc.mvp * vec4(v_p, 0.0, 1.0);
    // Vulkan depth bias only covers polygons at raster time; pull the plane
    // slightly away from the eye so coplanar faces win.
    p.z += pc.params.z * p.w;
    gl_Position = p;
}
