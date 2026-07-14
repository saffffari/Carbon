#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace photon {

// HDRI environment library — the easyhdri idea: point it at folders of .hdr
// files, get a thumbnail picker and one-click relighting. Each entry carries
// the full equirect radiance texture (path tracer + IBL specular later), a
// 9-coefficient irradiance SH (real-time diffuse IBL in mesh.frag), and an
// ImGui thumbnail.
struct HdriEntry {
    std::string path;
    std::string name; // display stem, upper-cased

    // Full radiance data is LAZY: decoded + uploaded on first activation, so a
    // library of 8k EXRs costs nothing at startup. `loaded` gates sh/view use.
    bool loaded = false;

    VkImage image = VK_NULL_HANDLE; // full-res RGBA16F equirect
    VmaAllocation alloc{};
    VkImageView view = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;

    VkImage thumb = VK_NULL_HANDLE; // small tonemapped RGBA8 for the picker
    VmaAllocation thumb_alloc{};
    VkImageView thumb_view = VK_NULL_HANDLE;
    VkDescriptorSet thumb_id = VK_NULL_HANDLE; // ImGui texture handle (may be shared placeholder)
    bool own_thumb = false;

    glm::vec3 sh[9]{}; // cosine-convolved irradiance SH (Ramamoorthi)
};

class HdriLibrary {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    // Scan directories for .hdr/.exr files (skips duplicates by stem). Cheap:
    // thumbnails come from sidecar PNGs when present (name.png, or the stem
    // with a trailing _8k-style suffix dropped); radiance decodes lazily on
    // activation. Call after Ui::init so thumbnails can register with ImGui.
    void scan(VkContext& ctx, const std::vector<std::string>& dirs);

    const std::vector<HdriEntry>& entries() const { return entries_; }
    int active() const { return active_; }
    // Activates + lazily decodes/uploads on first use (a one-time hitch for
    // big EXRs, logged). Safe to call every frame with the same index.
    void set_active(int i);
    // Activate the first environment whose name contains `needle` (case-blind).
    void set_active_by_name(const std::string& needle);
    bool empty() const { return entries_.empty(); }

    const HdriEntry* active_entry() const {
        return (active_ >= 0 && active_ < (int)entries_.size()) ? &entries_[active_] : nullptr;
    }
    VkSampler sampler() const { return sampler_; }

private:
    bool ensure_loaded(HdriEntry& e);
    void add_entry(VkContext& ctx, const std::string& path);

    VkContext* ctx_ = nullptr; // for lazy uploads after init
    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkImage placeholder_ = VK_NULL_HANDLE; // shared thumb for entries without sidecars
    VmaAllocation placeholder_alloc_{};
    VkImageView placeholder_view_ = VK_NULL_HANDLE;
    VkDescriptorSet placeholder_id_ = VK_NULL_HANDLE;
    std::vector<HdriEntry> entries_;
    int active_ = -1;
};

} // namespace photon
