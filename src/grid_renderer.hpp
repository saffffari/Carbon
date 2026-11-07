#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>

namespace photon {

// Push constants consumed by grid.vert / grid.frag.
struct GridPush {
    glm::mat4 mvp;      // plane -> clip
    glm::vec4 color;    // linear ink rgb, a = master opacity
    glm::vec4 params;   // x base pitch, y half extent, z NDC depth bias, w axis alpha
    glm::vec4 weights;  // alpha per lattice level: base/10, base, base*10, base*100
};

// Construction grid as ONE antialiased quad on the work plane. The lattice is
// resolved analytically per pixel (grid.frag), which gives smooth lines at any
// zoom, a minor/major/axis hierarchy and a soft rim — none of which a GPU
// line list can do. Depth-tested, never depth-writing, alpha-blended.
class GridRenderer {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);
    void draw(VkCommandBuffer cmd, const GridPush& push);
    bool ready() const { return pipeline_ != VK_NULL_HANDLE && vbo_ != VK_NULL_HANDLE; }

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkBuffer vbo_ = VK_NULL_HANDLE;
    VmaAllocation vbo_alloc_ = nullptr;
};

} // namespace photon
