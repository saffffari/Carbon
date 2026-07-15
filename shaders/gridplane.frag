#version 450
// Adaptive construction grid: MINOR lines at a power-of-ten step chosen from
// the camera distance, MAJOR lines every 10 minors, cross-faded as you zoom
// so detail condenses in and dissolves out instead of popping. Anti-aliased
// with fwidth, depth-tested against the scene, radially faded.
layout(location = 0) in vec3 v_near;
layout(location = 1) in vec3 v_far;
layout(location = 0) out vec4 frag_color;

layout(push_constant) uniform PC {
    mat4 viewproj;
    vec4 cam;    // xyz = eye, w = grid plane z
    vec4 params; // x = scene radius, y = ink alpha
} pc;

// 1px anti-aliased line mask for grid lines of the given step.
float grid_mask(vec2 p, float step_) {
    vec2 c = p / step_;
    vec2 fw = fwidth(c);
    vec2 g = abs(fract(c - 0.5) - 0.5) / fw;
    float line = 1.0 - min(min(g.x, g.y), 1.0);
    // Under a pixel of spacing the AA breaks into dashes — dissolve instead.
    return line * (1.0 - smoothstep(0.25, 0.6, max(fw.x, fw.y)));
}
float axis_mask(float v) {
    float g = abs(v) / fwidth(v);
    return 1.0 - min(g, 1.0);
}

void main() {
    vec3 dir = v_far - v_near;
    float t = (pc.cam.w - v_near.z) / dir.z;
    if (t <= 0.0 || t >= 1.0 || abs(dir.z) < 1e-12) discard;
    vec3 p = v_near + dir * t;

    // Depth so the model occludes the grid (test only, no write).
    vec4 clip = pc.viewproj * vec4(p, 1.0);
    gl_FragDepth = clip.z / clip.w;

    // Step ladder from view distance: zoom in -> finer minors fade up.
    float dist = length(p - pc.cam.xyz);
    float level = log(max(dist, 1e-6) * 0.4) / log(10.0);
    float base = pow(10.0, floor(level));
    float f = fract(level);

    float alpha = pc.params.y;
    float minor = grid_mask(p.xy, base) * (1.0 - f) * 0.65;
    float major = grid_mask(p.xy, base * 10.0) * 0.95;
    float major2 = grid_mask(p.xy, base * 100.0) * f; // next tier eases in
    float ink = max(max(minor, major), major2) * alpha;

    // Radial fade: the plane dissolves before perspective moire begins.
    float fade = 1.0 - smoothstep(dist * 0.0 + pc.params.x * 4.0,
                                  pc.params.x * 22.0, length(p.xy - pc.cam.xy));
    ink *= fade;

    // World axes through the origin, kept quiet (theme RED/GREEN, linear).
    float ax = axis_mask(p.y) * fade; // X axis runs along y == 0
    float ay = axis_mask(p.x) * fade;
    vec3 col = vec3(1.35) * ink;
    col += vec3(0.28, 0.015, 0.014) * ax * 0.5;
    col += vec3(0.012, 0.30, 0.10) * ay * 0.5;
    float a = max(ink, max(ax, ay) * 0.5);
    if (a < 0.003) discard;
    frag_color = vec4(col, a);
}
