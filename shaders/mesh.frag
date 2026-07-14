#version 450

layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec3 v_color;
layout(location = 2) in float v_clip;
layout(location = 3) in vec3 v_world;
layout(location = 0) out vec4 frag_color;

layout(set = 0, binding = 0) uniform Env {
    vec4 sh[9];   // irradiance SH of the active HDRI (cosine-convolved)
    vec4 params;  // x = IBL on, y = intensity, z = rotation about +Z (rad)
} env;

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 light_dir; // xyz = world-space direction TO the light
    vec4 params;    // x = ambient, y = light intensity, z = clip_y, w = alpha (ghosted)
    vec4 eye_mode;  // xyz = world-space eye, w = mode (0 lit, 1 contour)
    mat4 preview;   // (vertex stage)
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
    // Two-sided: face the normal toward the viewer's hemisphere so back faces
    // (CULL_MODE_NONE / inconsistent winding) still shade as solid surfaces.
    vec3 V = normalize(pc.eye_mode.xyz - v_world);
    if (dot(N, V) < 0.0) N = -N;

    float ambient = pc.params.x;
    float intensity = pc.params.y;

    vec3 lit;
    if (env.params.x > 0.5) {
        // --- HDRI diffuse IBL: irradiance SH evaluated at the (rotated) normal.
        float ca = cos(env.params.z), sa = sin(env.params.z);
        vec3 n = vec3(ca * N.x + sa * N.y, -sa * N.x + ca * N.y, N.z);
        vec3 irr = env.sh[0].rgb * 0.282095
                 + env.sh[1].rgb * (0.488603 * n.y)
                 + env.sh[2].rgb * (0.488603 * n.z)
                 + env.sh[3].rgb * (0.488603 * n.x)
                 + env.sh[4].rgb * (1.092548 * n.x * n.y)
                 + env.sh[5].rgb * (1.092548 * n.y * n.z)
                 + env.sh[6].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0))
                 + env.sh[7].rgb * (1.092548 * n.x * n.z)
                 + env.sh[8].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
        irr = max(irr, vec3(0.0));
        // A modest key light keeps face separation crisp on top of the soft IBL.
        float ndl = max(dot(N, L), 0.0);
        lit = v_color * (irr / 3.14159265 * env.params.y + ndl * 0.25 * intensity);
    } else {
        // Fallback: directional + hemispherical fill (no HDRI loaded).
        float ndl = max(dot(N, L), 0.0);
        float wrap = ndl * 0.8 + 0.2;
        float hemi = 0.5 + 0.5 * N.z;
        vec3 fill = mix(vec3(0.10, 0.11, 0.13), vec3(0.020, 0.020, 0.024), hemi) * intensity;
        lit = v_color * (ambient + wrap * intensity * 0.85) + fill;
    }
    float alpha = (pc.params.w > 0.0) ? pc.params.w : 1.0;
    frag_color = vec4(lit, alpha);
}
