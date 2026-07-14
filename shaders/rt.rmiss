#version 460
#extension GL_EXT_ray_tracing : require

// Primary miss: black background, matching the raster pipeline's clear color.
layout(location = 0) rayPayloadInEXT vec3 radiance;

void main() {
    radiance = vec3(0.0);
}
