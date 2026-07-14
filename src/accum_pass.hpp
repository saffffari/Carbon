#pragma once
#include "vk_context.hpp"

namespace photon {

// Progressive accumulation pass for true thin-lens depth of field. Adds the
// current (lens-jittered) HDR sample into a persistent accumulator and writes
// the running average back into the HDR target. Run AFTER the scene fills HDR
// and BEFORE bloom/tonemap, only when accumulating (DoF on).
class AccumPass {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    // count = samples so far including this one (>=1); reset = restart the sum.
    void run(VkContext& ctx, const FrameContext& f, uint32_t count, bool reset);

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_[VkContext::FRAMES_IN_FLIGHT]{};
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

} // namespace photon
