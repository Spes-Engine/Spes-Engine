#pragma once

#include <memory>

#include "spes/core/result.h"
#include "spes/rhi/device.h"

namespace spes::rhi_metal {

struct MetalDeviceDesc {
    const char* applicationName = "Spes";
    // Enable the Metal debug layer and report validation errors through diagnosticErrorCount().
    bool enableValidation = false;
};

// Creates a Metal 3 RHI device. Returns Unsupported when Metal 3 is unavailable on this machine.
// The device owns all Metal objects it creates; no Objective-C types appear in this header.
Result<std::unique_ptr<rhi::Device>> createMetalDevice(const MetalDeviceDesc& desc = {});

}  // namespace spes::rhi_metal
