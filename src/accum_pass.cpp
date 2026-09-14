#include "accum_pass.hpp"
#include "vk_util.hpp"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace photon {

struct AccumPC {
    uint32_t count;
    uint32_t reset;
    uint32_t pass;
    uint32_t denoise;
};

static void write_storage(VkDevice dev, VkDescriptorSet set, uint32_t binding, VkImageView view) {
    VkDescriptorImageInfo ii{};
    ii.imageView = view;
    ii.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w.pImageInfo = &ii;
    vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
}

void AccumPass::init(VkContext& ctx) {
    device_ = ctx.device();

    VkDescriptorSetLayoutBinding binds[3]{};
    for (int i = 0; i < 3; ++i) {
        binds[i].binding = (uint32_t)i;
        binds[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        binds[i].descriptorCount = 1;
        binds[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo slci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    slci.bindingCount = 3;
    slci.pBindings = binds;
    VK_CHECK(vkCreateDescriptorSetLayout(device_, &slci, nullptr, &set_layout_));

    VkDescriptorPoolSize psize{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 * VkContext::FRAMES_IN_FLIGHT};
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = VkContext::FRAMES_IN_FLIGHT;
    pci.poolSizeCount = 1;
    pci.pPoolSizes = &psize;
    VK_CHECK(vkCreateDescriptorPool(device_, &pci, nullptr, &pool_));
    for (int i = 0; i < VkContext::FRAMES_IN_FLIGHT; ++i) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool_;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &set_layout_;
        VK_CHECK(vkAllocateDescriptorSets(device_, &ai, &sets_[i]));
    }

    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(AccumPC)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &set_layout_;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    VK_CHECK(vkCreatePipelineLayout(device_, &plci, nullptr, &layout_));

    VkShaderModule cs = load_shader(device_, "accumulate.comp.spv");
    VkPipelineShaderStageCreateInfo st{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    st.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    st.module = cs;
    st.pName = "main";
    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage = st;
    cpci.layout = layout_;
    VK_CHECK(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &cpci, nullptr, &pipeline_));
    vkDestroyShaderModule(device_, cs, nullptr);
}

void AccumPass::run(VkContext& ctx, const FrameContext& f, uint32_t count, bool reset,
                    VkImageView guide_view, bool denoise) {
    uint32_t fi = f.frame_index;
    write_storage(device_, sets_[fi], 0, ctx.hdr_view());
    write_storage(device_, sets_[fi], 1, ctx.accum_view());
    write_storage(device_, sets_[fi], 2, guide_view);

    // HDR is in SHADER_READ_ONLY (after the scene pass); bring it to GENERAL for RW.
    transition_image(f.cmd, ctx.hdr_image(), VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                     VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    // Accumulator: on reset discard old contents; otherwise order against the
    // previous frame's accum write. Either way the first scope must cover the
    // previous frame's compute use of this SHARED image — the reset path used
    // TOP_OF_PIPE, which let the discard race a still-in-flight accum dispatch.
    transition_image(f.cmd, ctx.accum_image(), VK_IMAGE_ASPECT_COLOR_BIT,
                     reset ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL,
                     VK_IMAGE_LAYOUT_GENERAL,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &sets_[fi], 0, nullptr);
    AccumPC pc{count, reset ? 1u : 0u, 0u, denoise ? 1u : 0u};
    vkCmdPushConstants(f.cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(f.cmd, (f.extent.width + 7) / 8, (f.extent.height + 7) / 8, 1);

    if (denoise && count < 128) {
        // Filtering reads adjacent pixels. A separate dispatch and dependency
        // are required: an in-place neighborhood filter races other workgroups.
        transition_image(f.cmd, ctx.accum_image(), VK_IMAGE_ASPECT_COLOR_BIT,
                         VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        transition_image(f.cmd, ctx.hdr_image(), VK_IMAGE_ASPECT_COLOR_BIT,
                         VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        pc.pass = 1u;
        vkCmdPushConstants(f.cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(f.cmd, (f.extent.width + 7) / 8, (f.extent.height + 7) / 8, 1);
    }

    // Back to SHADER_READ_ONLY for bloom / tonemap.
    transition_image(f.cmd, ctx.hdr_image(), VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void AccumPass::shutdown(VkContext& ctx) {
    (void)ctx;
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    if (set_layout_) vkDestroyDescriptorSetLayout(device_, set_layout_, nullptr);
    pipeline_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
    pool_ = VK_NULL_HANDLE;
    set_layout_ = VK_NULL_HANDLE;
}

} // namespace photon
