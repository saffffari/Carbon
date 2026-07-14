#version 450
// Studio backdrop: a vertical gradient in linear HDR — the void reads as a
// lit surface, never as nothing. Drawn first into the HDR target, no depth.
layout(location = 0) out vec4 frag_color;

layout(push_constant) uniform PC {
    vec4 top;    // linear rgb; a = 1/framebuffer_height
    vec4 bottom; // linear rgb
} pc;

void main() {
    float t = smoothstep(0.0, 1.0, gl_FragCoord.y * pc.top.a);
    frag_color = vec4(mix(pc.top.rgb, pc.bottom.rgb, t), 1.0);
}
