// rend-rewrite: the one translation unit that compiles the vendored Vulkan Memory Allocator
// (Code/RendVk/External/vma). Vulkan functions come from the linked loader
// (VMA_STATIC_VULKAN_FUNCTIONS, set for the whole library in RendVk.cmake).
#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>
