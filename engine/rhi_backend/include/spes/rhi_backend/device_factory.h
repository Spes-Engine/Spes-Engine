#pragma once

// Picks the platform's default RHI backend (Metal on macOS, Vulkan elsewhere) and parses the
// --backend=vulkan|metal override. Both backends implement the same rhi::Device contract.
#include <cstring>
#include <memory>

#include "spes/core/platform.h"
#include "spes/core/result.h"
#include "spes/rhi/device.h"
#include "spes/rhi_vulkan/vulkan_device.h"
#if SPES_PLATFORM_MACOS
#include "spes/rhi_metal/metal_device.h"
#endif

namespace spes::rhi_backend {

struct DeviceOptions {
    const char* applicationName = "Spes";
    bool enableValidation = false;
    const char* backend = nullptr;  // nullptr = platform default, "vulkan" or "metal" to override
};

inline Result<std::unique_ptr<rhi::Device>> createDevice(const DeviceOptions& options = {}) {
    const bool wantVulkan = options.backend != nullptr && std::strcmp(options.backend, "vulkan") == 0;
    const bool wantMetal = options.backend != nullptr && std::strcmp(options.backend, "metal") == 0;
    if (options.backend != nullptr && !wantVulkan && !wantMetal) {
        return makeError(ErrorCode::InvalidArgument, "unknown backend (expected vulkan or metal)");
    }
#if SPES_PLATFORM_MACOS
    if (wantVulkan) {
        return makeError(ErrorCode::Unsupported,
                         "Vulkan is not available on macOS (MoltenVK is not used)");
    }
    rhi_metal::MetalDeviceDesc desc;
    desc.applicationName = options.applicationName;
    desc.enableValidation = options.enableValidation;
    return rhi_metal::createMetalDevice(desc);
#else
    if (wantMetal) {
        return makeError(ErrorCode::Unsupported, "Metal is only available on macOS");
    }
    rhi_vulkan::VulkanDeviceDesc desc;
    desc.applicationName = options.applicationName;
    desc.enableValidation = options.enableValidation;
    return rhi_vulkan::createVulkanDevice(desc);
#endif
}

}  // namespace spes::rhi_backend
