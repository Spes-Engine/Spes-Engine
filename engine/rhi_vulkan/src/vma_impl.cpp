// Single translation unit for the header-only Vulkan Memory Allocator implementation. VMA itself is
// fetched at a pinned version by CMake; this file only turns on its implementation macro.

#include <volk.h>

#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>
