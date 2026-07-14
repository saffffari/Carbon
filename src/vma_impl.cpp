// Single translation unit that compiles the Vulkan Memory Allocator.
// VMA uses the statically-linked Vulkan loader functions by default, which is
// what we want since we link Vulkan::Vulkan.
#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>
