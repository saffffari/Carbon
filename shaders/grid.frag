#version 450
layout(location = 0) in vec2 v_p;
layout(location = 0) out vec4 frag_color;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 color;
    vec4 params;
    vec4 weights;
} pc;

// Antialiased coverage of a square lattice with the given pitch. `width_px`
// is the half line width in pixels (0.5 = a one-pixel line). `density`
// reports lattice cells per pixel so callers can fade a lattice that has
// become too fine to read.
float lattice(vec2 p, float pitch, float width_px, out float density) {
    vec2 q = p / pitch;
    vec2 fw = max(fwidth(q), vec2(1e-6));
    density = max(fw.x, fw.y);
    vec2 d = abs(fract(q - 0.5) - 0.5) / fw; // distance to the nearest line, px
    return clamp(width_px + 0.5 - min(d.x, d.y), 0.0, 1.0);
}

void main() {
    const float base = pc.params.x;
    const float ext = pc.params.y;

    // Four decades of lattice (1 / 10 / 100 / 1000 units at base = 10). Each
    // level fades once its cells shrink below ~14 px, so zooming out hands
    // the grid to the next decade instead of filling the screen with hair.
    float a = 0.0;
    float pitch = base * 0.1;
    for (int i = 0; i < 4; ++i) {
        float density;
        float c = lattice(v_p, pitch, i >= 2 ? 0.75 : 0.5, density);
        float fade = 1.0 - smoothstep(0.07, 0.20, density);
        a = max(a, c * pc.weights[i] * fade);
        pitch *= 10.0;
    }

    // Plane axes: neutral ink, a touch heavier. No colors — the grid is a
    // ruler, not a legend.
    vec2 fwp = max(fwidth(v_p), vec2(1e-6));
    vec2 ax = abs(v_p) / fwp;
    float c_axis = clamp(1.0 + 0.5 - min(ax.x, ax.y), 0.0, 1.0);
    a = max(a, c_axis * pc.params.w);

    // Soft radial edge instead of a hard square rim.
    float r = length(v_p) / ext;
    a *= (1.0 - smoothstep(0.55, 1.0, r)) * pc.color.a;
    if (a < 0.0015) discard;
    frag_color = vec4(pc.color.rgb, a);
}
