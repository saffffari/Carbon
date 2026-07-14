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

    VkImage image = VK_NULL_HANDLE; // full-res RGBA16F equirect
    VmaAllocation alloc{};
    VkImageView view = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;

    VkImage thumb = VK_NULL_HANDLE; // small tonemapped RGBA8 for the picker
    VmaAllocation thumb_alloc{};
    VkImageView thumb_view = VK_NULL_HANDLE;
    VkDescriptorSet thumb_id = VK_NULL_HANDLE; // ImGui texture handle

    glm::vec3 sh[9]{}; // cosine-convolved irradiance SH (Ramamoorthi)
};

class HdriLibrary {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    // Scan directories for .hdr files and load them (skips duplicates by stem).
    // Call after Ui::init if thumbnails should appear in ImGui.
    void scan(VkContext& ctx, const std::vector<std::string>& dirs);

    const std::vector<HdriEntry>& entries() const { return entries_; }
    int active() const { return active_; }
    void set_active(int i);
    bool empty() const { return entries_.empty(); }

    const HdriEntry* active_entry() const {
        return (active_ >= 0 && active_ < (int)entries_.size()) ? &entries_[active_] : nullptr;
    }
    VkSampler sampler() const { return sampler_; }

private:
    bool load_file(VkContext& ctx, const std::string& path);

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    VkSampler sampler_ = VK_NULL_HANDLE;
    std::vector<HdriEntry> entries_;
    int active_ = -1;
};

} // namespace photon
