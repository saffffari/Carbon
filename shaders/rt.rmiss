#version 460
#extension GL_EXT_ray_tracing : require

struct Payload {
    vec3 emission;
    vec3 albedo;
    vec3 nrm;
    vec3 gnrm;
    float t;
    float metallic;
    float roughness;
};
layout(location = 0) rayPayloadInEXT Payload pay;

void main() {
    pay.t = -1.0; // escaped; raygen gathers the environment
}
