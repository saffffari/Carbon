#version 450

layout(set = 0, binding = 0) uniform sampler2D u_hdr;

// Mirrors photon::GradeParams (post.hpp) byte-for-byte. push_constant blocks use
// std430: a vec3 aligns to 16 bytes and occupies 12, so each vec3 here is
// immediately followed by exactly one float to fill a clean 16-byte slot.
layout(push_constant) uniform PC {
    vec3  lift;           // additive shadow shift (per channel), ~[-0.5,0.5]
    float exposure;       // linear multiplier on HDR before grading
    vec3  gamma;          // midtone power (per channel), 1.0 = neutral
    float saturation;     // 1.0 = neutral, 0 = grayscale, >1 = punchier
    vec3  gain;           // highlight multiplier (per channel), 1.0 = neutral
    float contrast;       // 1.0 = neutral, pivots around 0.18 (linear)
    vec3  tint;           // white-balance multiplier (per channel), ~1.0 each
    float vignette;       // 0 = off, 1 = strong darkening at the frame edge
    float vignette_radius;// where the vignette starts (0..1 of half-diagonal)
    float vignette_soft;  // feather width of the vignette falloff
    int   tonemapper;     // 0 = ACES, 1 = AgX-ish, 2 = Reinhard
    float _pad;           // keep the block 16-byte aligned
    uvec4 glass_rects[3]; // five rectangles, each two UNORM16-packed coordinate pairs
} pc;

layout(location = 0) out vec4 frag_color;

const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);

// --- tonemappers ----------------------------------------------------------

// Narkowicz ACES filmic approximation: filmic shoulder, highlights roll off.
vec3 tm_aces(vec3 x) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

// Cheap AgX-ish curve: log2 encode + per-channel sigmoid. Not the full AgX matrix
// pipeline, but gives the gentle, neutral highlight handling AgX is known for.
vec3 tm_agx(vec3 x) {
    x = max(x, 1e-5);
    const float min_ev = -12.47393;
    const float max_ev = 4.026069;
    vec3 v = clamp((log2(x) - min_ev) / (max_ev - min_ev), 0.0, 1.0);
    vec3 v2 = v * v;
    vec3 v4 = v2 * v2;
    v = 15.5 * v4 * v2
        - 40.14 * v4 * v
        + 31.96 * v4
        - 6.868 * v2 * v
        + 0.4298 * v2
        + 0.1191 * v
        - 0.00232;
    return clamp(v, 0.0, 1.0);
}

// Reinhard with luminance-based compression (preserves hue better than per-channel).
vec3 tm_reinhard(vec3 x) {
    float l = dot(x, LUMA);
    float ln = l / (1.0 + l);
    return clamp(x * (l > 1e-5 ? ln / l : 1.0), 0.0, 1.0);
}

// --- main ------------------------------------------------------------------

void main() {
    // 1:1 pixel fetch — HDR target and swapchain share resolution.
    ivec2 px = ivec2(gl_FragCoord.xy);
    vec2 uv = gl_FragCoord.xy / vec2(textureSize(u_hdr, 0));
    bool glass = false;
    for (int i = 0; i < 5; ++i) {
        uvec4 packed = pc.glass_rects[i / 2];
        vec4 r = vec4(unpackUnorm2x16(packed[(i % 2) * 2]),
                      unpackUnorm2x16(packed[(i % 2) * 2 + 1]));
        glass = glass || (r.z > r.x && r.w > r.y &&
                 all(greaterThanEqual(uv, r.xy)) && all(lessThanEqual(uv, r.zw)));
    }

    vec3 c;
    if (glass) {
        // 5x5 binomial blur with spaced taps: a readable ~12 px frost. Only
        // material pixels pay for it; the opaque viewport remains untouched.
        const float weights[5] = float[](1.0, 4.0, 6.0, 4.0, 1.0);
        c = vec3(0.0);
        for (int y = -2; y <= 2; ++y)
            for (int x = -2; x <= 2; ++x)
                c += texelFetch(u_hdr,
                     clamp(px + ivec2(x, y) * 3, ivec2(0), textureSize(u_hdr, 0) - 1), 0).rgb *
                     (weights[x + 2] * weights[y + 2] / 256.0);
    } else {
        c = texelFetch(u_hdr, px, 0).rgb;
    }

    // 1) exposure + white balance (linear scene-referred).
    c *= pc.exposure;
    c *= pc.tint;

    // 2) lift / gamma / gain (ASC-CDL-ish, linear).
    c = c * pc.gain + pc.lift;
    c = max(c, 0.0);
    c = pow(c, max(pc.gamma, vec3(1e-3)));

    // 3) contrast around the 0.18 mid-gray pivot.
    c = (c - 0.18) * pc.contrast + 0.18;
    c = max(c, 0.0);

    // 4) saturation around luma.
    float l = dot(c, LUMA);
    c = mix(vec3(l), c, pc.saturation);
    c = max(c, 0.0);

    // 5) tonemap to display range.
    vec3 mapped;
    if (pc.tonemapper == 1) mapped = tm_agx(c);
    else if (pc.tonemapper == 2) mapped = tm_reinhard(c);
    else mapped = tm_aces(c);

    // 6) vignette: darken toward the frame edge.
    float d = length(uv - 0.5) * 1.41421356; // 0 center .. 1 corner
    float vig = smoothstep(pc.vignette_radius,
                           pc.vignette_radius + max(pc.vignette_soft, 1e-3), d);
    mapped *= mix(1.0, 1.0 - clamp(pc.vignette, 0.0, 1.0), vig);

    // Neutral graphite is the material invariant. Semantic color belongs to
    // controls and state, never the primary panel fill.
    if (glass) mapped = mapped * 0.34 + vec3(0.026);

    frag_color = vec4(mapped, 1.0); // linear-ish; the sRGB swapchain encodes on store
}
