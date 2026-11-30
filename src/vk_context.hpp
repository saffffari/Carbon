#pragma once
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <VkBootstrap.h>

#include <array>
#include <functional>
#include <vector>

struct GLFWwindow;

namespace photon {

// Everything a draw needs for the current frame.
struct FrameContext {
    VkCommandBuffer cmd{};
    uint32_t image_index{};
    uint32_t frame_index{}; // 0..FRAMES_IN_FLIGHT-1, for per-frame resources
    VkExtent2D extent{};
    VkImage swapchain_image{};
    VkImageView swapchain_view{};
};

// Owns the Vulkan device, swapchain, an HDR render target, depth, and per-frame
// sync. Uses Vulkan 1.3 dynamic rendering + sync2 (no legacy render passes).
//
// Frame shape:
//   begin_frame
//     begin_hdr_rendering / <draw 3D> / end_hdr_rendering   (-> HDR readable)
//     begin_swapchain_rendering / <tonemap, ImGui> / end_swapchain_rendering
//   end_frame
class VkContext {
public:
    static constexpr int FRAMES_IN_FLIGHT = 2;

    void init(GLFWwindow* window, bool prefer_integrated = false);
    void shutdown();

    // Acquire + begin recording. Returns false if the swapchain was out of date.
    bool begin_frame(FrameContext& out);
    // Submit and present the frame. Screenshot capture may leave the swapchain
    // image in TRANSFER_SRC_OPTIMAL after recording its copy; normal rendering
    // leaves it in COLOR_ATTACHMENT_OPTIMAL.
    void end_frame(const FrameContext& frame,
                   VkImageLayout swapchain_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

    // HDR target (RGBA16F): the 3D scene renders here, then gets tonemapped.
    void begin_hdr_rendering(const FrameContext& f, const float clear[4]);
    // Restrict subsequent draws to a framebuffer-pixel tile (multi-view).
    // yflip matches the negative-height 3D viewport convention.
    void set_region(const FrameContext& f, float x, float y, float w, float h, bool yflip);
    void end_hdr_rendering(const FrameContext& f); // -> SHADER_READ_ONLY
    // Re-open the HDR target with LOAD ops (overlay passes after a compute step,
    // e.g. edge lines on top of the SSAO'd fill). Expects the HDR image in
    // SHADER_READ_ONLY (what end_hdr_rendering leaves) and depth untouched in
    // DEPTH_ATTACHMENT_OPTIMAL. Close with end_hdr_rendering as usual.
    void begin_hdr_rendering_load(const FrameContext& f);

    // Swapchain pass (fullscreen tonemap, UI).
    void begin_swapchain_rendering(const FrameContext& f, const float clear[4]);
    void end_swapchain_rendering(const FrameContext& f);

    void notify_resize() { resize_pending_ = true; }
    void immediate_submit(const std::function<void(VkCommandBuffer)>& fn);
    // Retire a buffer that frames in flight may still read. It is destroyed
    // once every frame that could have recorded it has finished, so replacing
    // geometry never waits for the GPU.
    void retire(VkBuffer buffer, VmaAllocation alloc);
    // A new buffer holding `bytes` of `data`. Prefers memory the CPU writes
    // directly (device-local and host-visible where the GPU has it) so an edit
    // uploads without any GPU round trip; otherwise one staged copy that waits
    // only for itself.
    void create_filled_buffer(const void* data, VkDeviceSize bytes, VkBufferUsageFlags usage,
                              VkBuffer* out, VmaAllocation* out_alloc);

    // Robust depth pick over a (2*half+1)^2 window: low-percentile of the valid
    // (non-background) samples, so a lone foreground splat can't hijack the pick.
    float read_depth_window(int px, int py, int half = 7);

    VkDevice device() const { return device_; }
    VkPhysicalDevice physical_device() const { return phys_; }
    bool rt_supported() const { return rt_supported_; } // device enabled the KHR ray-tracing extensions
    // Integrated/CPU GPU (laptop iGPU, Apple Silicon via MoltenVK) — drives auto-lite.
    bool is_integrated() const {
        return device_type_ == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ||
               device_type_ == VK_PHYSICAL_DEVICE_TYPE_CPU;
    }
    VkInstance instance() const { return instance_; }
    VmaAllocator allocator() const { return allocator_; }
    // Memory-scale limits (queried once at init). Heap size drives the default
    // point budget; the allocation/buffer/storage caps drive VBO sharding.
    VkDeviceSize device_local_heap_bytes() const { return device_local_heap_; }
    VkDeviceSize max_allocation_bytes() const { return max_allocation_bytes_; }
    VkDeviceSize max_buffer_bytes() const { return max_buffer_bytes_; }
    VkDeviceSize max_storage_range_bytes() const { return max_storage_range_bytes_; }
    VkQueue graphics_queue() const { return graphics_queue_; }
    uint32_t graphics_queue_family() const { return graphics_qf_; }
    VkFormat color_format() const { return swapchain_.image_format; }
    VkFormat depth_format() const { return depth_format_; }
    VkFormat hdr_format() const { return hdr_format_; }
    // Per-frame-in-flight HDR targets: returns the current frame's image/view so
    // frame N+1's writes never race frame N's tonemap read of the same image.
    VkImage hdr_image() const { return hdr_image_[frame_index_]; }
    VkImageView hdr_view() const { return hdr_view_[frame_index_]; }
    // Shared D32 depth target (single image; left in DEPTH_ATTACHMENT_OPTIMAL
    // after the HDR pass). Sampled by the DoF pass (see VK_IMAGE_USAGE_SAMPLED_BIT
    // on create); callers that transition it must restore DEPTH_ATTACHMENT_OPTIMAL.
    VkImage depth_image() const { return depth_image_; }
    VkImageView depth_view() const { return depth_view_; }
    // Persistent RGBA32F accumulation buffer for progressive DoF / path tracing.
    VkImage accum_image() const { return accum_image_; }
    VkImageView accum_view() const { return accum_view_; }
    VkExtent2D extent() const { return swapchain_.extent; }
    uint32_t swapchain_image_count() const { return (uint32_t)images_.size(); }

private:
    bool create_swapchain(); // false if the swapchain build failed (transient surface state)
    void destroy_swapchain();
    void create_targets(); // depth + HDR
    void destroy_targets();
    void recreate_swapchain();

    GLFWwindow* window_{};

    vkb::Instance vkb_instance_{};
    vkb::Device vkb_device_{};
    vkb::Swapchain swapchain_{};

    VkInstance instance_{};
    VkSurfaceKHR surface_{};
    VkPhysicalDevice phys_{};
    bool rt_supported_ = false; // true if the device was created with the RT extensions
    VkPhysicalDeviceType device_type_ = VK_PHYSICAL_DEVICE_TYPE_OTHER; // for auto-lite on integrated GPUs
    VkDevice device_{};
    VmaAllocator allocator_{};
    VkQueue graphics_queue_{};
    uint32_t graphics_qf_{};

    VkDeviceSize device_local_heap_ = 0;
    VkDeviceSize max_allocation_bytes_ = 0;
    VkDeviceSize max_buffer_bytes_ = 0;
    VkDeviceSize max_storage_range_bytes_ = 0;

    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;

    VkImage depth_image_{};
    VmaAllocation depth_alloc_{};
    VkImageView depth_view_{};
    VkFormat depth_format_ = VK_FORMAT_D32_SFLOAT;

    VkImage hdr_image_[FRAMES_IN_FLIGHT]{};
    VmaAllocation hdr_alloc_[FRAMES_IN_FLIGHT]{};
    VkImageView hdr_view_[FRAMES_IN_FLIGHT]{};
    VkFormat hdr_format_ = VK_FORMAT_R16G16B16A16_SFLOAT;

    VkImage accum_image_{}; // persistent RGBA32F accumulation (progressive DoF)
    VmaAllocation accum_alloc_{};
    VkImageView accum_view_{};
    VkFormat accum_format_ = VK_FORMAT_R32G32B32A32_SFLOAT;

    struct PerFrame {
        VkCommandPool pool{};
        VkCommandBuffer cmd{};
        VkSemaphore image_available{};
        VkFence in_flight{};
    };
    std::array<PerFrame, FRAMES_IN_FLIGHT> frames_{};
    std::vector<VkSemaphore> render_finished_; // one per swapchain image
    uint32_t frame_index_ = 0;
    // Frames begun so far; retired buffers wait FRAMES_IN_FLIGHT more.
    uint64_t frame_serial_ = 0;
    struct Retired {
        VkBuffer buffer;
        VmaAllocation alloc;
        uint64_t serial;
    };
    std::vector<Retired> retired_;
    void collect_retired(bool all);
    bool resize_pending_ = false;

    VkCommandPool imm_pool_{};
    VkCommandBuffer imm_cmd_{};
    VkFence imm_fence_{};
};

void transition_image(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
                      VkImageLayout old_layout, VkImageLayout new_layout,
                      VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                      VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access);

} // namespace photon
