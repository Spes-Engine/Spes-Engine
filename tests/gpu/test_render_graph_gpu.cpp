#include <doctest.h>

#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "gpu_test_support.h"
#include "spes/render/render_graph.h"

#ifndef SPES_HAVE_TEST_SHADERS
#define SPES_HAVE_TEST_SHADERS 0
#endif

using namespace spes;
using namespace spes::gpu_test;
using namespace spes::rhi;
using namespace spes::render;

namespace {

constexpr u32 kSize = 64;

TextureDesc colorTargetDesc(u32 width = kSize, u32 height = kSize) {
    return TextureDesc{.width = width,
                       .height = height,
                       .format = Format::RGBA8Unorm,
                       .usage = TextureUsage::RenderTarget | TextureUsage::CopySource};
}

// Records the graph into a fresh command list, submits it, and waits.
void runGraph(Device& device, RenderGraph& graph) {
    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    REQUIRE(graph.execute(*commands));
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));
}

std::vector<u8> readBytes(Device& device, BufferHandle buffer, usize sizeBytes) {
    device.invalidateBuffer(buffer);
    const u8* mapped = static_cast<const u8*>(device.mapBuffer(buffer));
    REQUIRE(mapped != nullptr);
    return std::vector<u8>(mapped, mapped + sizeBytes);
}

void clearPass(PassContext& context, GraphTexture target, f32 r, f32 g, f32 b) {
    RenderPassDesc pass;
    pass.colorAttachmentCount = 1;
    pass.colorAttachments[0].texture = context.texture(target);
    pass.colorAttachments[0].clearValue[0] = r;
    pass.colorAttachments[0].clearValue[1] = g;
    pass.colorAttachments[0].clearValue[2] = b;
    context.commands.beginRendering(pass);
    context.commands.endRendering();
}

}  // namespace

TEST_CASE("a transient written by one pass is read by the next, and unused passes never run") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    constexpr usize kBytes = static_cast<usize>(kSize) * kSize * 4;

    const BufferHandle readback = require(device.createBuffer(
        {.size = kBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    RenderGraph graph(device);
    graph.beginFrame();
    const GraphTexture color = graph.createTexture("color", colorTargetDesc());
    const GraphTexture unused = graph.createTexture("unused", colorTargetDesc());
    const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);

    int clearRuns = 0;
    int copyRuns = 0;
    int unusedRuns = 0;
    graph.addPass(
        "clear", [&](PassBuilder& pass) { pass.write(color); },
        [&](PassContext& context) {
            ++clearRuns;
            clearPass(context, color, 0.25f, 0.5f, 0.75f);
        });
    graph.addPass(
        "wasted", [&](PassBuilder& pass) { pass.write(unused); },
        [&](PassContext& context) {
            ++unusedRuns;
            clearPass(context, unused, 1.0f, 1.0f, 1.0f);
        });
    graph.addPass(
        "copy-out",
        [&](PassBuilder& pass) {
            pass.read(color, ResourceState::CopySource);
            pass.write(out, ResourceState::CopyDest);
        },
        [&](PassContext& context) {
            ++copyRuns;
            context.commands.copyTextureToBuffer(context.texture(color), context.buffer(out));
        });

    REQUIRE(graph.compile());
    runGraph(device, graph);

    CHECK(clearRuns == 1);
    CHECK(copyRuns == 1);
    CHECK(unusedRuns == 0);              // culled: nothing reads what it writes
    CHECK(graph.poolEntryCount() == 1);  // and its transient texture was never created

    const std::vector<u8> pixels = readBytes(device, readback, kBytes);
    for (const u32 coordinate : {0u, 31u, 63u}) {
        const Pixel p = pixelAt(pixels, kSize, coordinate, coordinate);
        CHECK(std::abs(p.r - 64) <= 1);
        CHECK(std::abs(p.g - 128) <= 1);
        CHECK(std::abs(p.b - 191) <= 1);
        CHECK(p.a == 255);
    }

    device.destroyBuffer(readback);
    CHECK(device.diagnosticErrorCount() == 0);
}

#if SPES_HAVE_TEST_SHADERS
TEST_CASE("a graph pass draws a Slang-compiled triangle into a transient target") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    constexpr usize kBytes = static_cast<usize>(kSize) * kSize * 4;

    const std::string path = std::string(SPES_GPU_TEST_SHADER_DIR) + "/triangle.spv";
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

    const BufferHandle readback = require(device.createBuffer(
        {.size = kBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    RenderGraph graph(device);
    graph.beginFrame();
    const GraphTexture color = graph.createTexture("color", colorTargetDesc());
    const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);
    graph.addPass(
        "triangle", [&](PassBuilder& pass) { pass.write(color); },
        [&](PassContext& context) {
            RenderPassDesc pass;
            pass.colorAttachmentCount = 1;
            pass.colorAttachments[0].texture = context.texture(color);  // cleared to opaque black
            context.commands.beginRendering(pass);
            context.commands.bindPipeline(pipeline);
            context.commands.draw(3, 1, 0, 0);
            context.commands.endRendering();
        });
    graph.addPass(
        "copy-out",
        [&](PassBuilder& pass) {
            pass.read(color, ResourceState::CopySource);
            pass.write(out, ResourceState::CopyDest);
        },
        [&](PassContext& context) {
            context.commands.copyTextureToBuffer(context.texture(color), context.buffer(out));
        });
    REQUIRE(graph.compile());
    runGraph(device, graph);

    const std::vector<u8> pixels = readBytes(device, readback, kBytes);
    const Pixel corner = pixelAt(pixels, kSize, 2, 2);
    CHECK((corner.r == 0 && corner.g == 0 && corner.b == 0 && corner.a == 255));
    const Pixel nearRed = pixelAt(pixels, kSize, 32, 22);
    CHECK(nearRed.r > 150);
    CHECK(nearRed.g < 80);
    CHECK(nearRed.b < 80);
    const Pixel nearGreen = pixelAt(pixels, kSize, 42, 44);
    CHECK(nearGreen.g > nearGreen.r + 100);
    const Pixel nearBlue = pixelAt(pixels, kSize, 21, 44);
    CHECK(nearBlue.b > nearBlue.r + 100);

    device.destroyBuffer(readback);
    device.destroyPipeline(pipeline);
    device.destroyShader(shader);
    CHECK(device.diagnosticErrorCount() == 0);
}
#endif

TEST_CASE("pooled transients are reused across frames and released after three unused frames") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    constexpr usize kBytes = static_cast<usize>(kSize) * kSize * 4;
    const BufferHandle readback = require(device.createBuffer(
        {.size = kBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    RenderGraph graph(device);
    TextureHandle firstFrameTexture;

    const auto renderFrame = [&](u32 width, u32 height, TextureHandle& seen) {
        graph.beginFrame();
        const GraphTexture color = graph.createTexture("color", colorTargetDesc(width, height));
        const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);
        graph.addPass(
            "clear", [&](PassBuilder& pass) { pass.write(color); },
            [&](PassContext& context) {
                seen = context.texture(color);
                clearPass(context, color, 0.0f, 0.0f, 0.0f);
            });
        graph.addPass(
            "copy-out",
            [&](PassBuilder& pass) {
                pass.read(color, ResourceState::CopySource);
                pass.write(out, ResourceState::CopyDest);
            },
            [&](PassContext& context) {
                // Copies width*height texels; the readback buffer is large enough for every size used here.
                context.commands.copyTextureToBuffer(context.texture(color), context.buffer(out));
            });
        REQUIRE(graph.compile());
        runGraph(device, graph);
    };
    const auto idleFrame = [&] {
        graph.beginFrame();
        REQUIRE(graph.compile());
        runGraph(device, graph);
    };

    TextureHandle secondFrameTexture;
    renderFrame(kSize, kSize, firstFrameTexture);
    renderFrame(kSize, kSize, secondFrameTexture);
    CHECK(firstFrameTexture.isValid());
    CHECK(firstFrameTexture == secondFrameTexture);  // the same pooled texture, not a new one
    CHECK(graph.poolEntryCount() == 1);

    // A window resize: a different size is requested; the old one ages out.
    TextureHandle resizedTexture;
    renderFrame(kSize, kSize, resizedTexture);  // keep the 64x64 entry "recent" once more
    for (int i = 0; i < 4; ++i) {
        TextureHandle texture;
        renderFrame(48, 48, texture);
        CHECK(texture != firstFrameTexture);
    }
    CHECK(graph.poolEntryCount() == 1);  // only the 48x48 texture is left

    for (int i = 0; i < 4; ++i) {
        idleFrame();
    }
    CHECK(graph.poolEntryCount() == 0);

    device.waitIdle();
    device.destroyBuffer(readback);
    CHECK(device.diagnosticErrorCount() == 0);
}
