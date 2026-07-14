#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>

#include <vector>

namespace photon {

// Push constants consumed by line.vert / line.frag.
struct LinePush {
    glm::mat4 mvp;
    glm::vec4 color;  // linear HDR rgb * intensity, a = alpha
    glm::vec4 params; // x = NDC depth bias
    glm::mat4 preview{1.0f}; // applied to verts with w flag > 0.5
};

// Draws a world-space line list (2 verts per segment) into the HDR target.
// Two pipelines: depth-tested (edge overlay on shaded fills, wireframe) and
// depth-free (ghosted mode, overlays). Alpha-blended so dimmed lines work.
class LineRenderer {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    // (Re)upload the line list (pairs of world positions; w = moving flag).
    void upload(VkContext& ctx, const std::vector<glm::vec4>& lines);

    // first/count select a vertex range (0/0 = everything) so one buffer can
    // hold segments drawn in different colors (grid body vs axes).
    void draw(VkCommandBuffer cmd, const LinePush& push, bool depth_test = true,
              uint32_t first = 0, uint32_t count = 0);

    bool ready() const { return pipeline_depth_ != VK_NULL_HANDLE && vertex_count_ > 0; }

private:
    VkPipeline create_pipeline(bool depth_test);
    void destroy_buffers();

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    VkFormat color_format_{};
    VkFormat depth_format_{};

    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_depth_ = VK_NULL_HANDLE;
    VkPipeline pipeline_free_ = VK_NULL_HANDLE;

    VkBuffer vbo_ = VK_NULL_HANDLE;
    VmaAllocation vbo_alloc_ = nullptr;
    uint32_t vertex_count_ = 0;
};

} // namespace photon
