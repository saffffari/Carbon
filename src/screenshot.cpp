#include "screenshot.hpp"
#include "vk_util.hpp"

#include <vk_mem_alloc.h>

// stb_image_write: the implementation lives in src/stb_impl.cpp, so here we only
// pull in the declarations.
#include <stb_image_write.h>

#include <cstdint>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace photon {

// Build "progress/photon-YYYYmmdd-HHMMSS.png", falling back to the cwd if the
// progress/ directory can't be created.
static std::string make_output_path() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);

    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count() % 1000;
    static uint64_t sequence = 0;
    std::string name = std::string("photon-") + stamp + "-" +
                       std::to_string(milliseconds) + "-" + std::to_string(++sequence) + ".png";

    std::error_code ec;
    std::filesystem::path dir = "progress";
    if (std::filesystem::exists(dir, ec) || std::filesystem::create_directories(dir, ec)) {
        return (dir / name).string();
    }
    return name; // cwd fallback
}

bool save_swapchain_png(VkContext& ctx, const FrameContext& frame, std::string* out_path) {
    const VkExtent2D ext = frame.extent;
    const uint32_t w = ext.width;
    const uint32_t h = ext.height;
    if (w == 0 || h == 0) return false;

    const VkDeviceSize byte_size = (VkDeviceSize)w * h * 4; // B8G8R8A8 -> 4 bytes/px

    // Host-visible staging buffer (TRANSFER_DST, mapped for readback).
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = byte_size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo aci{};
    aci.usage = VMA_MEMORY_USAGE_AUTO;
    aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer staging = VK_NULL_HANDLE;
    VmaAllocation staging_alloc = VK_NULL_HANDLE;
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(ctx.allocator(), &bci, &aci, &staging, &staging_alloc, &info) != VK_SUCCESS) {
        std::fprintf(stderr, "[photon] screenshot: staging buffer alloc failed\n");
        ctx.end_frame(frame);
        return false;
    }

    VkImage src = frame.swapchain_image;

    // Copy while the application still owns the acquired image. Reading an
    // image after vkQueuePresentKHR hands it to the presentation engine is a
    // race: cold-start captures could pick up a partially composed older frame.
    transition_image(frame.cmd, src, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;   // tightly packed
    region.bufferImageHeight = 0;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageOffset = {0, 0, 0};
    region.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(frame.cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           staging, 1, &region);

    VkBufferMemoryBarrier2 host_barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    host_barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    host_barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    host_barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    host_barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    host_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    host_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    host_barrier.buffer = staging;
    host_barrier.offset = 0;
    host_barrier.size = byte_size;
    VkDependencyInfo host_dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    host_dep.bufferMemoryBarrierCount = 1;
    host_dep.pBufferMemoryBarriers = &host_barrier;
    vkCmdPipelineBarrier2(frame.cmd, &host_dep);

    // end_frame records TRANSFER_SRC -> PRESENT, submits, and presents. The
    // blocking wait below is acceptable for an explicit screenshot operation.
    ctx.end_frame(frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VK_CHECK(vkDeviceWaitIdle(ctx.device()));

    // Make host reads see the device writes (no-op on coherent memory).
    VK_CHECK(vmaInvalidateAllocation(ctx.allocator(), staging_alloc, 0, byte_size));

    // Swizzle B8G8R8A8 -> R8G8B8A8 and force opaque alpha for the PNG.
    const auto* bgra = static_cast<const uint8_t*>(info.pMappedData);
    std::vector<uint8_t> rgba((size_t)byte_size);
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        rgba[i * 4 + 0] = bgra[i * 4 + 2]; // R <- B
        rgba[i * 4 + 1] = bgra[i * 4 + 1]; // G
        rgba[i * 4 + 2] = bgra[i * 4 + 0]; // B <- R
        rgba[i * 4 + 3] = 255;             // opaque
    }

    vmaDestroyBuffer(ctx.allocator(), staging, staging_alloc);

    std::string path = make_output_path();
    stbi_write_png_compression_level = 6;
    int ok = stbi_write_png(path.c_str(), (int)w, (int)h, 4, rgba.data(), (int)(w * 4));
    if (!ok) {
        std::fprintf(stderr, "[photon] screenshot: failed to write %s\n", path.c_str());
        return false;
    }

    std::printf("[photon] saved screenshot %s (%ux%u)\n", path.c_str(), w, h);
    if (out_path) *out_path = path;
    return true;
}

} // namespace photon
