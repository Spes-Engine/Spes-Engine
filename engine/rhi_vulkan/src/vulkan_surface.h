#pragma once

// Kept free of Vulkan platform headers so any file can include it. The implementation
// (vulkan_surface.cpp) is the only file that sees X11 / Wayland / Windows headers.
#include <vulkan/vulkan_core.h>

#include "spes/core/result.h"
#include "spes/rhi/types.h"

namespace spes::rhi::vulkan {

// Creates a VkSurfaceKHR for a native window. Fails with Unsupported when the window kind is not
// supported on this platform, and with InvalidArgument when a required handle is missing.
Result<VkSurfaceKHR> createPlatformSurface(VkInstance instance, const NativeWindow& window);

}  // namespace spes::rhi::vulkan
