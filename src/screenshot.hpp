#pragma once
#include "vk_context.hpp"

#include <string>

namespace photon {

// Saves the fully composed current swapchain image to a timestamped PNG.
//
// Call save_swapchain_png() after end_swapchain_rendering(), instead of calling
// VkContext::end_frame(). It records the copy into the frame command buffer
// before presentation, submits/presents the frame itself, then blocks until the
// staging data is ready. Capturing before presentation avoids racing the window
// system for ownership of an already-presented swapchain image.
//
// The swapchain must be created with VK_IMAGE_USAGE_TRANSFER_SRC_BIT (added in
// VkContext::create_swapchain). The capture is blocking and is fine for an
// interactive "press P" workflow.
//
// Returns true and fills out_path on success.
bool save_swapchain_png(VkContext& ctx, const FrameContext& frame,
                        std::string* out_path = nullptr);

} // namespace photon
