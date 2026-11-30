#version 450

layout(location = 0) in vec3 v_normal;
layout(location = 1) in vec3 v_color; // r = material id / 255 (presets, then imported)
layout(location = 2) in float v_clip;
layout(location = 3) in vec3 v_world;
layout(location = 0) out vec4 frag_color;

layout(set = 0, binding = 0) uniform Env {
    vec4 sh[9];         // irradiance SH of the active HDRI (cosine-convolved)
    vec4 params;        // x = IBL on, y = intensity, z = rotation about +Z (rad), w = scene radius
    vec4 knobs;         // x = HDRI saturation, y = ambient white fill
    vec4 mat_albedo[19]; // preset albedo, LINEAR rgb (materials.hpp)
    vec4 mat_mr[19];     // x = metallic, y = roughness, z = imperfection, w = emission
} env;

// Packed imperfection maps: R = smudges, G = scratches, B = metal grain.
// EVERY material runs through this layer — no clean-room CG look.
layout(set = 0, binding = 1) uniform sampler2D imperfections;

// Imported (read-only) materials, e.g. an OBJ's MTL: ids 19..255 address
// entry id - 19 (GpuImportedMaterials in materials.hpp; rt.rchit has the
// same block). An id past the table reads as DEFAULT.
struct ImportedMat {
    vec4 albedo_rough;   // LINEAR rgb, roughness
    vec4 emission_metal; // LINEAR rgb radiance, metallic
    vec4 extra;          // x = opacity (not drawn yet)
};
layout(std430, set = 0, binding = 2) readonly buffer Imported {
    uvec4 imported_count; // x = entries
    ImportedMat imported[];
};

layout(push_constant) uniform PC {
    mat4 mvp;
    vec4 light_dir; // xyz = world-space direction TO the light
    vec4 params;    // x = ambient, y = light intensity, z = clip_y, w = alpha (ghosted)
    vec4 eye_mode;  // xyz = world-space eye, w = mode (0 lit, 1 contour)
    mat4 preview;   // (vertex stage)
} pc;

const float PI = 3.14159265;

// Shaded-view light rig (linear weights; the HDRI's own level is divided out).
const float KEY_W  = 1.00; // camera-relative key: lit vs turned vs shaded faces
const float FILL_W = 0.20; // HDRI-shaped fill: what the shaded side keeps
const float SPEC_W = 0.50; // environment reflection: metals, grazing sheen

// Irradiance SH evaluated at (already env-rotated) direction n.
vec3 sh_irradiance(vec3 n) {
    vec3 irr = env.sh[0].rgb * 0.282095
             + env.sh[1].rgb * (0.488603 * n.y)
             + env.sh[2].rgb * (0.488603 * n.z)
             + env.sh[3].rgb * (0.488603 * n.x)
             + env.sh[4].rgb * (1.092548 * n.x * n.y)
             + env.sh[5].rgb * (1.092548 * n.y * n.z)
             + env.sh[6].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0))
             + env.sh[7].rgb * (1.092548 * n.x * n.z)
             + env.sh[8].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
    return max(irr, vec3(0.0));
}

// Saturation grade for HDRI-sourced light (luma-preserving).
vec3 grade(vec3 c) {
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    return max(mix(vec3(l), c, env.knobs.x), vec3(0.0));
}

void main() {
    if (v_clip > 0.5) discard; // ceiling clip
    // TINT (mode 4): a flat wash over a part's VISIBLE surface — the selection
    // (orange) or the hover pre-highlight. Drawn through the Ghost pipe,
    // depth-tested against the surface already there, so stacked inner walls
    // (a T-slot rail has a dozen) are washed once, not a dozen times.
    if (pc.eye_mode.w > 3.5) {
        frag_color = vec4(pc.light_dir.rgb, pc.params.w);
        return;
    }
    // FOCUS (one component is active): v_color.b marks everything outside it.
    // Mode 2 draws only the active component, mode 3 only the rest, which the
    // caller sends through the ghost pipeline.
    if (pc.eye_mode.w > 1.5 && pc.eye_mode.w < 2.5 && v_color.b > 0.5) discard;
    if (pc.eye_mode.w > 2.5 && pc.eye_mode.w < 3.5 && v_color.b < 0.5) discard;

    // Guard a zero/denormal vertex normal: file-supplied normals aren't sanitized
    // on load, and normalize(vec3(0)) is NaN — which would poison bloom + the accum.
    float nlen = length(v_normal);
    vec3 N = (nlen > 1e-8) ? v_normal / nlen : vec3(0.0, 1.0, 0.0);

    // CONTOUR mode (wireframe view of smooth surfaces): ink only where the
    // surface grazes the view direction — a view-dependent silhouette band.
    if (pc.eye_mode.w > 0.5 && pc.eye_mode.w < 1.5) {
        if (v_color.g < 0.5) discard; // flat faces: feature edges outline them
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

    // --- material (id rides v_color.r): a preset (table mirrors
    // materials.hpp) or an imported entry -----------------------------------
    int mid = clamp(int(round(v_color.r * 255.0)), 0, 255);
    int slot = mid - 19;
    bool from_file = slot >= 0 && slot < int(imported_count.x);
    if (mid > 18 && !from_file) mid = 0; // unknown id: DEFAULT
    vec3 albedo;
    float metal, rough, grain;
    vec3 glow = vec3(0.0); // imported Ke: adds to the lit surface
    if (from_file) {
        albedo = imported[slot].albedo_rough.rgb;
        rough = imported[slot].albedo_rough.w;
        metal = imported[slot].emission_metal.w;
        glow = imported[slot].emission_metal.rgb;
        grain = env.mat_mr[0].z; // DEFAULT's imperfection weight
    } else {
        albedo = env.mat_albedo[mid].rgb;
        if (env.mat_mr[mid].w > 0.0) {
            // The powered-source preview is independent of environment brightness.
            // RENDERED traces actual emissive hits; raster mode displays the source.
            frag_color = vec4(albedo * env.mat_mr[mid].w, 1.0);
            return;
        }
        metal = env.mat_mr[mid].x;
        rough = env.mat_mr[mid].y;
        grain = env.mat_mr[mid].z;
    }

    // --- forced imperfection layer: triplanar smudges/scratches/grain -------
    vec3 tw = pow(abs(N), vec3(4.0));
    tw /= (tw.x + tw.y + tw.z);
    float ts = 1.2 / max(env.params.w, 1e-4); // world-space tile scale
    vec3 imp = texture(imperfections, v_world.yz * ts).rgb * tw.x
             + texture(imperfections, v_world.xz * ts).rgb * tw.y
             + texture(imperfections, v_world.xy * ts).rgb * tw.z;
    rough = clamp(rough + (imp.r - 0.5) * 0.22 + imp.g * 0.18
                  + (imp.b - 0.5) * 0.30 * grain, 0.04, 1.0);
    albedo *= (1.0 + (imp.g - 0.5) * 0.10 * metal)   // scratches catch light on metal
            * (1.0 + (imp.r - 0.5) * 0.06);          // faint smudge mottle on everything

    float ambient = pc.params.x;
    float intensity = pc.params.y;

    float ndl = max(dot(N, L), 0.0);
    float ndv = clamp(dot(N, V), 0.0, 1.0);
    vec3 F0 = mix(vec3(0.04), albedo, metal);
    vec3 F = F0 + (1.0 - F0) * pow(1.0 - ndv, 5.0);
    // GGX-ish key highlight: tightens with smoothness, tinted by Fresnel.
    vec3 H = normalize(L + V);
    float spec_pow = exp2(10.0 * (1.0 - rough));
    vec3 key_spec = max(F, vec3(0.12 * (1.0 - rough))) * pow(max(dot(N, H), 0.0), spec_pow) *
                    ndl * intensity * (0.25 + spec_pow * 0.02);

    vec3 lit;
    if (env.params.x > 0.5) {
        // --- studio IBL. The HDRI shapes the fill (direction, colour) but its
        // absolute level is divided out: every environment gives the shaded
        // view the same key-to-fill balance, so faces always separate into
        // lit / turned / shaded tones (RENDERED stays physical). Diffuse SH at
        // the normal; crude prefiltered specular from the SH at the reflected
        // direction, with its variance amplified so metals get the bright-
        // panel / dark-floor gradient the raw SH blur would wash out.
        float ca = cos(env.params.z), sa = sin(env.params.z);
        vec3 n = vec3(ca * N.x + sa * N.y, -sa * N.x + ca * N.y, N.z);
        vec3 R = reflect(-V, N);
        vec3 r = vec3(ca * R.x + sa * R.y, -sa * R.x + ca * R.y, R.z);
        float dc = max(dot(env.sh[0].rgb, vec3(0.2126, 0.7152, 0.0722)) * 0.282095, 1e-4);
        vec3 diff = albedo * (1.0 - metal) * grade(sh_irradiance(n)) / dc * env.params.y * FILL_W;
        // Boost the reflection's VALUE range only: amplifying the colour too
        // turned a studio's faint tint into a blue cast on aluminium. A third
        // of the HDRI's own tint is kept so metals still pick up the room.
        vec3 er = grade(sh_irradiance(r)) / dc;
        float lr = max(dot(er, vec3(0.2126, 0.7152, 0.0722)), 1e-4);
        float lb = max(1.0 + (lr - 1.0) * (1.0 + 2.2 * metal), 0.0);
        vec3 se = lb * mix(vec3(1.0), er / lr, 0.35);
        // Roughness-aware Fresnel: rough plastics don't turn to mirrors at grazing.
        vec3 Fr = F0 + (max(vec3(1.0 - rough), F0) - F0) * pow(1.0 - ndv, 5.0);
        vec3 spec = Fr * se * env.params.y * SPEC_W * (1.0 - rough * 0.7);
        // The key carries the form (it follows the camera).
        vec3 key = albedo * (1.0 - metal) * ndl * KEY_W * intensity + key_spec;
        lit = diff + spec + key;
    } else {
        // Fallback: directional + hemispherical fill (no HDRI loaded).
        float wrap = ndl * 0.8 + 0.2;
        float hemi = 0.5 + 0.5 * N.z;
        vec3 fill = mix(vec3(0.11), vec3(0.020), hemi) * intensity; // neutral: no blue cast
        lit = albedo * (1.0 - metal * 0.7) * (ambient + wrap * intensity * 0.85) +
              fill * mix(vec3(1.0), F, metal) + key_spec;
    }
    // AMBIENT knob: flat white dome fill — lifts shadow floors without
    // touching the highlights, so harsh HDRIs soften instead of dimming.
    lit += albedo * (1.0 - metal * 0.6) * env.knobs.y;
    lit += glow;
    // A faint neutral rim where the surface turns away: silhouettes separate
    // from the near-black stage even on dark materials.
    lit += vec3(0.05) * pow(1.0 - clamp(dot(N, V), 0.0, 1.0), 4.0) * (1.0 - 0.5 * metal);

    float alpha = (pc.params.w > 0.0) ? pc.params.w : 1.0;
    if (alpha < 1.0) {
        // Ghosted: fresnel rim so silhouettes glow — the x-ray read.
        float rim = pow(1.0 - clamp(dot(N, V), 0.0, 1.0), 2.5);
        lit += vec3(0.10) * rim;
        alpha = clamp(alpha + rim * 0.35, 0.0, 1.0);
    }
    frag_color = vec4(lit, alpha);
}
