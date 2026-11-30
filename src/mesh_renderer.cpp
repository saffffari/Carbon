#include "mesh_renderer.hpp"
#include "vk_util.hpp"

#include <stb_image.h>

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace photon {

namespace {

// Upload pixel data into a new sampled 2D image (device-local, via staging) —
// the make_texture pattern from hdri.cpp.
void make_texture(VkContext& ctx, VmaAllocator allocator, const void* pixels,
                  uint32_t w, uint32_t h, VkFormat format, size_t pixel_bytes,
                  VkImage* out_img, VmaAllocation* out_alloc, VkImageView* out_view) {
    const VkDeviceSize bytes = (VkDeviceSize)w * h * pixel_bytes;

    VkBufferCreateInfo sci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    sci.size = bytes;
    sci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo sai{};
    sai.usage = VMA_MEMORY_USAGE_AUTO;
    sai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer staging{};
    VmaAllocation staging_alloc{};
    VmaAllocationInfo staging_info{};
    VK_CHECK(vmaCreateBuffer(allocator, &sci, &sai, &staging, &staging_alloc, &staging_info));
    std::memcpy(staging_info.pMappedData, pixels, (size_t)bytes);
    vmaFlushAllocation(allocator, staging_alloc, 0, bytes);

    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {w, h, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    VK_CHECK(vmaCreateImage(allocator, &ici, &aci, out_img, out_alloc, nullptr));

    ctx.immediate_submit([&](VkCommandBuffer cmd) {
        transition_image(cmd, *out_img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                         0, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {w, h, 1};
        vkCmdCopyBufferToImage(cmd, staging, *out_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &region);
        transition_image(cmd, *out_img, VK_IMAGE_ASPECT_COLOR_BIT,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                             VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                         VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    });
    vmaDestroyBuffer(allocator, staging, staging_alloc);

    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = *out_img;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VK_CHECK(vkCreateImageView(ctx.device(), &vci, nullptr, out_view));
}

// Copy `bytes` into an existing device-local buffer through a staging buffer,
// then make the write visible to later fragment-shader storage reads.
void copy_to_buffer(VkContext& ctx, VmaAllocator allocator, VkBuffer dst, const void* src,
                    VkDeviceSize bytes) {
    VkBufferCreateInfo sci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    sci.size = bytes;
    sci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo sai{};
    sai.usage = VMA_MEMORY_USAGE_AUTO;
    sai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer staging{};
    VmaAllocation staging_alloc{};
    VmaAllocationInfo staging_info{};
    VK_CHECK(vmaCreateBuffer(allocator, &sci, &sai, &staging, &staging_alloc, &staging_info));
    std::memcpy(staging_info.pMappedData, src, (size_t)bytes);
    vmaFlushAllocation(allocator, staging_alloc, 0, bytes);
    ctx.immediate_submit([&](VkCommandBuffer cmd) {
        VkBufferCopy region{0, 0, bytes};
        vkCmdCopyBuffer(cmd, staging, dst, 1, &region);
        VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        di.memoryBarrierCount = 1;
        di.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &di);
    });
    vmaDestroyBuffer(allocator, staging, staging_alloc);
}

} // namespace

void MeshRenderer::init(VkContext& ctx) {
    device_ = ctx.device();
    allocator_ = ctx.allocator();
    color_format_ = ctx.hdr_format(); // meshes render into the HDR target
    depth_format_ = ctx.depth_format();

    // Imperfection texture: pack smudges -> R, scratches -> G, metal grain -> B
    // into one RGBA8 upload. EVERY material samples it (materials.hpp — the
    // forced no-clean-room layer); the path tracer binds the same image.
    {
        const char* files[3] = {"/imperfections/smudges.png",
                                "/imperfections/scratches.png",
                                "/imperfections/metal_grain.png"};
        stbi_uc* maps[3] = {nullptr, nullptr, nullptr};
        int w = 0, h = 0;
        bool ok = true;
        for (int i = 0; i < 3 && ok; ++i) {
            std::string path = std::string(PHOTON_ASSET_DIR) + files[i];
            int iw = 0, ih = 0, comp = 0;
            maps[i] = stbi_load(path.c_str(), &iw, &ih, &comp, 1);
            if (!maps[i]) ok = false;
            else if (i == 0) { w = iw; h = ih; }
            else if (iw != w || ih != h) ok = false;
        }
        std::vector<uint8_t> rgba;
        if (ok) {
            rgba.resize((size_t)w * h * 4);
            for (size_t p = 0; p < (size_t)w * h; ++p) {
                rgba[4 * p + 0] = maps[0][p];
                rgba[4 * p + 1] = maps[1][p];
                rgba[4 * p + 2] = maps[2][p];
                rgba[4 * p + 3] = 255;
            }
        } else {
            std::fprintf(stderr, "[carbon] imperfection maps missing — flat materials\n");
            w = h = 1;
            rgba = {128, 0, 128, 255}; // neutral: zero smudge/scratch/grain shift
        }
        for (stbi_uc* m : maps)
            if (m) stbi_image_free(m);
        make_texture(ctx, allocator_, rgba.data(), (uint32_t)w, (uint32_t)h,
                     VK_FORMAT_R8G8B8A8_UNORM, 4, &imp_image_, &imp_alloc_, &imp_view_);

        VkSamplerCreateInfo smp{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        smp.magFilter = VK_FILTER_LINEAR;
        smp.minFilter = VK_FILTER_LINEAR;
        smp.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        smp.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT; // triplanar world tiling
        smp.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        smp.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        VK_CHECK(vkCreateSampler(device_, &smp, nullptr, &imp_sampler_));
    }

    // Environment UBO + its descriptor set (shared by all pipeline variants).
    {
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = sizeof(EnvUbo);
        bci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO;
        VK_CHECK(vmaCreateBuffer(allocator_, &bci, &aci, &ubo_, &ubo_alloc_, nullptr));

        // Imported material table: fixed size, starts empty (count 0), and is
        // rewritten by upload() only when a mesh brings a different table.
        VkBufferCreateInfo mci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        mci.size = sizeof(GpuImportedMaterials);
        mci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VK_CHECK(vmaCreateBuffer(allocator_, &mci, &aci, &mat_buf_, &mat_alloc_, nullptr));
        const GpuImportedMaterials empty{};
        copy_to_buffer(ctx, allocator_, mat_buf_, &empty, sizeof(empty));

        VkDescriptorSetLayoutBinding b[3]{};
        b[0].binding = 0;
        b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        b[0].descriptorCount = 1;
        b[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        b[1].binding = 1; // packed imperfection maps
        b[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[1].descriptorCount = 1;
        b[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        b[2].binding = 2; // imported material table
        b[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[2].descriptorCount = 1;
        b[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo slci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        slci.bindingCount = 3;
        slci.pBindings = b;
        VK_CHECK(vkCreateDescriptorSetLayout(device_, &slci, nullptr, &dsl_));

        VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
                                      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1},
                                      {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
        VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pci.maxSets = 1;
        pci.poolSizeCount = 3;
        pci.pPoolSizes = ps;
        VK_CHECK(vkCreateDescriptorPool(device_, &pci, nullptr, &dpool_));
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = dpool_;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &dsl_;
        VK_CHECK(vkAllocateDescriptorSets(device_, &ai, &dset_));

        VkDescriptorBufferInfo bi{ubo_, 0, sizeof(EnvUbo)};
        VkDescriptorImageInfo ii{imp_sampler_, imp_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorBufferInfo mi{mat_buf_, 0, sizeof(GpuImportedMaterials)};
        VkWriteDescriptorSet w[3]{};
        w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[0].dstSet = dset_;
        w[0].dstBinding = 0;
        w[0].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[0].pBufferInfo = &bi;
        w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[1].dstSet = dset_;
        w[1].dstBinding = 1;
        w[1].descriptorCount = 1;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[1].pImageInfo = &ii;
        w[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w[2].dstSet = dset_;
        w[2].dstBinding = 2;
        w[2].descriptorCount = 1;
        w[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[2].pBufferInfo = &mi;
        vkUpdateDescriptorSets(device_, 3, w, 0, nullptr);
    }

    pipeline_ = create_pipeline(ctx, Pipe::Lit);
    pipeline_ghost_ = create_pipeline(ctx, Pipe::Ghost);
    pipeline_depth_ = create_pipeline(ctx, Pipe::DepthOnly);
}

VkPipeline MeshRenderer::create_pipeline(VkContext& ctx, Pipe variant) {
    (void)ctx;
    const bool ghost = (variant == Pipe::Ghost);
    const bool depth_only = (variant == Pipe::DepthOnly);
    VkShaderModule vert = load_shader(device_, "mesh.vert.spv");
    VkShaderModule frag = load_shader(device_, "mesh.frag.spv");

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    VkVertexInputBindingDescription binding{};
    binding.binding = 0;
    binding.stride = sizeof(MeshVertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attrs[3]{};
    attrs[0].location = 0; // pos
    attrs[0].binding = 0;
    attrs[0].format = VK_FORMAT_R32G32B32_SFLOAT;
    attrs[0].offset = offsetof(MeshVertex, pos);
    attrs[1].location = 1; // normal
    attrs[1].binding = 0;
    attrs[1].format = VK_FORMAT_R32G32B32_SFLOAT;
    attrs[1].offset = offsetof(MeshVertex, normal);
    attrs[2].location = 2; // color
    attrs[2].binding = 0;
    attrs[2].format = VK_FORMAT_R8G8B8A8_UNORM;
    attrs[2].offset = offsetof(MeshVertex, color);

    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = 1;
    vin.pVertexBindingDescriptions = &binding;
    vin.vertexAttributeDescriptionCount = 3;
    vin.pVertexAttributeDescriptions = attrs;

    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    // No culling: robust to inconsistent winding across loaders, and the frag does
    // two-sided shading so back faces still read correctly.
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = VK_TRUE;
    // Ghosted fill never writes depth: internal structure stays visible through
    // the shell and the depth-free edge pass composes on top.
    ds.depthWriteEnable = ghost ? VK_FALSE : VK_TRUE;
    // Ghost composes over its own DepthOnly prepass at identical depths.
    ds.depthCompareOp = ghost ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_LESS;

    VkPipelineColorBlendAttachmentState cba{};
    cba.blendEnable = ghost ? VK_TRUE : VK_FALSE; // opaque surfaces occlude via depth
    cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.colorBlendOp = VK_BLEND_OP_ADD;
    cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = depth_only ? 0u
                                    : (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                       VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT);
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;

    VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dyn_states;

    if (layout_ == VK_NULL_HANDLE) {
        VkPushConstantRange pcr{};
        pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        pcr.offset = 0;
        pcr.size = sizeof(MeshPush);

        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 1;
        plci.pSetLayouts = &dsl_;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcr;
        VK_CHECK(vkCreatePipelineLayout(device_, &plci, nullptr, &layout_));
    }

    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &color_format_;
    rendering.depthAttachmentFormat = depth_format_;

    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.pNext = &rendering; // dynamic rendering, no VkRenderPass
    gp.stageCount = 2;
    gp.pStages = stages;
    gp.pVertexInputState = &vin;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pDepthStencilState = &ds;
    gp.pColorBlendState = &cb;
    gp.pDynamicState = &dyn;
    gp.layout = layout_;
    VkPipeline pipe{};
    VK_CHECK(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gp, nullptr, &pipe));

    vkDestroyShaderModule(device_, vert, nullptr);
    vkDestroyShaderModule(device_, frag, nullptr);
    return pipe;
}

void MeshRenderer::destroy_buffers() {
    if (vbo_) {
        vmaDestroyBuffer(allocator_, vbo_, vbo_alloc_);
        vbo_ = VK_NULL_HANDLE;
        vbo_alloc_ = nullptr;
    }
    if (ibo_) {
        vmaDestroyBuffer(allocator_, ibo_, ibo_alloc_);
        ibo_ = VK_NULL_HANDLE;
        ibo_alloc_ = nullptr;
    }
    index_count_ = 0;
}

// Make a device-local buffer of `bytes`, copy `src` into it via a staging buffer.
void MeshRenderer::upload(VkContext& ctx, const Mesh& mesh) {
    if (mesh.empty()) return;
    // Frames in flight may still draw the old buffers: retire them rather
    // than wait for the GPU (an edit used to stall ~9 ms here).
    ctx.retire(vbo_, vbo_alloc_);
    ctx.retire(ibo_, ibo_alloc_);
    vbo_ = ibo_ = VK_NULL_HANDLE;
    vbo_alloc_ = ibo_alloc_ = nullptr;
    index_count_ = 0;

    const VkDeviceSize vbytes = mesh.verts.size() * sizeof(MeshVertex);
    const VkDeviceSize ibytes = mesh.indices.size() * sizeof(uint32_t);

    ctx.create_filled_buffer(mesh.verts.data(), vbytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbo_, &vbo_alloc_);
    ctx.create_filled_buffer(mesh.indices.data(), ibytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &ibo_, &ibo_alloc_);
    upload_materials(ctx, mesh.materials); // waits for the GPU only when the table changed

    index_count_ = (uint32_t)mesh.indices.size();
    std::printf("[photon] uploaded mesh: %zu verts, %zu tris (%.1f MB)\n",
                mesh.verts.size(), mesh.triangle_count(), (vbytes + ibytes) / 1e6);
}

void MeshRenderer::upload_materials(VkContext& ctx, const std::vector<ImportedMaterial>& table) {
    if (table == mat_uploaded_ || !mat_buf_) return;
    // Frames in flight read this buffer; a new table (an import, a preset
    // over imported faces) is rare enough to wait for them.
    vkDeviceWaitIdle(device_);
    auto packed = std::make_unique<GpuImportedMaterials>();
    pack_imported_materials(table, packed.get());
    copy_to_buffer(ctx, allocator_, mat_buf_, packed.get(), sizeof(GpuImportedMaterials));
    mat_uploaded_ = table;
}

void MeshRenderer::update_env(VkCommandBuffer cmd, const EnvUbo& env) {
    vkCmdUpdateBuffer(cmd, ubo_, 0, sizeof(EnvUbo), &env);
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_UNIFORM_READ_BIT;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
}

void MeshRenderer::bind(VkCommandBuffer cmd, const MeshPush& push, Pipe pipe) {
    VkPipeline p = (pipe == Pipe::Ghost) ? pipeline_ghost_
                 : (pipe == Pipe::DepthOnly) ? pipeline_depth_ : pipeline_;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &dset_, 0,
                            nullptr);
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vbo_, &offset);
    vkCmdBindIndexBuffer(cmd, ibo_, 0, VK_INDEX_TYPE_UINT32);
    vkCmdPushConstants(cmd, layout_,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(MeshPush), &push);
}

void MeshRenderer::draw(VkCommandBuffer cmd, const MeshPush& push, Pipe pipe) {
    if (!ready()) return;
    bind(cmd, push, pipe);
    vkCmdDrawIndexed(cmd, index_count_, 1, 0, 0, 0);
}

void MeshRenderer::draw_runs(VkCommandBuffer cmd, const MeshPush& push, Pipe pipe,
                             const std::vector<glm::uvec2>& runs) {
    if (!ready() || runs.empty()) return;
    bind(cmd, push, pipe);
    for (const glm::uvec2& r : runs)
        if (r.y > 0 && r.x + r.y <= index_count_) vkCmdDrawIndexed(cmd, r.y, 1, r.x, 0, 0);
}

void MeshRenderer::shutdown(VkContext& ctx) {
    (void)ctx;
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    destroy_buffers();
    if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
    if (pipeline_ghost_) vkDestroyPipeline(device_, pipeline_ghost_, nullptr);
    if (pipeline_depth_) vkDestroyPipeline(device_, pipeline_depth_, nullptr);
    if (dpool_) vkDestroyDescriptorPool(device_, dpool_, nullptr);
    if (dsl_) vkDestroyDescriptorSetLayout(device_, dsl_, nullptr);
    if (ubo_) vmaDestroyBuffer(allocator_, ubo_, ubo_alloc_);
    if (mat_buf_) vmaDestroyBuffer(allocator_, mat_buf_, mat_alloc_);
    mat_buf_ = VK_NULL_HANDLE;
    mat_uploaded_.clear();
    if (imp_sampler_) vkDestroySampler(device_, imp_sampler_, nullptr);
    if (imp_view_) vkDestroyImageView(device_, imp_view_, nullptr);
    if (imp_image_) vmaDestroyImage(allocator_, imp_image_, imp_alloc_);
    imp_sampler_ = VK_NULL_HANDLE;
    imp_view_ = VK_NULL_HANDLE;
    imp_image_ = VK_NULL_HANDLE;
    dpool_ = VK_NULL_HANDLE;
    dsl_ = VK_NULL_HANDLE;
    ubo_ = VK_NULL_HANDLE;
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    pipeline_ = VK_NULL_HANDLE;
    pipeline_ghost_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
}

} // namespace photon
