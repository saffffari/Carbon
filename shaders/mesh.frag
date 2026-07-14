#version 450

layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec3 v_color;
layout(location = 2) in float v_clip;
layout(location = 0) out vec4 frag_color;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 light_dir; // xyz = world-space direction TO the light
    vec4 params;    // x = ambient, y = light intensity, z = clip_y
} pc;

void main() {
    if (v_clip > 0.5) discard; // ceiling clip

    // Guard a zero/denormal vertex normal: file-supplied normals aren't sanitized
    // on load, and normalize(vec3(0)) is NaN — which would poison bloom + the accum.
    float nlen = length(v_normal);
    vec3 N = (nlen > 1e-8) ? v_normal / nlen : vec3(0.0, 1.0, 0.0);
    vec3 L = normalize(pc.light_dir.xyz);
    // Two-sided: face the normal toward the light hemisphere so back faces (from
    // CULL_MODE_NONE or inconsistent winding) still shade as solid surfaces.
    if (dot(N, L) < 0.0) N = -N;

    float ambient = pc.params.x;
    float intensity = pc.params.y;

    // Half-Lambert wrap: softer terminator than raw N.L, reads as solid 3D.
    float ndl = max(dot(N, L), 0.0);
    float wrap = ndl * 0.5 + 0.5;
    float diffuse = wrap * wrap * intensity;

    // A faint hemispherical sky/ground fill so unlit faces don't go pure ambient-flat.
    float hemi = 0.5 + 0.5 * N.y;
    vec3 fill = mix(vec3(0.10, 0.11, 0.13), vec3(0.020, 0.020, 0.024), hemi) * intensity;

    // Linear HDR out: the pipeline tonemaps downstream — do NOT tonemap here.
    vec3 lit = v_color * (ambient + diffuse) + fill;
    frag_color = vec4(lit, 1.0);
}
