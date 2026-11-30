#version 450
// Construction grid: ONE triangle that covers the viewport. grid.frag casts
// each pixel's ray onto the work plane, so the plane is endless, reaches the
// horizon in every view and does not depend on the far clip plane.
layout(location = 0) out vec2 v_ndc;

void main() {
    // (-1,-1), (3,-1), (-1,3)
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0;
    v_ndc = p;
    gl_Position = vec4(p, 0.5, 1.0); // depth comes from gl_FragDepth
}
