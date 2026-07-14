#pragma once
#include "mesh.hpp"
#include "vk_context.hpp"

#include <glm/glm.hpp>

namespace photon {

// Push constants consumed by mesh.vert / mesh.frag (must match the shader layout).
struct MeshPush {
    glm::mat4 mvp;       // proj * view (model = identity)
    glm::vec4 light_dir; // xyz = world-space direction TO the light; w unused
    glm::vec4 params;    // x = ambient, y = light intensity, z = clip_y, w unused
};

// Rasterizes a triangle mesh with simple Lambert/half-Lambert shading into the
// HDR target. Follows PointRenderer exactly: init builds the pipeline+layout,
// upload makes device-local VBO+IBO via a staging copy, draw binds + indexed-draws.
class MeshRenderer {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    // (Re)upload a mesh to device-local vertex + index buffers. Synchronous.
    void upload(VkContext& ctx, const Mesh& mesh);

    void draw(VkCommandBuffer cmd, const MeshPush& push);

    bool ready() const {
        return pipeline_ != VK_NULL_HANDLE && index_count_ > 0;
    }
    VkBuffer vbo() const { return vbo_; } // shared with the volumetric grid builder (MeshVertex layout)

private:
    void create_pipeline(VkContext& ctx);
    void destroy_buffers();

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    VkFormat color_format_{};
    VkFormat depth_format_{};

    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;

    VkBuffer vbo_ = VK_NULL_HANDLE;
    VmaAllocation vbo_alloc_ = nullptr;
    VkBuffer ibo_ = VK_NULL_HANDLE;
    VmaAllocation ibo_alloc_ = nullptr;
    uint32_t index_count_ = 0;
};

} // namespace photon
