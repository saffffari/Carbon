#version 450

layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec3 v_color;
layout(location = 2) in float v_clip;
layout(location = 3) in vec3 v_world;
layout(location = 0) out vec4 frag_color;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 light_dir; // xyz = world-space direction TO the light
    vec4 params;    // x = ambient, y = light intensity, z = clip_y, w = alpha (ghosted)
    vec4 eye_mode;  // xyz = world-space eye, w = mode (0 lit, 1 contour)
} pc;

void main() {
    if (v_clip > 0.5) discard; // ceiling clip

    // Guard a zero/denormal vertex normal: file-supplied normals aren't sanitized
    // on load, and normalize(vec3(0)) is NaN — which would poison bloom + the accum.
    float nlen = length(v_normal);
    vec3 N = (nlen > 1e-8) ? v_normal / nlen : vec3(0.0, 1.0, 0.0);

    // CONTOUR mode (wireframe view of smooth surfaces): ink only where the
    // surface grazes the view direction — a view-dependent silhouette band.
    if (pc.eye_mode.w > 0.5) {
        vec3 V = normalize(pc.eye_mode.xyz - v_world);
        float ndv = abs(dot(N, V));
        if (ndv > 0.32) discard;
        // Band edge softening via the ink level (no blending in this pipeline).
        float t = 1.0 - smoothstep(0.18, 0.32, ndv);
        frag_color = vec4(vec3(1.6) * max(t, 0.35), 1.0);
        return;
    }

    vec3 L = normalize(pc.light_dir.xyz);
    // Two-sided: face the normal toward the light hemisphere so back faces (from
    // CULL_MODE_NONE or inconsistent winding) still shade as solid surfaces.
    if (dot(N, L) < 0.0) N = -N;

    float ambient = pc.params.x;
    float intensity = pc.params.y;

    // Mostly-directional lambert with a soft wrap floor: crisper face separation
    // than pure half-Lambert (a CAD part should read as distinct planes).
    float ndl = max(dot(N, L), 0.0);
    float wrap = ndl * 0.8 + 0.2;
    float diffuse = wrap * intensity * 0.85;

    // A faint hemispherical sky/ground fill so unlit faces don't go pure ambient-flat.
    float hemi = 0.5 + 0.5 * N.z; // Z-up world
    vec3 fill = mix(vec3(0.10, 0.11, 0.13), vec3(0.020, 0.020, 0.024), hemi) * intensity;

    // Linear HDR out: the pipeline tonemaps downstream — do NOT tonemap here.
    vec3 lit = v_color * (ambient + diffuse) + fill;
    float alpha = (pc.params.w > 0.0) ? pc.params.w : 1.0;
    frag_color = vec4(lit, alpha);
}
