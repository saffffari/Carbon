#include "ssao.hpp"

#include "vk_util.hpp"

#include <cstring>

namespace photon {

namespace {

struct SsaoPC {
    glm::mat4 proj;
    glm::mat4 inv_proj;
    glm::vec4 params;  // x radius, y intensity/power, z bias, w frame
    glm::vec4 params2; // x ortho
};

void write_img(VkDevice dev, VkDescriptorSet set, uint32_t binding, VkImageView view,
               VkDescriptorType type, VkSampler sampler, VkImageLayout layout) {
    VkDescriptorImageInfo ii{};
    ii.sampler = sampler;
    ii.imageView = view;
    ii.imageLayout = layout;
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = type;
    w.pImageInfo = &ii;
    vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
}

constexpr VkDescriptorType CIS = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr VkDescriptorType STO = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;

VkDescriptorSetLayout make_dsl(VkDevice dev, std::initializer_list<VkDescriptorType> types) {
    VkDescriptorSetLayoutBinding binds[4]{};
    uint32_t n = 0;
    for (VkDescriptorType t : types) {
        binds[n].binding = n;
        binds[n].descriptorType = t;
        binds[n].descriptorCount = 1;
        binds[n].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        ++n;
    }
    VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ci.bindingCount = n;
    ci.pBindings = binds;
    VkDescriptorSetLayout dsl{};
    VK_CHECK(vkCreateDescriptorSetLayout(dev, &ci, nullptr, &dsl));
    return dsl;
}

} // namespace

VkPipeline SsaoPass::make_pipeline(const char* shader, VkPipelineLayout layout) {
    VkShaderModule cs = load_shader(device_, shader);
    VkPipelineShaderStageCreateInfo st{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    st.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    st.module = cs;
    st.pName = "main";
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = st;
    ci.layout = layout;
    VkPipeline pipe{};
    VK_CHECK(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &ci, nullptr, &pipe));
    vkDestroyShaderModule(device_, cs, nullptr);
    return pipe;
}

void SsaoPass::init(VkContext& ctx) {
    device_ = ctx.device();
    allocator_ = ctx.allocator();

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_NEAREST; // nonlinear depth: never interpolate
    sci.minFilter = VK_FILTER_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(device_, &sci, nullptr, &sampler_));

    dsl_ssao_ = make_dsl(device_, {CIS, STO});
    dsl_blur_ = make_dsl(device_, {CIS, CIS, STO});
    dsl_apply_ = make_dsl(device_, {CIS, STO, CIS, CIS});
    dsl_gi_ = make_dsl(device_, {CIS, CIS, STO});

    VkDescriptorPoolSize sizes[2] = {
        {CIS, 32},
        {STO, 16},
    };
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = 2 + 2 * VkContext::FRAMES_IN_FLIGHT;
    pci.poolSizeCount = 2;
    pci.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(device_, &pci, nullptr, &pool_));

    auto alloc_set = [&](VkDescriptorSetLayout dsl, VkDescriptorSet* out) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool_;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &dsl;
        VK_CHECK(vkAllocateDescriptorSets(device_, &ai, out));
    };
    alloc_set(dsl_ssao_, &set_ssao_);
    alloc_set(dsl_blur_, &set_blur_);
    for (int i = 0; i < VkContext::FRAMES_IN_FLIGHT; ++i) {
        alloc_set(dsl_apply_, &set_apply_[i]);
        alloc_set(dsl_gi_, &set_gi_[i]);
    }

    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SsaoPC)};
    auto make_layout = [&](VkDescriptorSetLayout dsl) {
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &dsl;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcr;
        VkPipelineLayout l{};
        VK_CHECK(vkCreatePipelineLayout(device_, &plci, nullptr, &l));
        return l;
    };
    layout_ssao_ = make_layout(dsl_ssao_);
    layout_blur_ = make_layout(dsl_blur_);
    layout_apply_ = make_layout(dsl_apply_);
    layout_gi_ = make_layout(dsl_gi_);

    pipe_ssao_ = make_pipeline("ssao.comp.spv", layout_ssao_);
    pipe_blur_ = make_pipeline("ssao_blur.comp.spv", layout_blur_);
    pipe_gi_ = make_pipeline("ssgi.comp.spv", layout_gi_);
    pipe_apply_ = make_pipeline("ssao_apply.comp.spv", layout_apply_);
}

void SsaoPass::create_targets(VkContext& ctx, VkExtent2D extent) {
    destroy_targets();
    extent_ = extent;

    auto make_ao = [&](VkImage* img, VmaAllocation* alloc, VkImageView* view) {
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8_UNORM;
        ici.extent = {extent.width, extent.height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO;
        VK_CHECK(vmaCreateImage(allocator_, &ici, &aci, img, alloc, nullptr));

        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = *img;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R8_UNORM;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(device_, &vci, nullptr, view));
    };
    make_ao(&ao_raw_, &ao_raw_alloc_, &ao_raw_view_);
    make_ao(&ao_blur_, &ao_blur_alloc_, &ao_blur_view_);
    { // GI gather target: RGB radiance, same footprint
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ici.extent = {extent.width, extent.height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO;
        VK_CHECK(vmaCreateImage(allocator_, &ici, &aci, &gi_, &gi_alloc_, nullptr));
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = gi_;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(device_, &vci, nullptr, &gi_view_));
    }

    // Static descriptor wiring (depth + AO views are stable until resize).
    write_img(device_, set_ssao_, 0, ctx.depth_view(), CIS, sampler_,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    write_img(device_, set_ssao_, 1, ao_raw_view_, STO, VK_NULL_HANDLE,
              VK_IMAGE_LAYOUT_GENERAL);

    write_img(device_, set_blur_, 0, ctx.depth_view(), CIS, sampler_,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    write_img(device_, set_blur_, 1, ao_raw_view_, CIS, sampler_,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    write_img(device_, set_blur_, 2, ao_blur_view_, STO, VK_NULL_HANDLE,
              VK_IMAGE_LAYOUT_GENERAL);
}

void SsaoPass::destroy_targets() {
    if (ao_raw_view_) vkDestroyImageView(device_, ao_raw_view_, nullptr);
    if (ao_raw_) vmaDestroyImage(allocator_, ao_raw_, ao_raw_alloc_);
    if (ao_blur_view_) vkDestroyImageView(device_, ao_blur_view_, nullptr);
    if (ao_blur_) vmaDestroyImage(allocator_, ao_blur_, ao_blur_alloc_);
    if (gi_view_) vkDestroyImageView(device_, gi_view_, nullptr);
    if (gi_) vmaDestroyImage(allocator_, gi_, gi_alloc_);
    gi_ = VK_NULL_HANDLE;
    gi_view_ = VK_NULL_HANDLE;
    ao_raw_ = ao_blur_ = VK_NULL_HANDLE;
    ao_raw_view_ = ao_blur_view_ = VK_NULL_HANDLE;
}

void SsaoPass::run(VkContext& ctx, const FrameContext& f, const glm::mat4& proj,
                   const SsaoParams& p) {
    if (f.extent.width != extent_.width || f.extent.height != extent_.height) {
        vkDeviceWaitIdle(device_); // resize: retire in-flight views before swap
        create_targets(ctx, f.extent);
    }

    // Depth: attachment -> sampled (all three dispatches read it).
    transition_image(f.cmd, ctx.depth_image(), VK_IMAGE_ASPECT_DEPTH_BIT,
                     VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    SsaoPC pc{};
    pc.proj = proj;
    pc.inv_proj = glm::inverse(proj);
    pc.params = glm::vec4(p.radius, p.intensity, p.bias, 0.0f);
    pc.params2 = glm::vec4(p.ortho ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);

    const uint32_t gx = (f.extent.width + 7) / 8;
    const uint32_t gy = (f.extent.height + 7) / 8;

    // --- raw AO ---------------------------------------------------------------
    transition_image(f.cmd, ao_raw_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe_ssao_);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_ssao_, 0, 1,
                            &set_ssao_, 0, nullptr);
    vkCmdPushConstants(f.cmd, layout_ssao_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(f.cmd, gx, gy, 1);

    // --- bilateral blur ---------------------------------------------------------
    transition_image(f.cmd, ao_raw_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    transition_image(f.cmd, ao_blur_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe_blur_);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_blur_, 0, 1,
                            &set_blur_, 0, nullptr);
    vkCmdPushConstants(f.cmd, layout_blur_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(f.cmd, gx, gy, 1);

    // --- screen-space GI gather (reads the LIT hdr, still sampled layout) -------
    uint32_t gfi = f.frame_index;
    if (p.gi > 0.0f) {
        transition_image(f.cmd, gi_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        write_img(device_, set_gi_[gfi], 0, ctx.depth_view(), CIS, sampler_,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        write_img(device_, set_gi_[gfi], 1, ctx.hdr_view(), CIS, sampler_,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        write_img(device_, set_gi_[gfi], 2, gi_view_, STO, VK_NULL_HANDLE,
                  VK_IMAGE_LAYOUT_GENERAL);
        vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe_gi_);
        vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_gi_, 0, 1,
                                &set_gi_[gfi], 0, nullptr);
        vkCmdPushConstants(f.cmd, layout_gi_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(f.cmd, gx, gy, 1);
        transition_image(f.cmd, gi_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL,
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    } else {
        // Keep the descriptor valid: bind the (stale) gi image; strength 0
        // means apply never reads it into the result.
        transition_image(f.cmd, gi_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    // --- apply into HDR ---------------------------------------------------------
    transition_image(f.cmd, ao_blur_, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    transition_image(f.cmd, ctx.hdr_image(), VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    uint32_t fi = f.frame_index;
    write_img(device_, set_apply_[fi], 0, ao_blur_view_, CIS, sampler_,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    write_img(device_, set_apply_[fi], 1, ctx.hdr_view(), STO, VK_NULL_HANDLE,
              VK_IMAGE_LAYOUT_GENERAL);
    write_img(device_, set_apply_[fi], 2, ctx.depth_view(), CIS, sampler_,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    write_img(device_, set_apply_[fi], 3, gi_view_, CIS, sampler_,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    SsaoPC apc = pc;
    apc.params.y = p.power; // apply stage reads y as the shaping power
    apc.params2.y = p.gi;   // indirect-bounce strength
    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe_apply_);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_apply_, 0, 1,
                            &set_apply_[fi], 0, nullptr);
    vkCmdPushConstants(f.cmd, layout_apply_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(apc), &apc);
    vkCmdDispatch(f.cmd, gx, gy, 1);

    // HDR back to sampled (tonemap / the LOAD overlay pass transition expects it).
    transition_image(f.cmd, ctx.hdr_image(), VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    // Depth back to attachment layout (vk_context contract).
    transition_image(f.cmd, ctx.depth_image(), VK_IMAGE_ASPECT_DEPTH_BIT,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                     VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                         VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
}

void SsaoPass::shutdown(VkContext& ctx) {
    (void)ctx;
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    destroy_targets();
    if (pipe_ssao_) vkDestroyPipeline(device_, pipe_ssao_, nullptr);
    if (pipe_blur_) vkDestroyPipeline(device_, pipe_blur_, nullptr);
    if (pipe_apply_) vkDestroyPipeline(device_, pipe_apply_, nullptr);
    if (layout_ssao_) vkDestroyPipelineLayout(device_, layout_ssao_, nullptr);
    if (layout_blur_) vkDestroyPipelineLayout(device_, layout_blur_, nullptr);
    if (layout_apply_) vkDestroyPipelineLayout(device_, layout_apply_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    if (dsl_ssao_) vkDestroyDescriptorSetLayout(device_, dsl_ssao_, nullptr);
    if (dsl_blur_) vkDestroyDescriptorSetLayout(device_, dsl_blur_, nullptr);
    if (dsl_gi_) vkDestroyDescriptorSetLayout(device_, dsl_gi_, nullptr);
    if (layout_gi_) vkDestroyPipelineLayout(device_, layout_gi_, nullptr);
    if (pipe_gi_) vkDestroyPipeline(device_, pipe_gi_, nullptr);
    if (dsl_apply_) vkDestroyDescriptorSetLayout(device_, dsl_apply_, nullptr);
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
    device_ = VK_NULL_HANDLE;
}

} // namespace photon
