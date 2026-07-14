#pragma once
#include "vk_context.hpp"

#include <string>

namespace photon {

// Saves the most-recently-presented swapchain image to a timestamped PNG.
//
// Call save_swapchain_png() AFTER VkContext::end_frame() returns, i.e. outside
// any active rendering pass. It copies the (already-presented) swapchain image
// into a host-visible VMA buffer via ctx.immediate_submit(), swizzles the
// hardware B8G8R8A8 layout to RGBA, and writes a PNG with stb_image_write.
//
// The swapchain must be created with VK_IMAGE_USAGE_TRANSFER_SRC_BIT (added in
// VkContext::create_swapchain). The capture is blocking (immediate_submit waits
// on its own fence) and is fine for an interactive "press P" workflow.
//
// Returns true and fills out_path on success.
bool save_swapchain_png(VkContext& ctx, const FrameContext& frame,
                        std::string* out_path = nullptr);

} // namespace photon
