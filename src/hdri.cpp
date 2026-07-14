#include "hdri.hpp"

#include "vk_util.hpp"

#include <imgui_impl_vulkan.h>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace photon {

namespace {

// Upload pixel data into a new sampled 2D image (device-local, via staging).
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

uint16_t f32_to_f16(float f) {
    // Quick float->half (round-to-nearest-even not required for radiance data).
    uint32_t x;
    std::memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = (int32_t)((x >> 23) & 0xff) - 127 + 15;
    uint32_t mant = (x >> 13) & 0x3ffu;
    if (exp <= 0) return (uint16_t)sign;              // flush denormals/underflow
    if (exp >= 31) return (uint16_t)(sign | 0x7bffu); // clamp to max half
    return (uint16_t)(sign | ((uint32_t)exp << 10) | mant);
}

} // namespace

void HdriLibrary::init(VkContext& ctx) {
    device_ = ctx.device();
    allocator_ = ctx.allocator();

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT; // equirect wraps in azimuth
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(device_, &sci, nullptr, &sampler_));
}

bool HdriLibrary::load_file(VkContext& ctx, const std::string& path) {
    int w = 0, h = 0, comp = 0;
    float* data = stbi_loadf(path.c_str(), &w, &h, &comp, 3);
    if (!data || w <= 0 || h <= 0) {
        std::fprintf(stderr, "[6photon] HDRI load failed: %s\n", path.c_str());
        if (data) stbi_image_free(data);
        return false;
    }

    HdriEntry e;
    e.path = path;
    e.name = std::filesystem::path(path).stem().string();
    for (auto& c : e.name) c = (char)std::toupper((unsigned char)c);
    e.width = (uint32_t)w;
    e.height = (uint32_t)h;

    // --- irradiance SH (Ramamoorthi & Hanrahan), cosine-convolved -------------
    // Z-up mapping: image top row = zenith (+Z). theta = v*pi from +Z,
    // phi = u*2pi from +X toward +Y. dOmega = (2pi/W)(pi/H) sin(theta).
    {
        glm::vec3 L[9] = {};
        const double dphi = 2.0 * M_PI / w, dtheta = M_PI / h;
        for (int y = 0; y < h; ++y) {
            double theta = (y + 0.5) * dtheta;
            double st = std::sin(theta), ct = std::cos(theta);
            double dom = dphi * dtheta * st;
            for (int x = 0; x < w; ++x) {
                double phi = (x + 0.5) * dphi;
                glm::vec3 d((float)(st * std::cos(phi)), (float)(st * std::sin(phi)), (float)ct);
                const float* px = data + 3 * ((size_t)y * w + x);
                glm::vec3 rad(px[0], px[1], px[2]);
                float Y[9] = {
                    0.282095f,
                    0.488603f * d.y, 0.488603f * d.z, 0.488603f * d.x,
                    1.092548f * d.x * d.y, 1.092548f * d.y * d.z,
                    0.315392f * (3.0f * d.z * d.z - 1.0f),
                    1.092548f * d.x * d.z, 0.546274f * (d.x * d.x - d.y * d.y)};
                for (int i = 0; i < 9; ++i) L[i] += rad * (Y[i] * (float)dom);
            }
        }
        // Cosine lobe convolution coefficients per band.
        const float A[9] = {3.141593f, 2.094395f, 2.094395f, 2.094395f,
                            0.785398f, 0.785398f, 0.785398f, 0.785398f, 0.785398f};
        for (int i = 0; i < 9; ++i) e.sh[i] = L[i] * A[i];
    }

    // --- full-res RGBA16F equirect --------------------------------------------
    {
        std::vector<uint16_t> half((size_t)w * h * 4);
        for (size_t i = 0; i < (size_t)w * h; ++i) {
            half[4 * i + 0] = f32_to_f16(data[3 * i + 0]);
            half[4 * i + 1] = f32_to_f16(data[3 * i + 1]);
            half[4 * i + 2] = f32_to_f16(data[3 * i + 2]);
            half[4 * i + 3] = f32_to_f16(1.0f);
        }
        make_texture(ctx, allocator_, half.data(), e.width, e.height,
                     VK_FORMAT_R16G16B16A16_SFLOAT, 8, &e.image, &e.alloc, &e.view);
    }

    // --- thumbnail (128x64 RGBA8, reinhard + gamma) ----------------------------
    {
        const int tw = 128, th = 64;
        std::vector<uint8_t> px((size_t)tw * th * 4);
        for (int y = 0; y < th; ++y)
            for (int x = 0; x < tw; ++x) {
                int sx = x * w / tw, sy = y * h / th;
                const float* s = data + 3 * ((size_t)sy * w + sx);
                for (int c = 0; c < 3; ++c) {
                    float v = s[c];
                    v = v / (1.0f + v);                       // reinhard
                    v = std::pow(v, 1.0f / 2.2f);             // gamma
                    px[4 * ((size_t)y * tw + x) + c] = (uint8_t)std::clamp(v * 255.0f, 0.0f, 255.0f);
                }
                px[4 * ((size_t)y * tw + x) + 3] = 255;
            }
        make_texture(ctx, allocator_, px.data(), tw, th, VK_FORMAT_R8G8B8A8_UNORM, 4,
                     &e.thumb, &e.thumb_alloc, &e.thumb_view);
        e.thumb_id = ImGui_ImplVulkan_AddTexture(sampler_, e.thumb_view,
                                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }

    stbi_image_free(data);
    entries_.push_back(std::move(e));
    std::printf("[6photon] HDRI: %s (%dx%d)\n", entries_.back().name.c_str(), w, h);
    return true;
}

void HdriLibrary::scan(VkContext& ctx, const std::vector<std::string>& dirs) {
    namespace fs = std::filesystem;
    for (const auto& dir : dirs) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        std::vector<std::string> files;
        for (const auto& de : fs::directory_iterator(dir, ec)) {
            if (!de.is_regular_file()) continue;
            std::string ext = de.path().extension().string();
            for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
            if (ext == ".hdr") files.push_back(de.path().string());
        }
        std::sort(files.begin(), files.end());
        for (const auto& f : files) {
            std::string stem = fs::path(f).stem().string();
            bool dup = false;
            for (const auto& e : entries_)
                if (fs::path(e.path).stem().string() == stem) dup = true;
            if (!dup) load_file(ctx, f);
        }
    }
    if (active_ < 0 && !entries_.empty()) {
        active_ = 0;
        // Prefer a studio light for the default CAD look.
        for (int i = 0; i < (int)entries_.size(); ++i)
            if (entries_[i].name.find("STUDIO_SMALL") != std::string::npos) {
                active_ = i;
                break;
            }
    }
}

void HdriLibrary::set_active(int i) {
    if (i >= 0 && i < (int)entries_.size()) active_ = i;
}

void HdriLibrary::shutdown(VkContext& ctx) {
    (void)ctx;
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    for (auto& e : entries_) {
        if (e.thumb_id) ImGui_ImplVulkan_RemoveTexture(e.thumb_id);
        if (e.thumb_view) vkDestroyImageView(device_, e.thumb_view, nullptr);
        if (e.thumb) vmaDestroyImage(allocator_, e.thumb, e.thumb_alloc);
        if (e.view) vkDestroyImageView(device_, e.view, nullptr);
        if (e.image) vmaDestroyImage(allocator_, e.image, e.alloc);
    }
    entries_.clear();
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
    sampler_ = VK_NULL_HANDLE;
    device_ = VK_NULL_HANDLE;
}

} // namespace photon
