#include "hdri.hpp"

#include "vk_util.hpp"

#include <imgui_impl_vulkan.h>
#include <stb_image.h>
#include <tinyexr.h>

#include <chrono>
#include <fstream>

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
    ctx_ = &ctx;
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

namespace {

// Decode .hdr (stb) or .exr (tinyexr) into packed RGB floats.
bool decode_radiance(const std::string& path, std::vector<float>* rgb, int* w, int* h) {
    std::string ext = std::filesystem::path(path).extension().string();
    for (auto& ch : ext) ch = (char)std::tolower((unsigned char)ch);
    if (ext == ".exr") {
        float* rgba = nullptr;
        const char* err = nullptr;
        if (LoadEXR(&rgba, w, h, path.c_str(), &err) != TINYEXR_SUCCESS || !rgba) {
            std::fprintf(stderr, "[6photon] EXR load failed: %s (%s)\n", path.c_str(),
                         err ? err : "?");
            if (err) FreeEXRErrorMessage(err);
            return false;
        }
        rgb->resize((size_t)*w * *h * 3);
        for (size_t i = 0; i < (size_t)*w * *h; ++i) {
            (*rgb)[3 * i + 0] = rgba[4 * i + 0];
            (*rgb)[3 * i + 1] = rgba[4 * i + 1];
            (*rgb)[3 * i + 2] = rgba[4 * i + 2];
        }
        free(rgba);
        return true;
    }
    int comp = 0;
    float* data = stbi_loadf(path.c_str(), w, h, &comp, 3);
    if (!data) {
        std::fprintf(stderr, "[6photon] HDR load failed: %s\n", path.c_str());
        return false;
    }
    rgb->assign(data, data + (size_t)*w * *h * 3);
    stbi_image_free(data);
    return true;
}

// Sidecar preview next to the radiance file: "name.png", or the stem with a
// trailing resolution suffix dropped ("ferndale_studio_07_8k" -> ".._07.png").
std::string sidecar_png(const std::string& path) {
    namespace fs = std::filesystem;
    fs::path p(path);
    fs::path cand = p.parent_path() / (p.stem().string() + ".png");
    std::error_code ec;
    if (fs::exists(cand, ec)) return cand.string();
    std::string stem = p.stem().string();
    size_t us = stem.find_last_of('_');
    if (us != std::string::npos && us + 1 < stem.size() &&
        (stem.back() == 'k' || stem.back() == 'K')) {
        cand = p.parent_path() / (stem.substr(0, us) + ".png");
        if (fs::exists(cand, ec)) return cand.string();
    }
    return {};
}

} // namespace

void HdriLibrary::add_entry(VkContext& ctx, const std::string& path) {
    HdriEntry e;
    e.path = path;
    e.name = std::filesystem::path(path).stem().string();
    for (auto& c2 : e.name) c2 = (char)std::toupper((unsigned char)c2);

    // Thumbnail: sidecar preview when available (instant), else the shared
    // placeholder until first activation renders a real one.
    std::string png = sidecar_png(path);
    if (!png.empty()) {
        int w = 0, h = 0, comp = 0;
        unsigned char* img = stbi_load(png.c_str(), &w, &h, &comp, 4);
        if (img && w > 0 && h > 0) {
            // Poly Haven preview sheets stack material balls under the pano —
            // sample only the top 2:1 band (the equirect itself).
            int pano_h = std::min(h, w / 2);
            const int tw = 128, th = 64;
            std::vector<uint8_t> px((size_t)tw * th * 4);
            for (int y = 0; y < th; ++y)
                for (int x = 0; x < tw; ++x) {
                    int sx = x * w / tw, sy = y * pano_h / th;
                    std::memcpy(&px[4 * ((size_t)y * tw + x)],
                                &img[4 * ((size_t)sy * w + sx)], 4);
                    px[4 * ((size_t)y * tw + x) + 3] = 255;
                }
            make_texture(ctx, allocator_, px.data(), tw, th, VK_FORMAT_R8G8B8A8_UNORM, 4,
                         &e.thumb, &e.thumb_alloc, &e.thumb_view);
            e.thumb_id = ImGui_ImplVulkan_AddTexture(sampler_, e.thumb_view,
                                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            e.own_thumb = true;
        }
        if (img) stbi_image_free(img);
    }
    // No sidecar: small radiance files (the bundled 1k .hdr set) are cheap
    // enough to decode for a real thumbnail right now; big ones wait.
    if (e.thumb_id == VK_NULL_HANDLE) {
        std::error_code ec;
        auto fsize = std::filesystem::file_size(path, ec);
        if (!ec && fsize < 20u * 1024 * 1024) {
            std::vector<float> rgb;
            int w = 0, h = 0;
            if (decode_radiance(path, &rgb, &w, &h)) {
                const int tw = 128, th = 64;
                std::vector<uint8_t> px((size_t)tw * th * 4);
                for (int y = 0; y < th; ++y)
                    for (int x = 0; x < tw; ++x) {
                        int sx = x * w / tw, sy = y * h / th;
                        const float* s = rgb.data() + 3 * ((size_t)sy * w + sx);
                        for (int cch = 0; cch < 3; ++cch) {
                            float v = s[cch];
                            v = v / (1.0f + v);
                            v = std::pow(v, 1.0f / 2.2f);
                            px[4 * ((size_t)y * tw + x) + cch] =
                                (uint8_t)std::clamp(v * 255.0f, 0.0f, 255.0f);
                        }
                        px[4 * ((size_t)y * tw + x) + 3] = 255;
                    }
                make_texture(ctx, allocator_, px.data(), tw, th, VK_FORMAT_R8G8B8A8_UNORM, 4,
                             &e.thumb, &e.thumb_alloc, &e.thumb_view);
                e.thumb_id = ImGui_ImplVulkan_AddTexture(
                    sampler_, e.thumb_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                e.own_thumb = true;
            }
        }
    }
    if (e.thumb_id == VK_NULL_HANDLE) {
        if (placeholder_id_ == VK_NULL_HANDLE) {
            const uint8_t dark[4 * 4] = {24, 24, 24, 255, 32, 32, 32, 255,
                                         32, 32, 32, 255, 24, 24, 24, 255};
            make_texture(ctx, allocator_, dark, 2, 2, VK_FORMAT_R8G8B8A8_UNORM, 4,
                         &placeholder_, &placeholder_alloc_, &placeholder_view_);
            placeholder_id_ = ImGui_ImplVulkan_AddTexture(
                sampler_, placeholder_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        e.thumb_id = placeholder_id_;
    }
    entries_.push_back(std::move(e));
}

namespace {

struct CacheHeader {
    char magic[8];         // "6PHDRI1"
    uint32_t w, h;
    uint64_t src_size;     // source file size + mtime as the invalidation key
    int64_t src_mtime;
    float sh[27];
};

std::string cache_path_for(const std::string& src) {
    const char* home = std::getenv("HOME");
    std::filesystem::path dir =
        std::filesystem::path(home ? home : ".") / ".cache" / "6photon" / "hdri";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / (std::filesystem::path(src).stem().string() + ".6ph")).string();
}

bool src_key(const std::string& src, uint64_t* size, int64_t* mtime) {
    std::error_code ec;
    auto sz = std::filesystem::file_size(src, ec);
    if (ec) return false;
    auto mt = std::filesystem::last_write_time(src, ec);
    if (ec) return false;
    *size = (uint64_t)sz;
    *mtime = (int64_t)mt.time_since_epoch().count();
    return true;
}

} // namespace

bool HdriLibrary::ensure_loaded(HdriEntry& e) {
    if (e.loaded) return true;
    auto t0 = std::chrono::steady_clock::now();

    uint64_t ssize = 0;
    int64_t smtime = 0;
    src_key(e.path, &ssize, &smtime);
    const std::string cpath = cache_path_for(e.path);

    // --- fast path: decoded-cache hit -----------------------------------------
    {
        std::ifstream cf(cpath, std::ios::binary);
        CacheHeader hd{};
        if (cf && cf.read(reinterpret_cast<char*>(&hd), sizeof(hd)) &&
            std::memcmp(hd.magic, "6PHDRI1", 7) == 0 && hd.src_size == ssize &&
            hd.src_mtime == smtime && hd.w > 0 && hd.h > 0) {
            std::vector<uint16_t> half((size_t)hd.w * hd.h * 4);
            if (cf.read(reinterpret_cast<char*>(half.data()),
                        (std::streamsize)(half.size() * 2))) {
                e.width = hd.w;
                e.height = hd.h;
                std::memcpy(e.sh, hd.sh, sizeof(hd.sh));
                make_texture(*ctx_, allocator_, half.data(), e.width, e.height,
                             VK_FORMAT_R16G16B16A16_SFLOAT, 8, &e.image, &e.alloc, &e.view);
                e.loaded = true;
                double ms = std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - t0).count();
                std::printf("[6photon] HDRI cached-load: %s (%ux%u, %.0f ms)\n",
                            e.name.c_str(), e.width, e.height, ms);
                return true;
            }
        }
    }

    std::vector<float> rgb;
    int w = 0, h = 0;
    if (!decode_radiance(e.path, &rgb, &w, &h)) return false;
    e.width = (uint32_t)w;
    e.height = (uint32_t)h;
    const float* data = rgb.data();

    // --- irradiance SH (Ramamoorthi), cosine-convolved -------------------------
    // Subsampled: SH is 9 numbers of pure low frequency — ~1M samples measure it
    // exactly as well as 134M, and keep 8k+ activations quick.
    {
        int stride = std::max(1, (int)std::sqrt((double)w * h / 1.2e6));
        glm::vec3 L[9] = {};
        const double dphi = 2.0 * M_PI / w, dtheta = M_PI / h;
        for (int y = 0; y < h; y += stride) {
            double theta = (y + 0.5) * dtheta;
            double st = std::sin(theta), ct = std::cos(theta);
            double dom = dphi * dtheta * st * stride * stride;
            for (int x = 0; x < w; x += stride) {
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
        const float A[9] = {3.141593f, 2.094395f, 2.094395f, 2.094395f,
                            0.785398f, 0.785398f, 0.785398f, 0.785398f, 0.785398f};
        for (int i = 0; i < 9; ++i) e.sh[i] = L[i] * A[i];
    }

    // --- full-res RGBA16F equirect + decode cache --------------------------------
    {
        std::vector<uint16_t> half((size_t)w * h * 4);
        for (size_t i = 0; i < (size_t)w * h; ++i) {
            half[4 * i + 0] = f32_to_f16(data[3 * i + 0]);
            half[4 * i + 1] = f32_to_f16(data[3 * i + 1]);
            half[4 * i + 2] = f32_to_f16(data[3 * i + 2]);
            half[4 * i + 3] = f32_to_f16(1.0f);
        }
        make_texture(*ctx_, allocator_, half.data(), e.width, e.height,
                     VK_FORMAT_R16G16B16A16_SFLOAT, 8, &e.image, &e.alloc, &e.view);

        CacheHeader hd{};
        std::memcpy(hd.magic, "6PHDRI1", 8);
        hd.w = e.width;
        hd.h = e.height;
        hd.src_size = ssize;
        hd.src_mtime = smtime;
        std::memcpy(hd.sh, e.sh, sizeof(hd.sh));
        std::ofstream cf(cpath, std::ios::binary | std::ios::trunc);
        if (cf) {
            cf.write(reinterpret_cast<const char*>(&hd), sizeof(hd));
            cf.write(reinterpret_cast<const char*>(half.data()),
                     (std::streamsize)(half.size() * 2));
        }
    }

    // --- thumbnail upgrade (only if we only had the placeholder) -----------------
    if (!e.own_thumb) {
        const int tw = 128, th = 64;
        std::vector<uint8_t> px((size_t)tw * th * 4);
        for (int y = 0; y < th; ++y)
            for (int x = 0; x < tw; ++x) {
                int sx = x * w / tw, sy = y * h / th;
                const float* s = data + 3 * ((size_t)sy * w + sx);
                for (int cch = 0; cch < 3; ++cch) {
                    float v = s[cch];
                    v = v / (1.0f + v);
                    v = std::pow(v, 1.0f / 2.2f);
                    px[4 * ((size_t)y * tw + x) + cch] =
                        (uint8_t)std::clamp(v * 255.0f, 0.0f, 255.0f);
                }
                px[4 * ((size_t)y * tw + x) + 3] = 255;
            }
        make_texture(*ctx_, allocator_, px.data(), tw, th, VK_FORMAT_R8G8B8A8_UNORM, 4,
                     &e.thumb, &e.thumb_alloc, &e.thumb_view);
        e.thumb_id = ImGui_ImplVulkan_AddTexture(sampler_, e.thumb_view,
                                                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        e.own_thumb = true;
    }

    e.loaded = true;
    double ms = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - t0).count();
    std::printf("[6photon] HDRI loaded: %s (%dx%d, %.0f ms, %.0f MB VRAM)\n",
                e.name.c_str(), w, h, ms, (double)w * h * 8 / 1e6);
    return true;
}

void HdriLibrary::scan(VkContext& ctx, const std::vector<std::string>& dirs) {
    namespace fs = std::filesystem;
    for (const auto& dir : dirs) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        std::vector<std::string> files;
        // Recursive + symlink-following: a library folder can hold subfolders
        // or links to collections on other drives (read-only mounts included).
        for (const auto& de : fs::recursive_directory_iterator(
                 dir, fs::directory_options::follow_directory_symlink |
                          fs::directory_options::skip_permission_denied, ec)) {
            if (!de.is_regular_file()) continue;
            std::string ext = de.path().extension().string();
            for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
            if (ext == ".hdr" || ext == ".exr") files.push_back(de.path().string());
        }
        std::sort(files.begin(), files.end());
        for (const auto& f : files) {
            std::string stem = fs::path(f).stem().string();
            bool dup = false;
            for (const auto& e : entries_)
                if (fs::path(e.path).stem().string() == stem) dup = true;
            if (!dup) add_entry(ctx, f);
        }
    }
    if (active_ < 0 && !entries_.empty()) {
        int pick = 0;
        // Default: STUDIO_SMALL_03 (the house light), else any studio.
        for (const char* want : {"STUDIO_SMALL_03", "STUDIO_SMALL"}) {
            bool found = false;
            for (int i = 0; i < (int)entries_.size() && !found; ++i)
                if (entries_[i].name.find(want) != std::string::npos) {
                    pick = i;
                    found = true;
                }
            if (found) break;
        }
        set_active(pick); // decodes just this one; the rest stay cold
    }
    std::printf("[6photon] HDRI library: %zu environments\n", entries_.size());
}

void HdriLibrary::set_active_by_name(const std::string& needle) {
    std::string up = needle;
    for (auto& ch : up) ch = (char)std::toupper((unsigned char)ch);
    for (int i = 0; i < (int)entries_.size(); ++i)
        if (entries_[i].name.find(up) != std::string::npos) {
            set_active(i);
            return;
        }
    std::fprintf(stderr, "[6photon] no HDRI matching '%s'\n", needle.c_str());
}

void HdriLibrary::set_active(int i) {
    if (i < 0 || i >= (int)entries_.size() || i == active_) return;
    if (ensure_loaded(entries_[i])) active_ = i;
}

void HdriLibrary::shutdown(VkContext& ctx) {
    (void)ctx;
    if (!device_) return;
    vkDeviceWaitIdle(device_);
    for (auto& e : entries_) {
        if (e.own_thumb && e.thumb_id) ImGui_ImplVulkan_RemoveTexture(e.thumb_id);
        if (e.thumb_view) vkDestroyImageView(device_, e.thumb_view, nullptr);
        if (e.thumb) vmaDestroyImage(allocator_, e.thumb, e.thumb_alloc);
        if (e.view) vkDestroyImageView(device_, e.view, nullptr);
        if (e.image) vmaDestroyImage(allocator_, e.image, e.alloc);
    }
    if (placeholder_id_) ImGui_ImplVulkan_RemoveTexture(placeholder_id_);
    if (placeholder_view_) vkDestroyImageView(device_, placeholder_view_, nullptr);
    if (placeholder_) vmaDestroyImage(allocator_, placeholder_, placeholder_alloc_);
    placeholder_ = VK_NULL_HANDLE;
    placeholder_view_ = VK_NULL_HANDLE;
    placeholder_id_ = VK_NULL_HANDLE;
    entries_.clear();
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
    sampler_ = VK_NULL_HANDLE;
    device_ = VK_NULL_HANDLE;
}

} // namespace photon
