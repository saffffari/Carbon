#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>

namespace photon {

// Fullscreen vertical-gradient backdrop, drawn into the HDR target before the
// scene (no depth interaction) — the studio sweep behind every raster mode.
class BgPass {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    // top/bottom in LINEAR HDR. Call inside the HDR rendering pass, first.
    void draw(VkCommandBuffer cmd, const glm::vec3& top, const glm::vec3& bottom,
              float framebuffer_height);

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

} // namespace photon
