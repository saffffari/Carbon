#include "vk_context.hpp"

#include <stdexcept>
#include <string>
#include "vk_util.hpp"

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace photon {

void transition_image(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
                      VkImageLayout old_layout, VkImageLayout new_layout,
                      VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                      VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = old_layout;
    b.newLayout = new_layout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};

    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

void VkContext::init(GLFWwindow* window, bool prefer_integrated) {
    window_ = window;

    vkb::InstanceBuilder ib;
    ib.set_app_name("Photon").set_engine_name("Photon").require_api_version(1, 3, 0);
    auto with_val = ib.request_validation_layers(true).use_default_debug_messenger().build();
    if (with_val) {
        vkb_instance_ = with_val.value();
    } else {
        std::fprintf(stderr, "[photon] validation layers unavailable (%s); continuing without\n",
                     with_val.error().message().c_str());
        vkb::InstanceBuilder ib2;
        vkb_instance_ = ib2.set_app_name("Photon").require_api_version(1, 3, 0).build().value();
    }
    instance_ = vkb_instance_.instance;

    VK_CHECK(glfwCreateWindowSurface(instance_, window_, nullptr, &surface_));

    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.dynamicRendering = VK_TRUE;
    f13.synchronization2 = VK_TRUE;

    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    f12.bufferDeviceAddress = VK_TRUE;
    f12.separateDepthStencilLayouts = VK_TRUE; // DEPTH_ATTACHMENT_OPTIMAL is otherwise illegal

    // Keep this minimal for portability: MoltenVK / Apple GPUs notably lack
    // shaderInt64, and nothing here uses it (or fillModeNonSolid) — only largePoints
    // is actually needed (point.vert writes gl_PointSize).
    VkPhysicalDeviceFeatures f10{};
    f10.largePoints = VK_TRUE;

    // Hardware ray tracing (raytracer branch): acceleration structures + a real RT
    // pipeline. deferred_host_operations is a required dependency of both extensions;
    // bufferDeviceAddress (f12, above) is required for AS/SBT device addresses.
    VkPhysicalDeviceAccelerationStructureFeaturesKHR f_as{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    f_as.accelerationStructure = VK_TRUE;
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR f_rt{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
    f_rt.rayTracingPipeline = VK_TRUE;

    // Prefer an RT-capable device, but fall back to a plain device so Photon still
    // runs as a point/mesh/gaussian viewer on non-RT GPUs (RtPass then finds null
    // entry points and the app stays on the raster path).
    auto try_select = [&](bool with_rt) {
        vkb::PhysicalDeviceSelector s{vkb_instance_};
        s.set_surface(surface_)
            .set_minimum_version(1, 3)
            .set_required_features(f10)
            .set_required_features_13(f13)
            .set_required_features_12(f12)
            .prefer_gpu_device_type(prefer_integrated ? vkb::PreferredDeviceType::integrated
                                                      : vkb::PreferredDeviceType::discrete);
        if (with_rt) {
            s.add_required_extension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME)
                .add_required_extension(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME)
                .add_required_extension(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME)
                .add_required_extension_features(f_as)
                .add_required_extension_features(f_rt);
        }
        return s.select();
    };

    vkb::PhysicalDevice vkb_phys;
    {
        // Default: prefer an RT-capable discrete GPU. With --igpu we want the
        // integrated GPU (low power) instead — skip the RT-required try, whose hard
        // requirement would otherwise force the discrete GPU and override the
        // integrated preference (integrated GPUs generally lack RT anyway).
        bool selected = false;
        if (!prefer_integrated) {
            auto rt_try = try_select(true);
            if (rt_try) {
                rt_supported_ = true;
                vkb_phys = rt_try.value();
                selected = true;
            } else {
                std::fprintf(stderr, "[photon] no RT-capable GPU (%s); using a raster-only device\n",
                             rt_try.error().message().c_str());
            }
        }
        if (!selected) {
            auto plain = try_select(false);
            if (!plain) {
                std::fprintf(stderr, "[photon] no suitable GPU: %s\n", plain.error().message().c_str());
                std::abort();
            }
            vkb_phys = plain.value();
        }
    }
    phys_ = vkb_phys.physical_device;
    device_type_ = vkb_phys.properties.deviceType;

    // Memory-scale limits, queried once: the biggest DEVICE_LOCAL heap sizes the
    // default point budget; the single-allocation / single-buffer / storage-range
    // caps drive VBO sharding (a 400M-point cloud can't live in one VkBuffer on
    // drivers with the common ~4 GiB allocation ceiling).
    {
        VkPhysicalDeviceMemoryProperties mp{};
        vkGetPhysicalDeviceMemoryProperties(phys_, &mp);
        for (uint32_t i = 0; i < mp.memoryHeapCount; ++i)
            if (mp.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                device_local_heap_ = std::max(device_local_heap_, mp.memoryHeaps[i].size);
        VkPhysicalDeviceMaintenance3Properties m3{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
        VkPhysicalDeviceMaintenance4Properties m4{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_PROPERTIES};
        m3.pNext = &m4; // maintenance4 is core in the 1.3 devices we create
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &m3;
        vkGetPhysicalDeviceProperties2(phys_, &p2);
        max_allocation_bytes_ = m3.maxMemoryAllocationSize;
        max_buffer_bytes_ = m4.maxBufferSize;
        max_storage_range_bytes_ = p2.properties.limits.maxStorageBufferRange;
    }

    vkb::DeviceBuilder db{vkb_phys};
    auto built_device = db.build();
    if (!built_device) {
        // Seen when other processes have exhausted the GPU: say so instead of
        // dying on the empty result.
        throw std::runtime_error("Vulkan device creation failed: " +
                                 built_device.error().message() + " (" +
                                 std::to_string((int)built_device.vk_result()) + ")");
    }
    vkb_device_ = built_device.value();
    device_ = vkb_device_.device;
    graphics_queue_ = vkb_device_.get_queue(vkb::QueueType::graphics).value();
    graphics_qf_ = vkb_device_.get_queue_index(vkb::QueueType::graphics).value();

    std::printf("[photon] GPU: %s\n", vkb_phys.properties.deviceName);

    VmaAllocatorCreateInfo aci{};
    aci.instance = instance_;
    aci.physicalDevice = phys_;
    aci.device = device_;
    aci.vulkanApiVersion = VK_API_VERSION_1_3;
    aci.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    VK_CHECK(vmaCreateAllocator(&aci, &allocator_));

    create_swapchain();
    create_targets();

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = graphics_qf_;
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    for (auto& fr : frames_) {
        VK_CHECK(vkCreateCommandPool(device_, &pci, nullptr, &fr.pool));
        VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cbai.commandPool = fr.pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(device_, &cbai, &fr.cmd));
        VK_CHECK(vkCreateSemaphore(device_, &sci, nullptr, &fr.image_available));
        VK_CHECK(vkCreateFence(device_, &fci, nullptr, &fr.in_flight));
    }

    render_finished_.resize(images_.size());
    for (auto& s : render_finished_) VK_CHECK(vkCreateSemaphore(device_, &sci, nullptr, &s));

    VkCommandPoolCreateInfo ipci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    // immediate_submit resets imm_cmd_ individually — that requires this flag
    // (VUID-vkResetCommandBuffer-commandBuffer-00046).
    ipci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    ipci.queueFamilyIndex = graphics_qf_;
    VK_CHECK(vkCreateCommandPool(device_, &ipci, nullptr, &imm_pool_));
    VkCommandBufferAllocateInfo icbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    icbai.commandPool = imm_pool_;
    icbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    icbai.commandBufferCount = 1;
    VK_CHECK(vkAllocateCommandBuffers(device_, &icbai, &imm_cmd_));
    VkFenceCreateInfo ifci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK_CHECK(vkCreateFence(device_, &ifci, nullptr, &imm_fence_));
}

// Present mode names for the swapchain log line (the low-value core enum).
static const char* present_mode_name(VkPresentModeKHR m) {
    switch (m) {
        case VK_PRESENT_MODE_IMMEDIATE_KHR:    return "IMMEDIATE";
        case VK_PRESENT_MODE_MAILBOX_KHR:      return "MAILBOX";
        case VK_PRESENT_MODE_FIFO_KHR:         return "FIFO";
        case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
        default:                               return "?";
    }
}

bool VkContext::create_swapchain() {
    // On Wayland the surface's currentExtent is 0xFFFFFFFF ("you choose"), so we
    // MUST tell vk-bootstrap the size or it falls back to a tiny extent. Use the
    // real framebuffer size (physical pixels).
    int fbw = 0, fbh = 0;
    glfwGetFramebufferSize(window_, &fbw, &fbh);
    if (fbw <= 0) fbw = 1600;
    if (fbh <= 0) fbh = 900;

    // MAILBOX (when the driver offers it) replaces queued frames instead of
    // blocking on them — lowest input latency without tearing. vk-bootstrap
    // falls back to FIFO automatically where it's unavailable.
    vkb::SwapchainBuilder scb{vkb_device_};
    auto ret = scb.set_old_swapchain(swapchain_)
                   .set_desired_format(VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_SRGB,
                                                          VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
                   .set_desired_present_mode(VK_PRESENT_MODE_MAILBOX_KHR)
                   .set_desired_extent((uint32_t)fbw, (uint32_t)fbh)
                   .add_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                          VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                          VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
                   .build();
    if (!ret) {
        // build() can fail transiently while the compositor is mid-resize (or on a
        // surface that briefly reports a zero/!=requested extent). Don't crash on
        // .value(): keep the current swapchain and let the caller retry next frame.
        std::fprintf(stderr, "[photon] swapchain build failed: %s (VkResult %d) — retrying\n",
                     ret.error().message().c_str(), (int)ret.vk_result());
        return false;
    }
    vkb::Swapchain old = swapchain_;
    swapchain_ = ret.value();
    // Log the mode we actually got (first build + whenever a rebuild changes it).
    if (old.swapchain == VK_NULL_HANDLE || old.present_mode != swapchain_.present_mode)
        std::printf("[photon] present mode: %s\n", present_mode_name(swapchain_.present_mode));
    if (old.swapchain != VK_NULL_HANDLE) {
        old.destroy_image_views(views_);
        vkb::destroy_swapchain(old);
    }
    images_ = swapchain_.get_images().value();
    views_ = swapchain_.get_image_views().value();
    return true;
}

void VkContext::destroy_swapchain() {
    swapchain_.destroy_image_views(views_);
    vkb::destroy_swapchain(swapchain_);
    swapchain_ = {};
    views_.clear();
    images_.clear();
}

void VkContext::create_targets() {
    VkExtent2D ext = swapchain_.extent;

    // Depth
    {
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = depth_format_;
        ici.extent = {ext.width, ext.height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | // TRANSFER_SRC: focus-pick readback
                    VK_IMAGE_USAGE_SAMPLED_BIT;       // SAMPLED: read in the DoF compute pass
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO;
        alloc.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        alloc.priority = 1.0f;
        VK_CHECK(vmaCreateImage(allocator_, &ici, &alloc, &depth_image_, &depth_alloc_, nullptr));

        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = depth_image_;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = depth_format_;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(device_, &ivci, nullptr, &depth_view_));
    }

    // HDR color targets — one per frame in flight (rendered into / compute-written,
    // then sampled by bloom + tonemap). Per-frame so concurrent frames don't race.
    for (int i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = hdr_format_;
        ici.extent = {ext.width, ext.height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                    VK_IMAGE_USAGE_STORAGE_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO;
        alloc.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        alloc.priority = 1.0f;
        VK_CHECK(vmaCreateImage(allocator_, &ici, &alloc, &hdr_image_[i], &hdr_alloc_[i], nullptr));

        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = hdr_image_[i];
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = hdr_format_;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(device_, &ivci, nullptr, &hdr_view_[i]));
    }

    // Persistent RGBA32F accumulation buffer (progressive DoF / path tracing).
    {
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = accum_format_;
        ici.extent = {ext.width, ext.height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_STORAGE_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO;
        alloc.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        alloc.priority = 1.0f;
        VK_CHECK(vmaCreateImage(allocator_, &ici, &alloc, &accum_image_, &accum_alloc_, nullptr));

        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = accum_image_;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = accum_format_;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(device_, &ivci, nullptr, &accum_view_));
    }
}

void VkContext::destroy_targets() {
    if (depth_view_) vkDestroyImageView(device_, depth_view_, nullptr);
    if (depth_image_) vmaDestroyImage(allocator_, depth_image_, depth_alloc_);
    depth_view_ = VK_NULL_HANDLE;
    depth_image_ = VK_NULL_HANDLE;
    for (int i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        if (hdr_view_[i]) vkDestroyImageView(device_, hdr_view_[i], nullptr);
        if (hdr_image_[i]) vmaDestroyImage(allocator_, hdr_image_[i], hdr_alloc_[i]);
        hdr_view_[i] = VK_NULL_HANDLE;
        hdr_image_[i] = VK_NULL_HANDLE;
    }
    if (accum_view_) vkDestroyImageView(device_, accum_view_, nullptr);
    if (accum_image_) vmaDestroyImage(allocator_, accum_image_, accum_alloc_);
    accum_view_ = VK_NULL_HANDLE;
    accum_image_ = VK_NULL_HANDLE;
}

void VkContext::recreate_swapchain() {
    int w = 0, h = 0;
    glfwGetFramebufferSize(window_, &w, &h);
    if (w == 0 || h == 0) return;

    vkDeviceWaitIdle(device_);

    // Rebuild the swapchain FIRST: if build() fails transiently (compositor mid-
    // resize), the old swapchain/targets/semaphores stay intact and we retry next
    // frame instead of tearing everything down and crashing.
    if (!create_swapchain()) {
        resize_pending_ = true;
        return;
    }

    destroy_targets();
    create_targets();

    for (auto& s : render_finished_) vkDestroySemaphore(device_, s, nullptr);
    render_finished_.resize(images_.size());
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (auto& s : render_finished_) VK_CHECK(vkCreateSemaphore(device_, &sci, nullptr, &s));

    resize_pending_ = false;
}

bool VkContext::begin_frame(FrameContext& out) {
    if (resize_pending_) recreate_swapchain();

    auto& fr = frames_[frame_index_];
    VK_CHECK(vkWaitForFences(device_, 1, &fr.in_flight, VK_TRUE, UINT64_MAX));
    // This slot's previous frame is done: so is every frame before it.
    ++frame_serial_;
    collect_retired(false);

    uint32_t image_index = 0;
    VkResult acq = vkAcquireNextImageKHR(device_, swapchain_.swapchain, UINT64_MAX,
                                         fr.image_available, VK_NULL_HANDLE, &image_index);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        recreate_swapchain();
        return false;
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) VK_CHECK(acq);

    VK_CHECK(vkResetFences(device_, 1, &fr.in_flight));
    VK_CHECK(vkResetCommandBuffer(fr.cmd, 0));

    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(fr.cmd, &bi));

    out.cmd = fr.cmd;
    out.image_index = image_index;
    out.frame_index = frame_index_;
    out.extent = swapchain_.extent;
    out.swapchain_image = images_[image_index];
    out.swapchain_view = views_[image_index];
    return true;
}

void VkContext::begin_hdr_rendering(const FrameContext& f, const float clear[4]) {
    transition_image(f.cmd, hdr_image_[f.frame_index], VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    // The depth image is SHARED between the two frames in flight, so this
    // discard-transition must wait for the PREVIOUS frame's depth writes AND its
    // compute-pass depth reads (DoF / volumetric sample it) — a TOP_OF_PIPE
    // first scope would let the clear race frame N-1's still-executing work.
    transition_image(f.cmd, depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                         VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                         VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = hdr_view_[f.frame_index];
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = {{clear[0], clear[1], clear[2], clear[3]}};

    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = depth_view_;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE; // kept so focus-pick can read it
    depth.clearValue.depthStencil = {1.0f, 0};

    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, f.extent};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &color;
    ri.pDepthAttachment = &depth;
    vkCmdBeginRendering(f.cmd, &ri);

    // Negative-height viewport => +Y up for the 3D pass (glm perspective as-is).
    VkViewport vp{0.0f, (float)f.extent.height, (float)f.extent.width,
                  -(float)f.extent.height, 0.0f, 1.0f};
    vkCmdSetViewport(f.cmd, 0, 1, &vp);
    VkRect2D scissor{{0, 0}, f.extent};
    vkCmdSetScissor(f.cmd, 0, 1, &scissor);
}

void VkContext::begin_hdr_rendering_load(const FrameContext& f) {
    transition_image(f.cmd, hdr_image_[f.frame_index], VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = hdr_view_[f.frame_index];
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView = depth_view_;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, f.extent};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &color;
    ri.pDepthAttachment = &depth;
    vkCmdBeginRendering(f.cmd, &ri);

    VkViewport vp{0.0f, (float)f.extent.height, (float)f.extent.width,
                  -(float)f.extent.height, 0.0f, 1.0f};
    vkCmdSetViewport(f.cmd, 0, 1, &vp);
    VkRect2D scissor{{0, 0}, f.extent};
    vkCmdSetScissor(f.cmd, 0, 1, &scissor);
}

void VkContext::set_region(const FrameContext& f, float x, float y, float w, float h,
                           bool yflip) {
    VkViewport vp = yflip ? VkViewport{x, y + h, w, -h, 0.0f, 1.0f}
                          : VkViewport{x, y, w, h, 0.0f, 1.0f};
    vkCmdSetViewport(f.cmd, 0, 1, &vp);
    VkRect2D sc{{(int32_t)x, (int32_t)y}, {(uint32_t)w, (uint32_t)h}};
    vkCmdSetScissor(f.cmd, 0, 1, &sc);
}

void VkContext::end_hdr_rendering(const FrameContext& f) {
    vkCmdEndRendering(f.cmd);
    transition_image(f.cmd, hdr_image_[f.frame_index], VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void VkContext::begin_swapchain_rendering(const FrameContext& f, const float clear[4]) {
    transition_image(f.cmd, f.swapchain_image, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = f.swapchain_view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color = {{clear[0], clear[1], clear[2], clear[3]}};

    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, f.extent};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &color;
    vkCmdBeginRendering(f.cmd, &ri);

    // Standard (positive) viewport: tonemap uses gl_FragCoord, ImGui wants top-left.
    VkViewport vp{0.0f, 0.0f, (float)f.extent.width, (float)f.extent.height, 0.0f, 1.0f};
    vkCmdSetViewport(f.cmd, 0, 1, &vp);
    VkRect2D scissor{{0, 0}, f.extent};
    vkCmdSetScissor(f.cmd, 0, 1, &scissor);
}

void VkContext::end_swapchain_rendering(const FrameContext& f) {
    vkCmdEndRendering(f.cmd);
}

void VkContext::end_frame(const FrameContext& frame, VkImageLayout swapchain_layout) {
    auto& fr = frames_[frame_index_];

    const bool captured = swapchain_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    transition_image(fr.cmd, frame.swapchain_image, VK_IMAGE_ASPECT_COLOR_BIT,
                     swapchain_layout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                     captured ? VK_PIPELINE_STAGE_2_COPY_BIT
                              : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     captured ? VK_ACCESS_2_TRANSFER_READ_BIT
                              : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);

    VK_CHECK(vkEndCommandBuffer(fr.cmd));

    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = fr.image_available;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

    VkSemaphoreSubmitInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    signal.semaphore = render_finished_[frame.image_index];
    // Presentation must not begin until every command touching the acquired
    // image has finished. Screenshot frames append a transfer copy after the
    // color pass, and every frame ends with its PRESENT layout transition.
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkCommandBufferSubmitInfo cmdi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmdi.commandBuffer = fr.cmd;

    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.waitSemaphoreInfoCount = 1;
    si.pWaitSemaphoreInfos = &wait;
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cmdi;
    si.signalSemaphoreInfoCount = 1;
    si.pSignalSemaphoreInfos = &signal;
    VK_CHECK(vkQueueSubmit2(graphics_queue_, 1, &si, fr.in_flight));

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &render_finished_[frame.image_index];
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_.swapchain;
    pi.pImageIndices = &frame.image_index;
    VkResult pres = vkQueuePresentKHR(graphics_queue_, &pi);
    // Recreate only when the swapchain is truly invalid (OUT_OF_DATE) or the window
    // resized. SUBOPTIMAL still presents correctly and Wayland returns it routinely;
    // tearing the swapchain down on it just churns the surface (and on some
    // Mesa/Wayland setups the rebuild's surface-caps query then fails => blank).
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || resize_pending_) {
        recreate_swapchain();
    } else if (pres != VK_SUCCESS && pres != VK_SUBOPTIMAL_KHR) {
        VK_CHECK(pres);
    }

    frame_index_ = (frame_index_ + 1) % FRAMES_IN_FLIGHT;
}

void VkContext::immediate_submit(const std::function<void(VkCommandBuffer)>& fn) {
    VK_CHECK(vkResetFences(device_, 1, &imm_fence_));
    VK_CHECK(vkResetCommandBuffer(imm_cmd_, 0));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(imm_cmd_, &bi));
    fn(imm_cmd_);
    VK_CHECK(vkEndCommandBuffer(imm_cmd_));

    VkCommandBufferSubmitInfo cmdi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmdi.commandBuffer = imm_cmd_;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cmdi;
    VK_CHECK(vkQueueSubmit2(graphics_queue_, 1, &si, imm_fence_));
    VK_CHECK(vkWaitForFences(device_, 1, &imm_fence_, VK_TRUE, UINT64_MAX));
}

float VkContext::read_depth_window(int cx, int cy, int half) {
    // Robust pick for sparse clouds: instead of one pixel's nearest depth (which a
    // lone foreground splat can win), copy a (2*half+1)^2 window and take a LOW
    // percentile of the valid (non-background) depths. That skips the nearest few
    // stray points but stays on the front surface — so the pivot/focus lands on what
    // you're actually looking at, not an invisible point in front of it.
    if (half < 0) half = 0;
    VkExtent2D ext = swapchain_.extent;
    int x0 = std::max(0, cx - half), y0 = std::max(0, cy - half);
    int x1 = std::min((int)ext.width - 1, cx + half);
    int y1 = std::min((int)ext.height - 1, cy + half);
    if (x1 < x0 || y1 < y0) return 1.0f;
    uint32_t w = (uint32_t)(x1 - x0 + 1), h = (uint32_t)(y1 - y0 + 1);
    uint32_t n = w * h;
    vkDeviceWaitIdle(device_); // ensure the last frame's depth is finished

    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = n * sizeof(float);
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer buf{};
    VmaAllocation alloc{};
    VmaAllocationInfo info{};
    VK_CHECK(vmaCreateBuffer(allocator_, &bci, &aci, &buf, &alloc, &info));

    immediate_submit([&](VkCommandBuffer cmd) {
        transition_image(cmd, depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
                         VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
        region.imageOffset = {x0, y0, 0};
        region.imageExtent = {w, h, 1};
        vkCmdCopyImageToBuffer(cmd, depth_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &region);
        transition_image(cmd, depth_image_, VK_IMAGE_ASPECT_DEPTH_BIT,
                         VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                         VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                         VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    });

    std::vector<float> ds;
    ds.reserve(n);
    if (info.pMappedData) {
        // HOST_CACHED readback memory may be non-coherent (ARM, some APU heaps):
        // invalidate before reading or the pick sees stale depth.
        vmaInvalidateAllocation(allocator_, alloc, 0, VK_WHOLE_SIZE);
        const float* p = reinterpret_cast<const float*>(info.pMappedData);
        for (uint32_t i = 0; i < n; ++i)
            if (p[i] < 1.0f) ds.push_back(p[i]); // drop background
    }
    vmaDestroyBuffer(allocator_, buf, alloc);
    if (ds.empty()) return 1.0f; // all background
    std::sort(ds.begin(), ds.end());
    size_t k = (size_t)(0.35f * (float)(ds.size() - 1)); // past near-strays, on the surface
    return ds[k];
}

void VkContext::shutdown() {
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    collect_retired(true);

    vkDestroyFence(device_, imm_fence_, nullptr);
    vkDestroyCommandPool(device_, imm_pool_, nullptr);

    for (auto& s : render_finished_) vkDestroySemaphore(device_, s, nullptr);
    render_finished_.clear();
    for (auto& fr : frames_) {
        vkDestroySemaphore(device_, fr.image_available, nullptr);
        vkDestroyFence(device_, fr.in_flight, nullptr);
        vkDestroyCommandPool(device_, fr.pool, nullptr);
    }

    destroy_targets();
    destroy_swapchain();

    vmaDestroyAllocator(allocator_);
    vkDestroySurfaceKHR(instance_, surface_, nullptr);
    vkb::destroy_device(vkb_device_);
    vkb::destroy_instance(vkb_instance_);
    device_ = VK_NULL_HANDLE;
}

} // namespace photon

namespace photon {

void VkContext::retire(VkBuffer buffer, VmaAllocation alloc) {
    if (buffer == VK_NULL_HANDLE) return;
    retired_.push_back({buffer, alloc, frame_serial_});
}

void VkContext::collect_retired(bool all) {
    // A buffer retired while frame S was the latest one begun may be read by
    // frames up to S. Beginning frame S + FRAMES_IN_FLIGHT waited for the fence
    // of S's slot, so S and everything before it has finished.
    size_t keep = 0;
    for (const Retired& r : retired_) {
        if (all || frame_serial_ >= r.serial + FRAMES_IN_FLIGHT)
            vmaDestroyBuffer(allocator_, r.buffer, r.alloc);
        else
            retired_[keep++] = r;
    }
    retired_.resize(keep);
}

void VkContext::create_filled_buffer(const void* data, VkDeviceSize bytes, VkBufferUsageFlags usage,
                                     VkBuffer* out, VmaAllocation* out_alloc) {
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = bytes;
    bci.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info{};
    VK_CHECK(vmaCreateBuffer(allocator_, &bci, &aci, out, out_alloc, &info));
    VkMemoryPropertyFlags props = 0;
    vmaGetAllocationMemoryProperties(allocator_, *out_alloc, &props);
    if ((props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && info.pMappedData) {
        std::memcpy(info.pMappedData, data, (size_t)bytes);
        VK_CHECK(vmaFlushAllocation(allocator_, *out_alloc, 0, bytes));
        return;
    }
    VkBufferCreateInfo sci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    sci.size = bytes;
    sci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo sai{};
    sai.usage = VMA_MEMORY_USAGE_AUTO;
    sai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer staging{};
    VmaAllocation staging_alloc{};
    VmaAllocationInfo staging_info{};
    VK_CHECK(vmaCreateBuffer(allocator_, &sci, &sai, &staging, &staging_alloc, &staging_info));
    std::memcpy(staging_info.pMappedData, data, (size_t)bytes);
    VK_CHECK(vmaFlushAllocation(allocator_, staging_alloc, 0, bytes));
    const VkBuffer dst = *out;
    immediate_submit([&](VkCommandBuffer cmd) {
        VkBufferCopy region{0, 0, bytes};
        vkCmdCopyBuffer(cmd, staging, dst, 1, &region);
    });
    vmaDestroyBuffer(allocator_, staging, staging_alloc);
}

} // namespace photon
