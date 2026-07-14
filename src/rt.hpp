#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>

#include <cstdint>

namespace photon {

struct Mesh;

// Push constants for the RT pipeline (112 bytes; < the 128-byte guaranteed min).
struct RtPush {
    glm::mat4 inv_viewproj; // clip -> world, to spawn primary rays
    glm::vec4 cam_pos;      // xyz = eye
    glm::vec4 light_dir;    // xyz = direction TO the light
    glm::vec4 params;       // x = ambient, y = light intensity, z = shadows on (>0.5)
};

// Hardware ray-tracing pass: builds a BLAS/TLAS from a triangle mesh and renders
// it with a real rgen / rmiss / rchit pipeline + shader binding table (NOT ray
// query), writing the result into the per-frame HDR target (which then flows
// through the existing bloom + tonemap). Mesh-only for this first slice.
class RtPass {
public:
    bool init(VkContext& ctx);                     // load fn ptrs + pipeline/SBT; false if RT unusable
    void upload(VkContext& ctx, const Mesh& mesh); // (re)build vertex/index buffers + BLAS + TLAS
    void render(VkContext& ctx, const FrameContext& f, const RtPush& push); // trace into HDR
    void shutdown(VkContext& ctx);
    bool ready() const { return pipeline_ != VK_NULL_HANDLE && tlas_ != VK_NULL_HANDLE; }

private:
    struct Buffer {
        VkBuffer buf = VK_NULL_HANDLE;
        VmaAllocation alloc = VK_NULL_HANDLE;
        VkDeviceAddress addr = 0;
        void* mapped = nullptr;
    };
    Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, bool host_visible,
                       VkDeviceSize min_align = 0);
    Buffer upload_device(VkContext& ctx, const void* data, VkDeviceSize size,
                         VkBufferUsageFlags usage);
    void destroy_buffer(Buffer& b);
    void create_pipeline();   // dsl + layout + RT pipeline + descriptor pool/sets
    void build_sbt();         // shader binding table from the pipeline's group handles
    void destroy_geometry();  // drop BLAS/TLAS + their buffers (on re-upload / shutdown)

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rt_props_{};
    uint32_t scratch_align_ = 256; // minAccelerationStructureScratchOffsetAlignment (queried in init)

    VkDescriptorSetLayout dsl_ = VK_NULL_HANDLE;
    VkPipelineLayout pipe_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_[VkContext::FRAMES_IN_FLIGHT]{};

    Buffer sbt_{};
    VkStridedDeviceAddressRegionKHR rgen_region_{}, miss_region_{}, hit_region_{}, call_region_{};

    // Geometry + acceleration structures (rebuilt by upload()).
    Buffer vbo_{}, ibo_{};
    uint32_t index_count_ = 0;
    Buffer blas_buf_{}, tlas_buf_{}, instances_{};
    VkAccelerationStructureKHR blas_ = VK_NULL_HANDLE;
    VkAccelerationStructureKHR tlas_ = VK_NULL_HANDLE;
};

} // namespace photon
