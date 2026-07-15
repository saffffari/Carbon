#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>

namespace photon {

// Screen-space ambient occlusion over the HDR pass: depth -> raw AO (spiral
// hemisphere taps) -> bilateral blur -> multiply into the HDR image. Run
// BETWEEN end_hdr_rendering and begin_hdr_rendering_load, so edge lines and
// overlays draw over the occluded fill unaffected. Restores the depth image to
// DEPTH_ATTACHMENT_OPTIMAL (vk_context contract).
struct SsaoParams {
    float radius = 0.1f;    // world-space occlusion radius
    float intensity = 1.0f; // occlusion strength
    float power = 1.4f;     // shaping exponent at apply time
    float bias = 0.002f;    // view-space depth bias (self-occlusion guard)
    bool ortho = false;     // camera projection type
    float gi = 0.0f;        // screen-space GI strength (0 = off)
};

class SsaoPass {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    void run(VkContext& ctx, const FrameContext& f, const glm::mat4& proj,
             const SsaoParams& p);

private:
    void create_targets(VkContext& ctx, VkExtent2D extent);
    void destroy_targets();
    VkPipeline make_pipeline(const char* shader, VkPipelineLayout layout);

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    VkSampler sampler_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout dsl_ssao_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl_blur_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl_apply_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl_gi_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ssao_ = VK_NULL_HANDLE;
    VkDescriptorSet set_blur_ = VK_NULL_HANDLE;
    VkDescriptorSet set_apply_[VkContext::FRAMES_IN_FLIGHT]{};
    VkDescriptorSet set_gi_[VkContext::FRAMES_IN_FLIGHT]{};

    VkPipelineLayout layout_ssao_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_blur_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_apply_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_gi_ = VK_NULL_HANDLE;
    VkPipeline pipe_ssao_ = VK_NULL_HANDLE;
    VkPipeline pipe_blur_ = VK_NULL_HANDLE;
    VkPipeline pipe_gi_ = VK_NULL_HANDLE;
    VkPipeline pipe_apply_ = VK_NULL_HANDLE;

    VkImage ao_raw_ = VK_NULL_HANDLE;
    VmaAllocation ao_raw_alloc_{};
    VkImageView ao_raw_view_ = VK_NULL_HANDLE;
    VkImage ao_blur_ = VK_NULL_HANDLE;
    VkImage gi_ = VK_NULL_HANDLE;
    VmaAllocation gi_alloc_{};
    VkImageView gi_view_ = VK_NULL_HANDLE;
    VmaAllocation ao_blur_alloc_{};
    VkImageView ao_blur_view_ = VK_NULL_HANDLE;
    VkExtent2D extent_{0, 0};
};

} // namespace photon
