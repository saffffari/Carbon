#version 460
#extension GL_EXT_ray_tracing : require

// Closest-hit shading for the triangle mesh. Mirrors mesh.frag's half-Lambert +
// hemispheric fill and adds a traced hard shadow toward the key light.
layout(binding = 0) uniform accelerationStructureEXT topLevelAS;
// Vertex buffer read as raw floats: 7 per vertex (pos.xyz, nrm.xyz, rgba8-as-float).
// Indexed manually so the GLSL view matches the tightly-packed 28-byte MeshVertex
// (a std430 struct would pad vec3 to 16 bytes and mismatch).
layout(std430, binding = 2) readonly buffer Verts { float vtx[]; };
layout(std430, binding = 3) readonly buffer Idx   { uint  idx[]; };

layout(push_constant) uniform PC {
    mat4 inv_viewproj;
    vec4 cam_pos;
    vec4 light_dir; // xyz = direction TO the light
    vec4 params;    // x = ambient, y = intensity, z = shadows on
} pc;

layout(location = 0) rayPayloadInEXT vec3 radiance;
layout(location = 1) rayPayloadEXT float shadowVisible;
hitAttributeEXT vec2 bc; // barycentrics of (v1, v2)

vec3 vnrm(uint i) { return vec3(vtx[7u*i + 3u], vtx[7u*i + 4u], vtx[7u*i + 5u]); }
vec3 vcol(uint i) {
    uint p = floatBitsToUint(vtx[7u*i + 6u]);
    return vec3(float(p & 0xffu), float((p >> 8) & 0xffu), float((p >> 16) & 0xffu)) / 255.0;
}

void main() {
    uint t = uint(gl_PrimitiveID);
    uint i0 = idx[3u*t + 0u], i1 = idx[3u*t + 1u], i2 = idx[3u*t + 2u];
    vec3 w = vec3(1.0 - bc.x - bc.y, bc.x, bc.y);

    vec3 ni = vnrm(i0) * w.x + vnrm(i1) * w.y + vnrm(i2) * w.z;
    float nlen = length(ni);
    // Guard a zero/canceling interpolated normal (file normals aren't sanitized):
    // normalize(vec3(0)) is NaN and would poison the HDR target -> bloom/accum.
    vec3 n = (nlen > 1e-8) ? ni / nlen : vec3(0.0, 1.0, 0.0);
    vec3 col = vcol(i0) * w.x + vcol(i1) * w.y + vcol(i2) * w.z;

    vec3 L = normalize(pc.light_dir.xyz);
    // Two-sided, matching mesh.frag: face the normal INTO the light hemisphere so
    // back faces (CULL_NONE / inconsistent winding) still shade as solid.
    if (dot(n, L) < 0.0) n = -n;

    vec3 hitPos = gl_WorldRayOriginEXT + gl_WorldRayDirectionEXT * gl_HitTEXT;
    float ambient = pc.params.x;
    float intensity = pc.params.y;

    // Scene-relative shadow epsilon (params.w = scene radius): avoids acne on large
    // meshes and peter-panning on tiny ones. Floored so degenerate scenes stay sane.
    float eps = max(pc.params.w * 5e-4, 1e-5);
    float vis = 1.0;
    if (pc.params.z > 0.5) {
        shadowVisible = 0.0; // assume occluded; the shadow miss (index 1) sets it lit
        traceRayEXT(topLevelAS,
            gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
            0xFFu, 0u, 0u,
            1u,                              // missIndex = 1 (shadow miss)
            hitPos + n * eps, eps, L, pc.params.w * 1000.0,
            1);                              // payload location 1
        vis = shadowVisible;
    }

    float ndl = max(dot(n, L), 0.0);
    float wrap = ndl * 0.5 + 0.5;
    float diffuse = wrap * wrap * intensity * vis;
    float hemi = 0.5 + 0.5 * n.y;
    vec3 fill = mix(vec3(0.10, 0.11, 0.13), vec3(0.020, 0.020, 0.024), hemi) * intensity;

    radiance = col * (ambient + diffuse) + fill;
}
