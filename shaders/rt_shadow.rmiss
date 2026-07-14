#version 460
#extension GL_EXT_ray_tracing : require

// Shadow ray: reaching a miss shader means nothing was hit on the way to the
// light, so the shaded point is lit. (The closest-hit assumes occluded and is
// skipped for shadow rays, so this miss is what flips visibility back on.)
layout(location = 1) rayPayloadInEXT float shadowVisible;

void main() {
    shadowVisible = 1.0;
}
