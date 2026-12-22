#pragma once

#include <memory>

#include "spes/core/result.h"
#include "spes/rhi/device.h"

namespace spes::rhi_vulkan {

struct VulkanDeviceDesc {
    const char* applicationName = "Spes";
    // Prefer a discrete GPU over an integrated one when both are available.
    bool preferDiscreteGpu = true;
    // Enable Vulkan validation layers when available. Ignored in builds that don't ship
    // validation support; creation still succeeds without them.
    bool enableValidation = false;
};

// Create a Vulkan RHI device. Returns Unsupported when Vulkan cannot be loaded or no suitable
// GPU is found. The device owns all Vulkan objects it creates.
Result<std::unique_ptr<spes::rhi::Device>> createVulkanDevice(const VulkanDeviceDesc& desc = {});

}  // namespace spes::rhi_vulkan
