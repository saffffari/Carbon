#version 450
layout(location = 0) in vec2 v_ndc;
layout(location = 0) out vec4 frag_color;

layout(push_constant) uniform PC {
    mat4 inv_mvp;  // clip -> plane-local; the plane is local z = 0
    vec4 color;    // linear ink rgb, a = master opacity
    vec4 params;   // x base pitch, y cell px where a decade is finest, z NDC depth bias, w axis alpha
    vec4 weights;  // alpha per decade, finest to coarsest
} pc;

// Coverage of one family of parallel lines u = k * pitch, where one pixel
// spans `fw` plane units across them. `half_px` is the half line width.
float lines(float u, float fw, float pitch, float half_px) {
    float d = abs(fract(u / pitch - 0.5) - 0.5) * pitch / fw; // px to the nearest line
    return clamp(half_px + 0.5 - d, 0.0, 1.0);
}

// Four decades of one line family (real units: base * 10^k), chosen per pixel
// from how much plane one pixel covers across those lines. The finest decade
// sits at ~cell_px between lines and fades out as they close up; each coarser
// decade carries the next heavier weight. The choice is continuous in zoom and
// in distance, so zooming out or looking toward the horizon hands the grid to
// coarser decades without a pop and it never runs out at any scale.
float family(float u, float fw, float base, float cell_px) {
    float lod = log2(max(fw, 1e-12) * cell_px / base) * 0.30103; // log10
    float k = floor(lod);
    float s = smoothstep(0.0, 0.45, lod - k);
    float pitch = base * pow(10.0, k);
    float a = 0.0;
    float coarser_weight = 0.0; // weight of the decade below, 0 under the finest
    for (int i = 0; i < 4; ++i) {
        float w = mix(pc.weights[i], coarser_weight, s);
        coarser_weight = pc.weights[i];
        a = max(a, lines(u, fw, pitch, i >= 2 ? 0.75 : 0.5) * w);
        pitch *= 10.0;
    }
    return a;
}

void main() {
    const mat4 m = pc.inv_mvp;
    // Where this pixel's ray meets the plane: the plane-local z of
    // m * (x, y, z, 1) is linear in the NDC depth z, so solve for z directly.
    float den = m[2][2];
    bool hit = abs(den) > 1e-30;
    float z = hit ? -(m[0][2] * v_ndc.x + m[1][2] * v_ndc.y + m[3][2]) / den : 0.0;
    vec4 l = m * vec4(v_ndc, z, 1.0);
    // In front of the near plane, and in front of the eye (w < 0 is behind it).
    hit = hit && z >= 0.0 && l.w > 0.0;
    vec2 p = l.xy / max(abs(l.w), 1e-30);

    // How steeply the ray meets the plane; fades the grid into the horizon
    // instead of letting it shimmer there.
    vec4 n0 = m * vec4(v_ndc, 0.0, 1.0);
    vec4 n1 = m * vec4(v_ndc, 1.0, 1.0);
    vec3 dir = n1.xyz / n1.w - n0.xyz / n0.w;
    float horizon = smoothstep(0.0, 0.035, abs(dir.z) / max(length(dir), 1e-30));

    vec2 fw = max(fwidth(p), vec2(1e-12));
    float a = max(family(p.x, fw.x, pc.params.x, pc.params.y),
                  family(p.y, fw.y, pc.params.x, pc.params.y));

    // Plane axes: neutral ink, a touch heavier. No colors — the grid is a
    // ruler, not a legend.
    vec2 ax = abs(p) / fw;
    a = max(a, clamp(1.5 - min(ax.x, ax.y), 0.0, 1.0) * pc.params.w);

    a *= horizon * pc.color.a;
    if (!hit || a < 0.0015) discard;
    // Beyond the far plane the grid still draws, at the far depth: nothing
    // there can hide it, and anything nearer still does.
    gl_FragDepth = min(z + pc.params.z, 1.0);
    frag_color = vec4(pc.color.rgb, a);
}
