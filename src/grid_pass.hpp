#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>

namespace photon {

// Adaptive construction grid: a fullscreen pass that unprojects onto the
// z = plane_z world plane and draws minor/major gridlines whose step follows
// the camera distance (power-of-ten ladder, cross-faded). Replaces the old
// static line grid. Depth-tested against the scene, alpha-blended.
class GridPass {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    // Call inside the HDR pass with the CURRENT view's viewport/scissor set.
    void draw(VkCommandBuffer cmd, const glm::mat4& viewproj, const glm::vec3& eye,
              float plane_z, float scene_radius, float alpha);

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

} // namespace photon
