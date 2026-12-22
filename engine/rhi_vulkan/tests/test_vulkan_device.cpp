#include <doctest.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "spes/rhi_vulkan/vulkan_device.h"

#ifndef SPES_HAVE_TEST_SHADERS
#define SPES_HAVE_TEST_SHADERS 0
#endif

using namespace spes;
using namespace spes::rhi;
using namespace spes::rhi_vulkan;

namespace {

bool envIsSet(const char* name) {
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

// Creates a device with validation enabled. Machines without a usable Vulkan GPU skip these tests,
// unless SPES_REQUIRE_GPU is set (CI installs a software driver and sets it), in which case a missing
// device is a failure so the tests cannot silently stop running.
struct GpuFixture {
    GpuFixture() {
        VulkanDeviceDesc desc;
        desc.applicationName = "spes rhi tests";
        desc.enableValidation = true;
        Result<std::unique_ptr<Device>> result = createVulkanDevice(desc);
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

    std::unique_ptr<Device> device;
    bool skipped = false;
};

template <typename T> T require(Result<T>&& result) {
    REQUIRE_MESSAGE(result.hasValue(), (result.hasValue() ? "" : result.error().message));
    return std::move(result.value());
}

// Copies a texture (RGBA8, 4 bytes per texel) back to the CPU.
std::vector<u8> readTexture(Device& device, TextureHandle texture, u32 width, u32 height) {
    const usize sizeBytes = static_cast<usize>(width) * height * 4;
    const BufferHandle readback = require(device.createBuffer(
        {.size = sizeBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    commands->transition(texture, ResourceState::CopySource);
    commands->transition(readback, ResourceState::CopyDest);
    commands->copyTextureToBuffer(texture, readback);
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));

    device.invalidateBuffer(readback);
    const u8* mapped = static_cast<const u8*>(device.mapBuffer(readback));
    REQUIRE(mapped != nullptr);
    std::vector<u8> pixels(mapped, mapped + sizeBytes);
    device.destroyBuffer(readback);
    return pixels;
}

struct Pixel {
    int r, g, b, a;
};

Pixel pixelAt(const std::vector<u8>& pixels, u32 width, u32 x, u32 y) {
    const usize i = (static_cast<usize>(y) * width + x) * 4;
    return {pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]};
}

}  // namespace

TEST_CASE("a device can be created and describes the GPU") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    const DeviceInfo& info = gpu.device->info();
    CHECK(std::strlen(info.name) > 0);
    CHECK((info.apiMajor > 1 || (info.apiMajor == 1 && info.apiMinor >= 3)));
    CHECK(gpu.device->diagnosticErrorCount() == 0);
}

TEST_CASE("data survives a round trip through GPU-only memory") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;

    constexpr usize kCount = 1024;
    constexpr usize kBytes = kCount * sizeof(u32);

    const BufferHandle upload = require(device.createBuffer(
        {.size = kBytes, .usage = BufferUsage::CopySource, .memory = MemoryType::Upload}));
    const BufferHandle gpuOnly =
        require(device.createBuffer({.size = kBytes,
                                     .usage = BufferUsage::CopySource | BufferUsage::CopyDest,
                                     .memory = MemoryType::GpuOnly}));
    const BufferHandle readback = require(device.createBuffer(
        {.size = kBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    CHECK(device.mapBuffer(gpuOnly) == nullptr);  // GPU-only memory is not mapped
    u32* source = static_cast<u32*>(device.mapBuffer(upload));
    REQUIRE(source != nullptr);
    for (u32 i = 0; i < kCount; ++i) {
        source[i] = i * 2654435761u;
    }
    device.flushBuffer(upload);

    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    commands->transition(upload, ResourceState::CopySource);
    commands->transition(gpuOnly, ResourceState::CopyDest);
    commands->copyBuffer(upload, gpuOnly, kBytes, 0, 0);
    commands->transition(gpuOnly, ResourceState::CopySource);
    commands->transition(readback, ResourceState::CopyDest);
    commands->copyBuffer(gpuOnly, readback, kBytes, 0, 0);
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));

    device.invalidateBuffer(readback);
    const u32* result = static_cast<const u32*>(device.mapBuffer(readback));
    REQUIRE(result != nullptr);
    CHECK(std::memcmp(result, source, kBytes) == 0);

    device.destroyBuffer(upload);
    device.destroyBuffer(gpuOnly);
    device.destroyBuffer(readback);
    CHECK(device.diagnosticErrorCount() == 0);
}

TEST_CASE("clearing a render target produces the clear color") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    constexpr u32 kSize = 32;

    const TextureHandle target =
        require(device.createTexture({.width = kSize,
                                      .height = kSize,
                                      .format = Format::RGBA8Unorm,
                                      .usage = TextureUsage::RenderTarget | TextureUsage::CopySource}));

    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    commands->transition(target, ResourceState::RenderTarget);
    RenderPassDesc pass;
    pass.colorAttachmentCount = 1;
    pass.colorAttachments[0].texture = target;
    pass.colorAttachments[0].clearValue[0] = 0.25f;
    pass.colorAttachments[0].clearValue[1] = 0.5f;
    pass.colorAttachments[0].clearValue[2] = 0.75f;
    pass.colorAttachments[0].clearValue[3] = 1.0f;
    commands->beginRendering(pass);
    commands->endRendering();
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));

    const std::vector<u8> pixels = readTexture(device, target, kSize, kSize);
    for (const u32 coordinate : {0u, 15u, 31u}) {
        const Pixel p = pixelAt(pixels, kSize, coordinate, coordinate);
        CHECK(std::abs(p.r - 64) <= 1);
        CHECK(std::abs(p.g - 128) <= 1);
        CHECK(std::abs(p.b - 191) <= 1);
        CHECK(p.a == 255);
    }

    device.destroyTexture(target);
    CHECK(device.diagnosticErrorCount() == 0);
}

TEST_CASE("pixel data uploaded to a texture reads back unchanged") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    constexpr u32 kSize = 8;
    constexpr usize kBytes = static_cast<usize>(kSize) * kSize * 4;

    const BufferHandle upload = require(device.createBuffer(
        {.size = kBytes, .usage = BufferUsage::CopySource, .memory = MemoryType::Upload}));
    u8* data = static_cast<u8*>(device.mapBuffer(upload));
    REQUIRE(data != nullptr);
    for (usize i = 0; i < kBytes; ++i) {
        data[i] = static_cast<u8>(i * 7 + 3);
    }
    device.flushBuffer(upload);

    const TextureHandle texture =
        require(device.createTexture({.width = kSize,
                                      .height = kSize,
                                      .format = Format::RGBA8Unorm,
                                      .usage = TextureUsage::CopyDest | TextureUsage::CopySource}));

    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    commands->transition(upload, ResourceState::CopySource);
    commands->transition(texture, ResourceState::CopyDest);
    commands->copyBufferToTexture(upload, texture);
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));

    const std::vector<u8> pixels = readTexture(device, texture, kSize, kSize);
    REQUIRE(pixels.size() == kBytes);
    CHECK(std::memcmp(pixels.data(), data, kBytes) == 0);

    device.destroyBuffer(upload);
    device.destroyTexture(texture);
    CHECK(device.diagnosticErrorCount() == 0);
}

#if SPES_HAVE_TEST_SHADERS
TEST_CASE("a Slang-compiled triangle renders with interpolated colors") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;

    // The shader is compiled by slangc at build time (engine/rhi_vulkan/tests/shaders/triangle.slang).
    const std::string path = std::string(SPES_TEST_SHADER_DIR) + "/triangle.spv";
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    REQUIRE_MESSAGE(file.good(), "cannot open " << path);
    const std::streamsize fileSize = file.tellg();
    REQUIRE(fileSize > 0);
    std::vector<u32> code(static_cast<usize>(fileSize) / sizeof(u32));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), fileSize);

    const ShaderHandle shader =
        require(device.createShader({.code = code.data(), .codeSizeBytes = code.size() * sizeof(u32)}));

    GraphicsPipelineDesc pipelineDesc;
    pipelineDesc.vertexShader = shader;
    pipelineDesc.fragmentShader = shader;
    pipelineDesc.cullMode = CullMode::None;
    pipelineDesc.colorFormats[0] = Format::RGBA8Unorm;
    pipelineDesc.colorFormatCount = 1;
    const PipelineHandle pipeline = require(device.createGraphicsPipeline(pipelineDesc));

    constexpr u32 kSize = 64;
    const TextureHandle target =
        require(device.createTexture({.width = kSize,
                                      .height = kSize,
                                      .format = Format::RGBA8Unorm,
                                      .usage = TextureUsage::RenderTarget | TextureUsage::CopySource}));

    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    commands->transition(target, ResourceState::RenderTarget);
    RenderPassDesc pass;
    pass.colorAttachmentCount = 1;
    pass.colorAttachments[0].texture = target;  // cleared to opaque black by default
    commands->beginRendering(pass);
    commands->bindPipeline(pipeline);
    commands->draw(3, 1, 0, 0);
    commands->endRendering();
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));

    const std::vector<u8> pixels = readTexture(device, target, kSize, kSize);

    // The triangle's corners are at roughly (32,16) red, (48,48) green and (16,48) blue.
    const Pixel corner = pixelAt(pixels, kSize, 2, 2);
    CHECK((corner.r == 0 && corner.g == 0 && corner.b == 0 && corner.a == 255));
    const Pixel otherCorner = pixelAt(pixels, kSize, 61, 61);
    CHECK((otherCorner.r == 0 && otherCorner.g == 0 && otherCorner.b == 0));

    const Pixel nearRed = pixelAt(pixels, kSize, 32, 22);
    CHECK(nearRed.r > 150);
    CHECK(nearRed.g < 80);
    CHECK(nearRed.b < 80);

    const Pixel nearGreen = pixelAt(pixels, kSize, 42, 44);
    CHECK(nearGreen.g > nearGreen.r + 100);
    CHECK(nearGreen.g > nearGreen.b + 100);

    const Pixel nearBlue = pixelAt(pixels, kSize, 21, 44);
    CHECK(nearBlue.b > nearBlue.r + 100);
    CHECK(nearBlue.b > nearBlue.g + 100);

    const Pixel middle = pixelAt(pixels, kSize, 32, 36);
    CHECK(middle.r + middle.g + middle.b > 100);  // covered by the triangle, a mix of all three colors

    device.destroyTexture(target);
    device.destroyPipeline(pipeline);
    device.destroyShader(shader);
    CHECK(device.diagnosticErrorCount() == 0);
}
#endif

TEST_CASE("invalid descriptions are rejected with errors") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;

    CHECK_FALSE(device.createBuffer({.size = 0, .usage = BufferUsage::Vertex}));
    CHECK_FALSE(device.createBuffer({.size = 16, .usage = BufferUsage::None}));
    CHECK_FALSE(device.createTexture(
        {.width = 0, .height = 4, .format = Format::RGBA8Unorm, .usage = TextureUsage::Sampled}));
    CHECK_FALSE(device.createTexture(
        {.width = 4, .height = 4, .format = Format::Undefined, .usage = TextureUsage::Sampled}));
    CHECK_FALSE(device.createTexture(
        {.width = 4, .height = 4, .format = Format::D32Float, .usage = TextureUsage::RenderTarget}));

    const u32 notSpirv[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK_FALSE(device.createShader({.code = notSpirv, .codeSizeBytes = sizeof(notSpirv)}));
    CHECK_FALSE(device.createShader({.code = nullptr, .codeSizeBytes = 0}));

    const GraphicsPipelineDesc noShaders{};
    CHECK_FALSE(device.createGraphicsPipeline(noShaders));
    CHECK(device.diagnosticErrorCount() == 0);
}

TEST_CASE("stale and invalid handles are ignored safely") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;

    const BufferHandle buffer = require(
        device.createBuffer({.size = 64, .usage = BufferUsage::CopySource, .memory = MemoryType::Upload}));
    CHECK(device.mapBuffer(buffer) != nullptr);

    device.destroyBuffer(buffer);
    CHECK(device.mapBuffer(buffer) == nullptr);  // the handle is stale now
    device.destroyBuffer(buffer);                // destroying twice is harmless
    device.destroyBuffer(BufferHandle{});
    device.destroyTexture(TextureHandle{});
    device.destroyPipeline(PipelineHandle{});
    device.flushBuffer(buffer);
    CHECK(device.diagnosticErrorCount() == 0);
}

TEST_CASE("recording mistakes are caught instead of reaching the GPU") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;

    const TextureHandle target = require(device.createTexture(
        {.width = 8, .height = 8, .format = Format::RGBA8Unorm, .usage = TextureUsage::RenderTarget}));
    std::unique_ptr<CommandList> commands = require(device.createCommandList());

    SUBCASE("beginning a pass with a texture that is not in the RenderTarget state") {
        commands->begin();
        RenderPassDesc pass;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments[0].texture = target;
        commands->beginRendering(pass);
        const Result<void> ended = commands->end();
        CHECK_FALSE(ended);
        CHECK_FALSE(device.submit(*commands));
    }

    SUBCASE("a state the texture's usage does not allow") {
        commands->begin();
        commands->transition(target, ResourceState::ShaderRead);  // no Sampled usage
        CHECK_FALSE(commands->end());
    }

    SUBCASE("drawing outside a render pass") {
        commands->begin();
        commands->draw(3, 1, 0, 0);
        CHECK_FALSE(commands->end());
    }

    SUBCASE("submitting a list that was never ended") {
        commands->begin();
        CHECK_FALSE(device.submit(*commands));
        REQUIRE(commands->end());
    }

    device.destroyTexture(target);
    CHECK(device.diagnosticErrorCount() == 0);
}

TEST_CASE("swapchain functions reject bad input without crashing") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    CHECK(device.framesInFlight() == 2);

    // Zero size, and a window with no native handle.
    CHECK_FALSE(device.createSwapchain({}));
    SwapchainDesc desc;
    desc.width = 64;
    desc.height = 64;
    CHECK_FALSE(device.createSwapchain(desc));
    // A window kind whose required handles are missing.
    desc.window.kind = NativeWindowKind::X11;
    CHECK_FALSE(device.createSwapchain(desc));
    desc.window.kind = NativeWindowKind::Wayland;
    CHECK_FALSE(device.createSwapchain(desc));

    const SwapchainHandle none;
    const SwapchainInfo info = device.swapchainInfo(none);
    CHECK(info.format == Format::Undefined);
    CHECK(info.imageCount == 0);
    CHECK_FALSE(device.resizeSwapchain(none, 64, 64));
    CHECK_FALSE(device.beginFrame(none));
    device.destroySwapchain(none);  // harmless

    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    CHECK_FALSE(device.endFrame(none, *commands));  // no frame is open
    REQUIRE(commands->end());

    CHECK(device.diagnosticErrorCount() == 0);
}
