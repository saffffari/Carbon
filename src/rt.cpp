#include "rt.hpp"
#include "mesh.hpp"
#include "vk_util.hpp"

#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace photon {

// KHR ray-tracing entry points are extension functions — load them at runtime.
namespace {
PFN_vkGetBufferDeviceAddress p_GetBufferAddr = nullptr;
PFN_vkGetAccelerationStructureBuildSizesKHR p_GetASBuildSizes = nullptr;
PFN_vkCreateAccelerationStructureKHR p_CreateAS = nullptr;
PFN_vkDestroyAccelerationStructureKHR p_DestroyAS = nullptr;
PFN_vkCmdBuildAccelerationStructuresKHR p_CmdBuildAS = nullptr;
PFN_vkGetAccelerationStructureDeviceAddressKHR p_GetASAddr = nullptr;
PFN_vkCreateRayTracingPipelinesKHR p_CreateRtPipelines = nullptr;
PFN_vkGetRayTracingShaderGroupHandlesKHR p_GetRtHandles = nullptr;
PFN_vkCmdTraceRaysKHR p_CmdTraceRays = nullptr;

inline uint64_t align_up(uint64_t x, uint64_t a) { return (x + a - 1) & ~(a - 1); }
} // namespace

bool RtPass::init(VkContext& ctx) {
    device_ = ctx.device();
    allocator_ = ctx.allocator();
    VkDevice dev = device_;

#define LOAD(var, name) var = (PFN_##name)vkGetDeviceProcAddr(dev, #name)
    LOAD(p_GetBufferAddr, vkGetBufferDeviceAddress);
    LOAD(p_GetASBuildSizes, vkGetAccelerationStructureBuildSizesKHR);
    LOAD(p_CreateAS, vkCreateAccelerationStructureKHR);
    LOAD(p_DestroyAS, vkDestroyAccelerationStructureKHR);
    LOAD(p_CmdBuildAS, vkCmdBuildAccelerationStructuresKHR);
    LOAD(p_GetASAddr, vkGetAccelerationStructureDeviceAddressKHR);
    LOAD(p_CreateRtPipelines, vkCreateRayTracingPipelinesKHR);
    LOAD(p_GetRtHandles, vkGetRayTracingShaderGroupHandlesKHR);
    LOAD(p_CmdTraceRays, vkCmdTraceRaysKHR);
#undef LOAD
    if (!p_GetBufferAddr || !p_CreateAS || !p_CmdBuildAS || !p_CreateRtPipelines ||
        !p_GetRtHandles || !p_CmdTraceRays) {
        std::fprintf(stderr, "[photon] RT: device entry points unavailable; RT disabled\n");
        return false;
    }

    rt_props_.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
    VkPhysicalDeviceAccelerationStructurePropertiesKHR as_props{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    rt_props_.pNext = &as_props;
    VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    p2.pNext = &rt_props_;
    vkGetPhysicalDeviceProperties2(ctx.physical_device(), &p2);
    scratch_align_ = as_props.minAccelerationStructureScratchOffsetAlignment;

    // All bounce and shadow rays originate in raygen. There is no nested
    // closest-hit trace, so depth 1 is sufficient and avoids excess stack use.
    if (rt_props_.maxRayRecursionDepth < 1) {
        std::fprintf(stderr, "[photon] RT: maxRayRecursionDepth %u < 1; RT disabled\n",
                     rt_props_.maxRayRecursionDepth);
        return false;
    }

    create_pipeline();
    build_sbt();
    std::printf("[photon] RT: pipeline ready (handleSize=%u baseAlign=%u maxRecursion=%u)\n",
                rt_props_.shaderGroupHandleSize, rt_props_.shaderGroupBaseAlignment,
                rt_props_.maxRayRecursionDepth);
    return true;
}

RtPass::Buffer RtPass::make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, bool host_visible,
                                   VkDeviceSize min_align) {
    Buffer b{};
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = usage;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    if (host_visible)
        aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                    VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info{};
    if (min_align > 0)
        VK_CHECK(vmaCreateBufferWithAlignment(allocator_, &bci, &aci, min_align, &b.buf, &b.alloc, &info));
    else
        VK_CHECK(vmaCreateBuffer(allocator_, &bci, &aci, &b.buf, &b.alloc, &info));
    b.mapped = info.pMappedData;
    if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
        VkBufferDeviceAddressInfo dai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        dai.buffer = b.buf;
        b.addr = p_GetBufferAddr(device_, &dai);
    }
    return b;
}

RtPass::Buffer RtPass::upload_device(VkContext& ctx, const void* data, VkDeviceSize size,
                                     VkBufferUsageFlags usage) {
    Buffer dst = make_buffer(size,
        usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, false);
    Buffer staging = make_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
    std::memcpy(staging.mapped, data, size);
    vmaFlushAllocation(allocator_, staging.alloc, 0, size); // non-coherent hosts (MoltenVK)
    ctx.immediate_submit([&](VkCommandBuffer cmd) {
        VkBufferCopy region{0, 0, size};
        vkCmdCopyBuffer(cmd, staging.buf, dst.buf, 1, &region);
    });
    destroy_buffer(staging);
    return dst;
}

void RtPass::destroy_buffer(Buffer& b) {
    if (b.buf) vmaDestroyBuffer(allocator_, b.buf, b.alloc);
    b = Buffer{};
}

void RtPass::create_pipeline() {
    // Descriptor set 0: TLAS, output image, vertex SSBO, index SSBO, env map,
    // imperfection maps (shared with the raster path), guide image, imported
    // material table.
    VkDescriptorSetLayoutBinding binds[8]{};
    binds[0] = {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1,
                VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr};
    binds[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, nullptr};
    binds[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr};
    binds[3] = {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr};
    binds[4] = {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, nullptr};
    binds[5] = {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr};
    binds[6] = {6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, nullptr};
    binds[7] = {7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, nullptr};
    VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dci.bindingCount = 8;
    dci.pBindings = binds;
    VK_CHECK(vkCreateDescriptorSetLayout(device_, &dci, nullptr, &dsl_));

    VkPushConstantRange pcr{VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                            0, sizeof(RtPush)};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &dsl_;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pcr;
    VK_CHECK(vkCreatePipelineLayout(device_, &pli, nullptr, &pipe_layout_));

    VkShaderModule rgen = load_shader(device_, "rt.rgen.spv");
    VkShaderModule rmiss = load_shader(device_, "rt.rmiss.spv");
    VkShaderModule rmiss_shadow = load_shader(device_, "rt_shadow.rmiss.spv");
    VkShaderModule rchit = load_shader(device_, "rt.rchit.spv");

    auto st = [](VkShaderStageFlagBits s, VkShaderModule m) {
        VkPipelineShaderStageCreateInfo i{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        i.stage = s;
        i.module = m;
        i.pName = "main";
        return i;
    };
    VkPipelineShaderStageCreateInfo stages[4] = {
        st(VK_SHADER_STAGE_RAYGEN_BIT_KHR, rgen),
        st(VK_SHADER_STAGE_MISS_BIT_KHR, rmiss),
        st(VK_SHADER_STAGE_MISS_BIT_KHR, rmiss_shadow),
        st(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, rchit),
    };

    auto general = [](uint32_t shader) {
        VkRayTracingShaderGroupCreateInfoKHR g{VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR};
        g.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
        g.generalShader = shader;
        g.closestHitShader = VK_SHADER_UNUSED_KHR;
        g.anyHitShader = VK_SHADER_UNUSED_KHR;
        g.intersectionShader = VK_SHADER_UNUSED_KHR;
        return g;
    };
    VkRayTracingShaderGroupCreateInfoKHR groups[4];
    groups[0] = general(0); // raygen
    groups[1] = general(1); // miss (primary)
    groups[2] = general(2); // miss (shadow)
    groups[3] = {VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR};
    groups[3].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
    groups[3].generalShader = VK_SHADER_UNUSED_KHR;
    groups[3].closestHitShader = 3;
    groups[3].anyHitShader = VK_SHADER_UNUSED_KHR;
    groups[3].intersectionShader = VK_SHADER_UNUSED_KHR;

    VkRayTracingPipelineCreateInfoKHR rci{VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR};
    rci.stageCount = 4;
    rci.pStages = stages;
    rci.groupCount = 4;
    rci.pGroups = groups;
    rci.maxPipelineRayRecursionDepth = 1; // sequential traces from raygen
    rci.layout = pipe_layout_;
    VK_CHECK(p_CreateRtPipelines(device_, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &rci, nullptr, &pipeline_));

    vkDestroyShaderModule(device_, rgen, nullptr);
    vkDestroyShaderModule(device_, rmiss, nullptr);
    vkDestroyShaderModule(device_, rmiss_shadow, nullptr);
    vkDestroyShaderModule(device_, rchit, nullptr);

    VkDescriptorPoolSize sizes[4] = {
        {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VkContext::FRAMES_IN_FLIGHT},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * VkContext::FRAMES_IN_FLIGHT},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 * VkContext::FRAMES_IN_FLIGHT},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * VkContext::FRAMES_IN_FLIGHT},
    };
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = VkContext::FRAMES_IN_FLIGHT;
    pci.poolSizeCount = 4;
    pci.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(device_, &pci, nullptr, &pool_));
    for (int i = 0; i < VkContext::FRAMES_IN_FLIGHT; ++i) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool_;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &dsl_;
        VK_CHECK(vkAllocateDescriptorSets(device_, &ai, &sets_[i]));
    }
}

void RtPass::build_sbt() {
    const uint32_t handleSize = rt_props_.shaderGroupHandleSize;
    const uint32_t handleAligned = (uint32_t)align_up(handleSize, rt_props_.shaderGroupHandleAlignment);
    const uint32_t baseAlign = rt_props_.shaderGroupBaseAlignment;

    // raygen region size must equal its stride; miss has 2 records, hit has 1.
    rgen_region_.stride = align_up(handleAligned, baseAlign);
    rgen_region_.size = rgen_region_.stride;
    miss_region_.stride = handleAligned;
    miss_region_.size = align_up(2ull * handleAligned, baseAlign);
    hit_region_.stride = handleAligned;
    hit_region_.size = align_up(1ull * handleAligned, baseAlign);

    const uint32_t groupCount = 4;
    std::vector<uint8_t> handles(groupCount * handleSize);
    VK_CHECK(p_GetRtHandles(device_, pipeline_, 0, groupCount, handles.size(), handles.data()));

    const VkDeviceSize sbtSize = rgen_region_.size + miss_region_.size + hit_region_.size;
    // Base-aligned so each region's device address (offset by aligned region sizes) is aligned.
    sbt_ = make_buffer(sbtSize,
        VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        true, baseAlign);

    auto* base = static_cast<uint8_t*>(sbt_.mapped);
    auto handle = [&](uint32_t g) { return handles.data() + g * handleSize; };
    std::memcpy(base, handle(0), handleSize); // raygen (group 0)
    uint8_t* m = base + rgen_region_.size;
    std::memcpy(m + 0 * miss_region_.stride, handle(1), handleSize); // miss primary
    std::memcpy(m + 1 * miss_region_.stride, handle(2), handleSize); // miss shadow
    uint8_t* h = base + rgen_region_.size + miss_region_.size;
    std::memcpy(h, handle(3), handleSize); // hit group
    vmaFlushAllocation(allocator_, sbt_.alloc, 0, VK_WHOLE_SIZE); // non-coherent hosts

    rgen_region_.deviceAddress = sbt_.addr;
    miss_region_.deviceAddress = sbt_.addr + rgen_region_.size;
    hit_region_.deviceAddress = sbt_.addr + rgen_region_.size + miss_region_.size;
    // call_region_ left zeroed (no callable shaders).
}

void RtPass::upload(VkContext& ctx, const Mesh& mesh) {
    if (mesh.empty()) return;
    vkDeviceWaitIdle(device_); // no in-flight frame may still reference the old AS
    destroy_geometry();

    const VkDeviceSize vsize = mesh.verts.size() * sizeof(MeshVertex);
    const VkDeviceSize isize = mesh.indices.size() * sizeof(uint32_t);
    index_count_ = (uint32_t)mesh.indices.size();

    const VkBufferUsageFlags geo_usage =
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    vbo_ = upload_device(ctx, mesh.verts.data(), vsize, geo_usage);
    ibo_ = upload_device(ctx, mesh.indices.data(), isize, geo_usage);
    {
        auto table = std::make_unique<GpuImportedMaterials>();
        pack_imported_materials(mesh.materials, table.get());
        mats_ = upload_device(ctx, table.get(), sizeof(GpuImportedMaterials),
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    }

    // ---- BLAS (one triangle geometry) ----
    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    auto& tri = geom.geometry.triangles;
    tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = vbo_.addr;
    tri.vertexStride = sizeof(MeshVertex);
    tri.maxVertex = (uint32_t)mesh.verts.size() - 1;
    tri.indexType = VK_INDEX_TYPE_UINT32;
    tri.indexData.deviceAddress = ibo_.addr;

    VkAccelerationStructureBuildGeometryInfoKHR bgi{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bgi.geometryCount = 1;
    bgi.pGeometries = &geom;

    uint32_t triCount = index_count_ / 3;
    VkAccelerationStructureBuildSizesInfoKHR sizes{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    p_GetASBuildSizes(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bgi, &triCount, &sizes);

    blas_buf_ = make_buffer(sizes.accelerationStructureSize,
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        false);
    VkAccelerationStructureCreateInfoKHR aci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    aci.buffer = blas_buf_.buf;
    aci.size = sizes.accelerationStructureSize;
    aci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    VK_CHECK(p_CreateAS(device_, &aci, nullptr, &blas_));

    // Scratch base aligned to the device's required scratch-offset alignment (VMA
    // aligns the allocation, so the resulting device address is aligned too).
    Buffer scratch = make_buffer(sizes.buildScratchSize,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, false, scratch_align_);
    bgi.dstAccelerationStructure = blas_;
    bgi.scratchData.deviceAddress = scratch.addr;
    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = triCount;
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;
    ctx.immediate_submit([&](VkCommandBuffer cmd) { p_CmdBuildAS(cmd, 1, &bgi, &pRange); });
    destroy_buffer(scratch);

    VkAccelerationStructureDeviceAddressInfoKHR dai{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    dai.accelerationStructure = blas_;
    const VkDeviceAddress blasAddr = p_GetASAddr(device_, &dai);

    // ---- TLAS (one identity instance of the BLAS) ----
    VkAccelerationStructureInstanceKHR inst{};
    inst.transform.matrix[0][0] = 1.0f; // identity 3x4 (row-major)
    inst.transform.matrix[1][1] = 1.0f;
    inst.transform.matrix[2][2] = 1.0f;
    inst.mask = 0xFF;
    inst.instanceShaderBindingTableRecordOffset = 0;
    inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR; // two-sided
    inst.accelerationStructureReference = blasAddr;

    instances_ = make_buffer(sizeof(inst),
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        true);
    std::memcpy(instances_.mapped, &inst, sizeof(inst));
    vmaFlushAllocation(allocator_, instances_.alloc, 0, sizeof(inst)); // non-coherent hosts

    VkAccelerationStructureGeometryKHR tgeom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    tgeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tgeom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    tgeom.geometry.instances.sType =
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    tgeom.geometry.instances.arrayOfPointers = VK_FALSE;
    tgeom.geometry.instances.data.deviceAddress = instances_.addr;

    VkAccelerationStructureBuildGeometryInfoKHR tbgi{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    tbgi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    tbgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    tbgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    tbgi.geometryCount = 1;
    tbgi.pGeometries = &tgeom;

    uint32_t instCount = 1;
    VkAccelerationStructureBuildSizesInfoKHR tsizes{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    p_GetASBuildSizes(device_, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tbgi, &instCount, &tsizes);

    tlas_buf_ = make_buffer(tsizes.accelerationStructureSize,
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        false);
    VkAccelerationStructureCreateInfoKHR taci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    taci.buffer = tlas_buf_.buf;
    taci.size = tsizes.accelerationStructureSize;
    taci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    VK_CHECK(p_CreateAS(device_, &taci, nullptr, &tlas_));

    Buffer tscratch = make_buffer(tsizes.buildScratchSize,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, false, scratch_align_);
    tbgi.dstAccelerationStructure = tlas_;
    tbgi.scratchData.deviceAddress = tscratch.addr;
    VkAccelerationStructureBuildRangeInfoKHR trange{};
    trange.primitiveCount = 1;
    const VkAccelerationStructureBuildRangeInfoKHR* pTRange = &trange;
    ctx.immediate_submit([&](VkCommandBuffer cmd) { p_CmdBuildAS(cmd, 1, &tbgi, &pTRange); });
    destroy_buffer(tscratch);

    std::printf("[photon] RT: built BLAS+TLAS (%u tris)\n", triCount);
}

void RtPass::render(VkContext& ctx, const FrameContext& f, const RtPush& push,
                    VkImageView env_view, VkSampler env_sampler,
                    VkImageView imp_view, VkSampler imp_sampler) {
    if (!ready()) return;
    ensure_guides(f.extent);
    VkImage hdr = ctx.hdr_image();
    VkDescriptorSet set = sets_[f.frame_index];

    // Update this frame's set. Safe to write: begin_frame already waited on this
    // frame-in-flight's fence, so the set isn't in use by the GPU.
    VkWriteDescriptorSetAccelerationStructureKHR asInfo{
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    asInfo.accelerationStructureCount = 1;
    asInfo.pAccelerationStructures = &tlas_;
    VkDescriptorImageInfo imgInfo{};
    imgInfo.imageView = ctx.hdr_view();
    imgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkDescriptorBufferInfo vInfo{vbo_.buf, 0, VK_WHOLE_SIZE};
    VkDescriptorBufferInfo iInfo{ibo_.buf, 0, VK_WHOLE_SIZE};
    VkDescriptorImageInfo envInfo{env_sampler, env_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo impInfo{imp_sampler, imp_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo guideInfo{VK_NULL_HANDLE, guide_views_[f.frame_index], VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo mInfo{mats_.buf, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[8]{};
    w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[0].pNext = &asInfo;
    w[0].dstSet = set;
    w[0].dstBinding = 0;
    w[0].descriptorCount = 1;
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[1].dstSet = set;
    w[1].dstBinding = 1;
    w[1].descriptorCount = 1;
    w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w[1].pImageInfo = &imgInfo;
    w[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[2].dstSet = set;
    w[2].dstBinding = 2;
    w[2].descriptorCount = 1;
    w[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[2].pBufferInfo = &vInfo;
    w[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[3].dstSet = set;
    w[3].dstBinding = 3;
    w[3].descriptorCount = 1;
    w[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[3].pBufferInfo = &iInfo;
    w[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[4].dstSet = set;
    w[4].dstBinding = 4;
    w[4].descriptorCount = 1;
    w[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[4].pImageInfo = &envInfo;
    w[5] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[5].dstSet = set;
    w[5].dstBinding = 5;
    w[5].descriptorCount = 1;
    w[5].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w[5].pImageInfo = &impInfo;
    w[6] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[6].dstSet = set;
    w[6].dstBinding = 6;
    w[6].descriptorCount = 1;
    w[6].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w[6].pImageInfo = &guideInfo;
    w[7] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w[7].dstSet = set;
    w[7].dstBinding = 7;
    w[7].descriptorCount = 1;
    w[7].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[7].pBufferInfo = &mInfo;
    vkUpdateDescriptorSets(device_, 8, w, 0, nullptr);

    // HDR -> GENERAL for the storage write. UNDEFINED is fine: rgen writes every
    // pixel (rmiss for background, rchit for hits), so nothing needs preserving.
    transition_image(f.cmd, hdr, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                     VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                     VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    transition_image(f.cmd, guide_images_[f.frame_index], VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                     VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline_);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipe_layout_, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(f.cmd, pipe_layout_,
                       VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                       0, sizeof(RtPush), &push);
    p_CmdTraceRays(f.cmd, &rgen_region_, &miss_region_, &hit_region_, &call_region_,
                   f.extent.width, f.extent.height, 1);
    transition_image(f.cmd, guide_images_[f.frame_index], VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                     VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

    // HDR -> SHADER_READ_ONLY for bloom/tonemap (matches end_hdr_rendering's exit).
    transition_image(f.cmd, hdr, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void RtPass::ensure_guides(VkExtent2D extent) {
    if (extent.width == guide_extent_.width && extent.height == guide_extent_.height) return;
    // Only extent changes allocate. Resize is infrequent; every frame-in-flight
    // must finish before retiring its old guide image.
    vkDeviceWaitIdle(device_);
    destroy_guides();
    guide_extent_ = extent;
    for (int i = 0; i < VkContext::FRAMES_IN_FLIGHT; ++i) {
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.extent = {extent.width, extent.height, 1};
        ci.mipLevels = ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT;
        VmaAllocationCreateInfo aci{};
        aci.usage = VMA_MEMORY_USAGE_AUTO;
        VK_CHECK(vmaCreateImage(allocator_, &ci, &aci, &guide_images_[i], &guide_allocs_[i], nullptr));
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = guide_images_[i];
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = ci.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(device_, &vi, nullptr, &guide_views_[i]));
    }
}

void RtPass::destroy_guides() {
    for (int i = 0; i < VkContext::FRAMES_IN_FLIGHT; ++i) {
        if (guide_views_[i]) vkDestroyImageView(device_, guide_views_[i], nullptr);
        if (guide_images_[i]) vmaDestroyImage(allocator_, guide_images_[i], guide_allocs_[i]);
        guide_views_[i] = VK_NULL_HANDLE;
        guide_images_[i] = VK_NULL_HANDLE;
        guide_allocs_[i] = nullptr;
    }
    guide_extent_ = {};
}

void RtPass::destroy_geometry() {
    if (tlas_) { p_DestroyAS(device_, tlas_, nullptr); tlas_ = VK_NULL_HANDLE; }
    if (blas_) { p_DestroyAS(device_, blas_, nullptr); blas_ = VK_NULL_HANDLE; }
    destroy_buffer(tlas_buf_);
    destroy_buffer(blas_buf_);
    destroy_buffer(instances_);
    destroy_buffer(vbo_);
    destroy_buffer(ibo_);
    destroy_buffer(mats_);
    index_count_ = 0;
}

void RtPass::shutdown(VkContext&) {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    destroy_geometry();
    destroy_guides();
    destroy_buffer(sbt_);
    if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
    if (pipe_layout_) vkDestroyPipelineLayout(device_, pipe_layout_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    if (dsl_) vkDestroyDescriptorSetLayout(device_, dsl_, nullptr);
    pipeline_ = VK_NULL_HANDLE;
    pipe_layout_ = VK_NULL_HANDLE;
    pool_ = VK_NULL_HANDLE;
    dsl_ = VK_NULL_HANDLE;
}

} // namespace photon
