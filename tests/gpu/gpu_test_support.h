#pragma once

// Shared helpers for the GPU integration tests.
#include <doctest.h>

#include <cstdlib>
#include <memory>
#include <vector>

#include "spes/rhi_vulkan/vulkan_device.h"

namespace spes::gpu_test {

inline bool envIsSet(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
        return false;
    }
    const bool set = value[0] != '\0';
    std::free(value);
    return set;
#else
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0';
#endif
}

// Creates a device with validation enabled. Machines without a usable Vulkan GPU skip the test,
// unless SPES_REQUIRE_GPU is set (CI installs a software driver and sets it), in which case a
// missing device is a failure so the tests cannot silently stop running.
struct GpuFixture {
    GpuFixture() {
        rhi_vulkan::VulkanDeviceDesc desc;
        desc.applicationName = "spes gpu tests";
        desc.enableValidation = true;
        Result<std::unique_ptr<rhi::Device>> result = rhi_vulkan::createVulkanDevice(desc);
        if (result) {
            device = std::move(result.value());
            return;
        }
        if (envIsSet("SPES_REQUIRE_GPU")) {
            FAIL("SPES_REQUIRE_GPU is set but no Vulkan device could be created: " << result.error().message);
        }
        MESSAGE("skipped: no Vulkan device (" << result.error().message << ")");
        skipped = true;
    }

    std::unique_ptr<rhi::Device> device;
    bool skipped = false;
};

template <typename T> T require(Result<T>&& result) {
    REQUIRE_MESSAGE(result.hasValue(), (result.hasValue() ? "" : result.error().message));
    return std::move(result.value());
}

struct Pixel {
    int r, g, b, a;
};

// Pixels of an RGBA8-style readback (4 bytes per texel, tightly packed).
inline Pixel pixelAt(const std::vector<u8>& pixels, u32 width, u32 x, u32 y) {
    const usize i = (static_cast<usize>(y) * width + x) * 4;
    return {pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]};
}

}  // namespace spes::gpu_test
