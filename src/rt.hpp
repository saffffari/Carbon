#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>

#include <cstdint>

namespace photon {

struct Mesh;

// Push constants for the RT pipeline (exactly the Vulkan-guaranteed 128 bytes).
struct RtPush {
    glm::mat4 inv_viewproj; // clip -> world, to spawn primary rays
    glm::vec4 cam_pos;      // xyz = eye
    glm::vec4 light_dir;    // x = env rotation (radians)
    glm::vec4 params;       // x = frame idx, y = env gain, z = env bg on, w = scene radius
    glm::vec4 ground;       // xy = dome center, z = floor height, w = 0 disabled else Z scale
};
static_assert(sizeof(RtPush) == 128, "RtPush must match the shader push-constant block");

// Hardware path tracer: BLAS/TLAS from the render mesh, a real rgen / rmiss /
// rchit pipeline + SBT. rgen runs a progressive path trace (cosine diffuse +
// rough conductor bounces from the material presets and the mesh's imported
// materials, binding 7) lit by the active HDRI (env sampler at binding 4;
// imperfection maps at binding 5); one jittered sample per frame lands in the
// HDR target and AccumPass averages while the view holds still.
class RtPass {
public:
    bool init(VkContext& ctx);                     // load fn ptrs + pipeline/SBT; false if RT unusable
    void upload(VkContext& ctx, const Mesh& mesh); // (re)build vertex/index buffers + BLAS + TLAS
    void render(VkContext& ctx, const FrameContext& f, const RtPush& push,
                VkImageView env_view, VkSampler env_sampler,
                VkImageView imp_view, VkSampler imp_sampler); // trace one sample into HDR
    void shutdown(VkContext& ctx);
    bool ready() const { return pipeline_ != VK_NULL_HANDLE && tlas_ != VK_NULL_HANDLE; }
    VkImageView guide_view(uint32_t frame_index) const { return guide_views_[frame_index]; }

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
    void ensure_guides(VkExtent2D extent);
    void destroy_guides();

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rt_props_{};
    uint32_t scratch_align_ = 256; // minAccelerationStructureScratchOffsetAlignment (queried in init)

    VkDescriptorSetLayout dsl_ = VK_NULL_HANDLE;
    VkPipelineLayout pipe_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_[VkContext::FRAMES_IN_FLIGHT]{};
    // Geometry guides are per frame so filtering cannot race the next trace.
    VkImage guide_images_[VkContext::FRAMES_IN_FLIGHT]{};
    VkImageView guide_views_[VkContext::FRAMES_IN_FLIGHT]{};
    VmaAllocation guide_allocs_[VkContext::FRAMES_IN_FLIGHT]{};
    VkExtent2D guide_extent_{};

    Buffer sbt_{};
    VkStridedDeviceAddressRegionKHR rgen_region_{}, miss_region_{}, hit_region_{}, call_region_{};

    // Geometry + acceleration structures (rebuilt by upload()); mats_ is the
    // mesh's imported material table (GpuImportedMaterials, binding 7).
    Buffer vbo_{}, ibo_{}, mats_{};
    uint32_t index_count_ = 0;
    Buffer blas_buf_{}, tlas_buf_{}, instances_{};
    VkAccelerationStructureKHR blas_ = VK_NULL_HANDLE;
    VkAccelerationStructureKHR tlas_ = VK_NULL_HANDLE;
};

} // namespace photon
