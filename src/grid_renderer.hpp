#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>

namespace photon {

// Push constants consumed by grid.frag.
struct GridPush {
    glm::mat4 inv_mvp;  // clip -> plane-local (the plane is local z = 0)
    glm::vec4 color;    // linear ink rgb, a = master opacity
    glm::vec4 params;   // x base pitch, y cell px of the finest decade, z NDC depth bias, w axis alpha
    glm::vec4 weights;  // alpha per decade, finest to coarsest
};

// Construction grid as ONE fullscreen triangle. Each pixel's ray is cut with
// the work plane and the lattice is resolved analytically there (grid.frag):
// an endless plane with smooth lines at any zoom, decades that follow the
// zoom and the distance, and a soft horizon. It writes its own depth so
// geometry hides it, never writes the depth buffer, and is alpha-blended.
class GridRenderer {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);
    void draw(VkCommandBuffer cmd, const GridPush& push);
    bool ready() const { return pipeline_ != VK_NULL_HANDLE; }

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

} // namespace photon
