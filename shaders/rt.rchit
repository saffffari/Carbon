#version 460
#extension GL_EXT_ray_tracing : require

// Closest hit: report the surface (normal + albedo + distance); shading and
// bouncing happen in the raygen loop.
layout(std430, binding = 2) readonly buffer Verts { float vtx[]; };
layout(std430, binding = 3) readonly buffer Idx { uint idx[]; };

struct Payload {
    vec3 albedo;
    vec3 nrm;   // interpolated shading normal (lobe orientation)
    vec3 gnrm;  // geometric facet normal (ray-origin offsets — terminator guard)
    float t;
};
layout(location = 0) rayPayloadInEXT Payload pay;
hitAttributeEXT vec2 bc;

vec3 vnrm(uint i) { return vec3(vtx[7u * i + 3u], vtx[7u * i + 4u], vtx[7u * i + 5u]); }
vec3 vpos(uint i) { return vec3(vtx[7u * i + 0u], vtx[7u * i + 1u], vtx[7u * i + 2u]); }
vec3 vcol(uint i) {
    uint p = floatBitsToUint(vtx[7u * i + 6u]);
    return vec3(float(p & 0xffu), float((p >> 8) & 0xffu), float((p >> 16) & 0xffu)) / 255.0;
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

    pay.albedo = vcol(i0) * w.x + vcol(i1) * w.y + vcol(i2) * w.z;
    pay.nrm = n;
    pay.gnrm = gn;
    pay.t = gl_HitTEXT;
}
