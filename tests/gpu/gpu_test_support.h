#pragma once

// Shared helpers for the GPU integration tests.
#include <doctest.h>

#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "spes/rhi/shader_metadata.h"
#include "spes/rhi_backend/device_factory.h"

namespace spes::gpu_test {

inline std::string envString(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
        return {};
    }
    std::string result(value, length);
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

inline bool envIsSet(const char* name) {
    return !envString(name).empty();
}

// Creates a device with validation enabled using the platform's default backend (Metal on macOS,
// Vulkan elsewhere), or the backend named by SPES_GPU_BACKEND. Machines without a usable GPU skip
// the test with a logged reason, unless SPES_REQUIRE_GPU is set (CI installs a software Vulkan
// driver on Linux and sets it), in which case a missing device is a failure.
struct GpuFixture {
    GpuFixture() {
        rhi_backend::DeviceOptions options;
        options.applicationName = "spes gpu tests";
        options.enableValidation = true;
        const std::string backend = envString("SPES_GPU_BACKEND");
        if (!backend.empty()) {
            options.backend = backend.c_str();
        }
        Result<std::unique_ptr<rhi::Device>> result = rhi_backend::createDevice(options);
        if (result) {
            device = std::move(result.value());
            return;
        }
        if (envIsSet("SPES_REQUIRE_GPU")) {
            FAIL("SPES_REQUIRE_GPU is set but no GPU device could be created: " << result.error().message);
        }
        MESSAGE("skipped: no GPU device (" << result.error().message << ")");
        skipped = true;
    }

    std::unique_ptr<rhi::Device> device;
    bool skipped = false;
};

template <typename T> T require(Result<T>&& result) {
    REQUIRE_MESSAGE(result.hasValue(), (result.hasValue() ? "" : result.error().message));
    return std::move(result.value());
}

// Loads <stem>.spv (Vulkan) or <stem>.metallib + <stem>.workgroup (Metal) and creates a shader.
inline rhi::ShaderHandle loadShader(rhi::Device& device, const std::string& pathWithoutExtension) {
    std::vector<u8> code;
    REQUIRE_MESSAGE(rhi::readShaderModule(pathWithoutExtension, code),
                    "cannot open " << pathWithoutExtension << SPES_SHADER_EXT);
    return require(device.createShader(
        {.code = reinterpret_cast<const u32*>(code.data()),
         .codeSizeBytes = code.size(),
         .computeThreadGroupSize = rhi::readComputeThreadGroupSize(pathWithoutExtension)}));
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
