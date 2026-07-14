#pragma once
#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstdlib>

namespace photon {

inline const char* vk_result_str(VkResult r) {
    switch (r) {
        case VK_SUCCESS: return "VK_SUCCESS";
        case VK_NOT_READY: return "VK_NOT_READY";
        case VK_TIMEOUT: return "VK_TIMEOUT";
        case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
        case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
        default: return "VK_ERROR_<other>";
    }
}

#define VK_CHECK(expr)                                                      \
    do {                                                                    \
        VkResult _vk_res = (expr);                                          \
        if (_vk_res != VK_SUCCESS) {                                        \
            std::fprintf(stderr, "[photon] Vulkan error %s at %s:%d (%s)\n",\
                         photon::vk_result_str(_vk_res), __FILE__, __LINE__,\
                         #expr);                                            \
            std::abort();                                                   \
        }                                                                   \
    } while (0)

// Load a compiled SPIR-V shader module by file name (e.g. "point.vert.spv").
// Resolves relative to the executable, then the baked build dir; fatal (with a
// path-naming message) if not found. Defined once in vk_util.cpp.
VkShaderModule load_shader(VkDevice dev, const char* name);

} // namespace photon
