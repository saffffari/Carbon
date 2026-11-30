#version 460
#extension GL_EXT_ray_tracing : require

// Closest hit: resolve the surface (normal + material + imperfections +
// distance); shading and bouncing happen in the raygen loop.
layout(std430, binding = 2) readonly buffer Verts { float vtx[]; };
layout(std430, binding = 3) readonly buffer Idx { uint idx[]; };
// Packed imperfection maps: R = smudges, G = scratches, B = metal grain —
// the same texture the raster path samples (mesh_renderer binding 1).
layout(binding = 5) uniform sampler2D imperfections;

// Imported (read-only) materials, e.g. an OBJ's MTL: ids 19..255 address
// entry id - 19. Same block as mesh.frag binding 2 (GpuImportedMaterials in
// materials.hpp). An id past the table reads as DEFAULT.
struct ImportedMat {
    vec4 albedo_rough;   // LINEAR rgb, roughness
    vec4 emission_metal; // LINEAR rgb radiance, metallic
    vec4 extra;          // x = opacity (not traced yet)
};
layout(std430, binding = 7) readonly buffer Imported {
    uvec4 imported_count; // x = entries
    ImportedMat imported[];
};

layout(push_constant) uniform PC {
    mat4 inv_viewproj;
    vec4 cam_pos;
    vec4 light_dir;
    vec4 params; // w = scene radius (triplanar tile scale)
} pc;

// KEEP IN SYNC with src/materials.hpp (presets are fixed by design — this is
// a verbatim copy of the table: sRGB albedo floats + metallic/rough/grain).
const vec3 MAT_ALBEDO[19] = vec3[19](
    vec3(0.78, 0.78, 0.80),  // DEFAULT
    vec3(0.60, 0.60, 0.62),  // STEEL 304
    vec3(0.62, 0.62, 0.65),  // STEEL 316L
    vec3(0.91, 0.92, 0.92),  // ALUMINUM
    vec3(0.95, 0.54, 0.43),  // COPPER
    vec3(0.89, 0.72, 0.35),  // BRASS
    vec3(0.05, 0.05, 0.055), // ANODIZED
    vec3(0.36, 0.22, 0.12),  // WOOD
    vec3(1.0, 0.65, 0.32),  // LIGHT WARM
    vec3(0.65, 0.82, 1.0),  // LIGHT COOL
    vec3(0.25, 0.70, 1.0), // DISPLAY
    vec3(.025), vec3(.9), vec3(.8,.04,.03), vec3(1,.3,.025),
    vec3(1,.8,.03), vec3(.03,.5,.12), vec3(.03,.25,.85), vec3(.5,.1,.7));
const vec3 MAT_MRI[19] = vec3[19]( // metallic, roughness, imperfection strength
    vec3(0.0,  0.55, 0.25),
    vec3(1.0,  0.38, 0.45),
    vec3(1.0,  0.22, 0.35),
    vec3(1.0,  0.45, 1.00),
    vec3(1.0,  0.28, 0.40),
    vec3(1.0,  0.32, 0.40),
    vec3(0.55, 0.50, 0.30),
    vec3(0.0,  0.68, 0.25),
    vec3(0.0,  0.35, 0.0),
    vec3(0.0,  0.35, 0.0),
    vec3(0.0,  0.20, 0.0),
    vec3(0,.55,0), vec3(0,.55,0), vec3(0,.55,0), vec3(0,.55,0),
    vec3(0,.55,0), vec3(0,.55,0), vec3(0,.55,0), vec3(0,.55,0));
const float MAT_EMISSION[19] = float[19](0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 3, 0, 0, 0, 0, 0, 0, 0, 0);

struct Payload {
    vec3 emission;
    vec3 albedo;
    vec3 nrm;   // interpolated shading normal (lobe orientation)
    vec3 gnrm;  // geometric facet normal (terminator-safe ray offsets)
    float t;
    float metallic;
    float roughness;
};
layout(location = 0) rayPayloadInEXT Payload pay;
hitAttributeEXT vec2 bc;

vec3 vnrm(uint i) { return vec3(vtx[7u * i + 3u], vtx[7u * i + 4u], vtx[7u * i + 5u]); }
vec3 vpos(uint i) { return vec3(vtx[7u * i + 0u], vtx[7u * i + 1u], vtx[7u * i + 2u]); }

// Exact sRGB EOTF — matches materials.hpp's material_srgb_to_linear.
vec3 srgb_to_linear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c));
}

void main() {
    uint t = uint(gl_PrimitiveID);
    uint i0 = idx[3u * t + 0u], i1 = idx[3u * t + 1u], i2 = idx[3u * t + 2u];
    vec3 w = vec3(1.0 - bc.x - bc.y, bc.x, bc.y);

    vec3 ni = vnrm(i0) * w.x + vnrm(i1) * w.y + vnrm(i2) * w.z;
    float nlen = length(ni);
    vec3 n = (nlen > 1e-8) ? ni / nlen : vec3(0.0, 0.0, 1.0);
    // Face both normals against the incoming ray (two-sided surfaces).
    if (dot(n, gl_WorldRayDirectionEXT) > 0.0) n = -n;
    vec3 gn = normalize(cross(vpos(i1) - vpos(i0), vpos(i2) - vpos(i0)));
    if (dot(gn, gl_WorldRayDirectionEXT) > 0.0) gn = -gn;

    // Material id rides the r channel of the packed vertex color; faces are
    // material-uniform, so the first corner suffices.
    uint raw = floatBitsToUint(vtx[7u * i0 + 6u]) & 0xffu;
    vec3 albedo;
    float metal, rough, grain;
    if (raw >= 19u && raw - 19u < imported_count.x) {
        ImportedMat m = imported[raw - 19u];
        albedo = m.albedo_rough.rgb;
        rough = m.albedo_rough.w;
        metal = m.emission_metal.w;
        pay.emission = m.emission_metal.rgb;
        grain = MAT_MRI[0].z; // DEFAULT's imperfection weight
    } else {
        uint mid = raw < 19u ? raw : 0u; // unknown id: DEFAULT
        albedo = srgb_to_linear(MAT_ALBEDO[mid]);
        pay.emission = albedo * MAT_EMISSION[mid];
        metal = MAT_MRI[mid].x;
        rough = MAT_MRI[mid].y;
        grain = MAT_MRI[mid].z;
    }

    // Forced imperfection layer: triplanar at the hit point (same math as
    // mesh.frag so SHADED and RENDERED agree).
    vec3 wp = gl_WorldRayOriginEXT + gl_WorldRayDirectionEXT * gl_HitTEXT;
    vec3 tw = pow(abs(n), vec3(4.0));
    tw /= (tw.x + tw.y + tw.z);
    float ts = 1.2 / max(pc.params.w, 1e-4);
    vec3 imp = texture(imperfections, wp.yz * ts).rgb * tw.x
             + texture(imperfections, wp.xz * ts).rgb * tw.y
             + texture(imperfections, wp.xy * ts).rgb * tw.z;
    rough = clamp(rough + (imp.r - 0.5) * 0.22 + imp.g * 0.18
                  + (imp.b - 0.5) * 0.30 * grain, 0.04, 1.0);
    albedo *= (1.0 + (imp.g - 0.5) * 0.10 * metal)   // scratches catch light on metal
            * (1.0 + (imp.r - 0.5) * 0.06);          // faint smudge mottle on everything

    pay.albedo = albedo;
    pay.nrm = n;
    pay.gnrm = gn;
    pay.t = gl_HitTEXT;
    pay.metallic = metal;
    pay.roughness = rough;
}
