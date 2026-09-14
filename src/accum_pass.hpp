#pragma once
#include "vk_context.hpp"

namespace photon {

// Progressive RT accumulation. The unfiltered running sum remains authoritative;
// an optional geometry-guided display filter fades away as samples converge.
class AccumPass {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    // count = batches so far including this one (>=1); reset = restart the sum.
    // guide_view comes from the same frame's RtPass and stays GENERAL.
    void run(VkContext& ctx, const FrameContext& f, uint32_t count, bool reset,
             VkImageView guide_view, bool denoise);

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_[VkContext::FRAMES_IN_FLIGHT]{};
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

} // namespace photon
