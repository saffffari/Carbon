#pragma once
#include "vk_context.hpp"

#include <glm/glm.hpp>
#include <array>

namespace photon {

// Color-grading controls consumed by tonemap.frag as a push constant. MUST stay
// byte-for-byte identical to the `PC` block in shaders/tonemap.frag: std430
// pairs each vec3 (16-byte aligned, 12 used) with one trailing float -> a clean
// 16-byte slot. Tonemapper: 0 = ACES, 1 = AgX-ish, 2 = Reinhard.
struct GradeParams {
    glm::vec3 lift = glm::vec3(0.0f);  // additive shadow shift
    float exposure = 1.0f;             // linear pre-grade multiplier
    glm::vec3 gamma = glm::vec3(1.0f); // midtone power, 1 = neutral
    float saturation = 1.0f;           // 1 = neutral, 0 = grayscale
    glm::vec3 gain = glm::vec3(1.0f);  // highlight multiplier
    float contrast = 1.0f;             // 1 = neutral (pivot 0.18)
    glm::vec3 tint = glm::vec3(1.0f);  // white-balance multiplier
    float vignette = 0.0f;             // 0 = off, 1 = strong
    float vignette_radius = 0.6f;      // start of falloff (0..1)
    float vignette_soft = 0.5f;        // feather width
    int tonemapper = 0;                // 0 ACES, 1 AgX, 2 Reinhard
    float _pad = 0.0f;                 // keep 16-byte alignment
};
static_assert(sizeof(GradeParams) == 80, "GradeParams must match the std430 PC block");

struct TonemapParams {
    GradeParams grade{};
    // Five normalized rectangles, two packed UNORM16 coordinates per uint.
    // Packing keeps grading + glass within the guaranteed 128-byte limit.
    std::array<glm::uvec4, 3> glass_rects{};
};
static_assert(sizeof(TonemapParams) == 128,
              "TonemapParams must fit Vulkan's guaranteed push constants");

// Fullscreen pass that tonemaps + color-grades the HDR target onto the swapchain.
class TonemapPass {
public:
    void init(VkContext& ctx);
    void shutdown(VkContext& ctx);

    // Point the current frame's descriptor at hdr_view, apply the grade, then
    // draw fullscreen. Must be called inside a swapchain rendering pass.
    void draw(const FrameContext& f, VkImageView hdr_view, const GradeParams& grade,
              const std::array<glm::vec4, 5>& glass_rects);

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_[VkContext::FRAMES_IN_FLIGHT]{};
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

} // namespace photon
