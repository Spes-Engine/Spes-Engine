#include <doctest.h>

#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "gpu_test_support.h"
#include "spes/core/memory_resource.h"
#include "spes/render/camera.h"
#include "spes/render/checkerboard.h"
#include "spes/render/mesh.h"
#include "spes/render/render_graph.h"
#include "spes/render/upload.h"
#include "spes/render/vertex.h"

#ifndef SPES_HAVE_TEST_SHADERS
#define SPES_HAVE_TEST_SHADERS 0
#endif

using namespace spes;
using namespace spes::gpu_test;
using namespace spes::rhi;
using namespace spes::render;

namespace {

constexpr u32 kSize = 64;

std::vector<u32> loadSpirv(const std::string& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    REQUIRE_MESSAGE(file.good(), "cannot open " << path);
    const std::streamsize size = file.tellg();
    REQUIRE(size > 0);
    REQUIRE(size % 4 == 0);
    std::vector<u32> code(static_cast<usize>(size) / sizeof(u32));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), size);
    return code;
}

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

TextureDesc targetDesc(u32 size = kSize) {
    return TextureDesc{.width = size,
                       .height = size,
                       .format = Format::RGBA8Unorm,
                       .usage = TextureUsage::RenderTarget | TextureUsage::CopySource};
}

TextureDesc depthDesc(u32 size = kSize) {
    return TextureDesc{
        .width = size, .height = size, .format = Format::D32Float, .usage = TextureUsage::DepthStencil};
}

struct MipPushConstants {
    u32 textureIndex;
    u32 samplerIndex;
    f32 lod;
    f32 uvScale;
};

Mat4 rotateX90() {
    return Mat4(Vec4(1.0f, 0.0f, 0.0f, 0.0f), Vec4(0.0f, 0.0f, 1.0f, 0.0f), Vec4(0.0f, -1.0f, 0.0f, 0.0f),
                Vec4(0.0f, 0.0f, 0.0f, 1.0f));
}

}  // namespace

#if SPES_HAVE_TEST_SHADERS
TEST_CASE("textured cube with reverse-Z depth and overlapping quads render through the graph") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    constexpr usize kBytes = static_cast<usize>(kSize) * kSize * 4;
    AllocatorResource resource(defaultAllocator());

    const std::vector<u32> code = loadSpirv(std::string(SPES_GPU_TEST_SHADER_DIR) + "/mesh.spv");
    const ShaderHandle shader =
        require(device.createShader({.code = code.data(), .codeSizeBytes = code.size() * sizeof(u32)}));
    GraphicsPipelineDesc pipelineDesc;
    pipelineDesc.vertexShader = shader;
    pipelineDesc.fragmentShader = shader;
    pipelineDesc.colorFormats[0] = Format::RGBA8Unorm;
    pipelineDesc.colorFormatCount = 1;
    pipelineDesc.depthFormat = Format::D32Float;
    pipelineDesc.depthTest = true;
    pipelineDesc.depthWrite = true;
    pipelineDesc.depthCompare = CompareOp::GreaterEqual;
    pipelineDesc.pushConstantBytes = sizeof(MeshPushConstants);
    setupVertexLayout(pipelineDesc, /*includeTangent=*/false);  // samples/cube mesh.slang has no TANGENT0
    const PipelineHandle pipeline = require(device.createGraphicsPipeline(pipelineDesc));

    const std::pmr::vector<u8> checkerPixels = createCheckerboardPixels(64, 8, resource);
    const TextureHandle checker = require(uploadTexture(
        device, checkerPixels.data(), checkerPixels.size(),
        {.width = 64, .height = 64, .format = Format::RGBA8Unorm, .usage = TextureUsage::Sampled}));
    const u8 redPixels[4 * 4 * 4] = {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
                                     255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
                                     255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
                                     255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255};
    const TextureHandle red = require(uploadTexture(
        device, redPixels, sizeof(redPixels),
        {.width = 4, .height = 4, .format = Format::RGBA8Unorm, .usage = TextureUsage::Sampled}));
    const SamplerHandle sampler =
        require(device.createSampler({.minFilter = Filter::Linear, .magFilter = Filter::Linear}));
    REQUIRE(device.bindlessIndex(checker) != kInvalidBindlessIndex);
    REQUIRE(device.bindlessIndex(red) != kInvalidBindlessIndex);
    REQUIRE(device.bindlessIndex(sampler) != kInvalidBindlessIndex);

    Mesh cube = require(uploadMesh(device, createCubeMeshData(resource), "test-cube"));
    Mesh plane = require(uploadMesh(device, createPlaneMeshData(1.0f, resource), "test-quad"));
    const BufferHandle readback = require(device.createBuffer(
        {.size = kBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    Camera camera;
    camera.position = Vec3(0.0f, 0.0f, 3.0f);
    const Mat4 viewProj = camera.viewProjectionMatrix(1.0f);
    RenderGraph graph(device);

    // 1) Cube: background is the clear color, front face is the lit light checker square.
    graph.beginFrame();
    const GraphTexture color = graph.createTexture("color", targetDesc());
    const GraphTexture depth = graph.createTexture("depth", depthDesc());
    const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);
    const MeshPushConstants cubeConstants =
        makeMeshPushConstants(viewProj, Mat4(), device.bindlessIndex(checker), device.bindlessIndex(sampler));
    graph.addPass(
        "cube",
        [&](PassBuilder& pass) {
            pass.write(color);
            pass.write(depth, ResourceState::DepthWrite);
        },
        [&](PassContext& context) {
            RenderPassDesc pass;
            pass.colorAttachmentCount = 1;
            pass.colorAttachments[0].texture = context.texture(color);
            pass.colorAttachments[0].clearValue[0] = 0.05f;
            pass.colorAttachments[0].clearValue[1] = 0.10f;
            pass.colorAttachments[0].clearValue[2] = 0.15f;
            pass.depthAttachment.texture = context.texture(depth);
            pass.depthAttachment.clearDepth = 0.0f;
            context.commands.beginRendering(pass);
            context.commands.bindPipeline(pipeline);
            context.commands.setPushConstants(&cubeConstants, sizeof(cubeConstants));
            context.commands.bindVertexBuffer(0, cube.vertexBuffer, 0);
            context.commands.bindIndexBuffer(cube.indexBuffer, IndexType::Uint32, 0);
            context.commands.drawIndexed(cube.indexCount, 1, 0, 0, 0);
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

    const std::vector<u8> cubePixels = readBytes(device, readback, kBytes);
    const Pixel background = pixelAt(cubePixels, kSize, 2, 2);
    CHECK(std::abs(background.r - 13) <= 1);
    CHECK(std::abs(background.g - 26) <= 1);
    CHECK(std::abs(background.b - 38) <= 1);
    CHECK(background.a == 255);
    // Front face shows the lit checkerboard: albedo (230 or 60) times the directional light factor
    // (0.2 + 0.8 * dot((0,0,1), normalize(0.4,0.8,0.5))) = 0.571, i.e. about 131 or 35.
    int lightCells = 0;
    int darkCells = 0;
    for (u32 y = 26; y <= 38; y += 2) {
        for (u32 x = 26; x <= 38; x += 2) {
            const Pixel p = pixelAt(cubePixels, kSize, x, y);
            if (std::abs(p.r - 131) <= 8) {
                ++lightCells;
            } else if (std::abs(p.r - 35) <= 8) {
                ++darkCells;
            }
            CHECK(p.r == p.g);
            CHECK(p.g == p.b);
        }
    }
    CHECK(lightCells > 0);
    CHECK(darkCells > 0);

    // 2) Two overlapping quads drawn in both orders: the nearer (red) one must always win.
    for (int order = 0; order < 2; ++order) {
        graph.beginFrame();
        const GraphTexture quadColor = graph.createTexture("quad-color", targetDesc());
        const GraphTexture quadDepth = graph.createTexture("quad-depth", depthDesc());
        const GraphBuffer quadOut = graph.importBuffer("readback", readback, ResourceState::CopyDest);
        // Near quad at z = +0.5 uses red, far quad at z = -0.5 uses the checker.
        const MeshPushConstants nearConstants =
            makeMeshPushConstants(viewProj * translation(Vec3(0.0f, 0.0f, 0.5f)) * rotateX90(), rotateX90(),
                                  device.bindlessIndex(red), device.bindlessIndex(sampler));
        const MeshPushConstants farConstants =
            makeMeshPushConstants(viewProj * translation(Vec3(0.0f, 0.0f, -0.5f)) * rotateX90(), rotateX90(),
                                  device.bindlessIndex(checker), device.bindlessIndex(sampler));
        graph.addPass(
            "quads",
            [&](PassBuilder& pass) {
                pass.write(quadColor);
                pass.write(quadDepth, ResourceState::DepthWrite);
            },
            [&](PassContext& context) {
                RenderPassDesc pass;
                pass.colorAttachmentCount = 1;
                pass.colorAttachments[0].texture = context.texture(quadColor);
                pass.colorAttachments[0].clearValue[0] = 0.0f;
                pass.colorAttachments[0].clearValue[1] = 0.0f;
                pass.colorAttachments[0].clearValue[2] = 0.0f;
                pass.depthAttachment.texture = context.texture(quadDepth);
                pass.depthAttachment.clearDepth = 0.0f;
                context.commands.beginRendering(pass);
                context.commands.bindPipeline(pipeline);
                context.commands.bindVertexBuffer(0, plane.vertexBuffer, 0);
                context.commands.bindIndexBuffer(plane.indexBuffer, IndexType::Uint32, 0);
                const MeshPushConstants& first = order == 0 ? nearConstants : farConstants;
                const MeshPushConstants& second = order == 0 ? farConstants : nearConstants;
                context.commands.setPushConstants(&first, sizeof(first));
                context.commands.drawIndexed(plane.indexCount, 1, 0, 0, 0);
                context.commands.setPushConstants(&second, sizeof(second));
                context.commands.drawIndexed(plane.indexCount, 1, 0, 0, 0);
                context.commands.endRendering();
            });
        graph.addPass(
            "copy-out",
            [&](PassBuilder& pass) {
                pass.read(quadColor, ResourceState::CopySource);
                pass.write(quadOut, ResourceState::CopyDest);
            },
            [&](PassContext& context) {
                context.commands.copyTextureToBuffer(context.texture(quadColor), context.buffer(quadOut));
            });
        REQUIRE(graph.compile());
        runGraph(device, graph);

        const std::vector<u8> quadPixels = readBytes(device, readback, kBytes);
        const Pixel center = pixelAt(quadPixels, kSize, 32, 32);
        CHECK(center.r > 130);
        CHECK(center.g < 20);
        CHECK(center.b < 20);
    }

    device.waitIdle();
    device.destroyBuffer(readback);
    destroyMesh(device, plane);
    destroyMesh(device, cube);
    device.destroySampler(sampler);
    device.destroyTexture(red);
    device.destroyTexture(checker);
    device.destroyPipeline(pipeline);
    device.destroyShader(shader);
    CHECK(device.diagnosticErrorCount() == 0);
}

TEST_CASE("mip chain generated from a checkerboard approaches its average color") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    constexpr usize kBytes = static_cast<usize>(kSize) * kSize * 4;
    AllocatorResource resource(defaultAllocator());

    const std::vector<u32> code = loadSpirv(std::string(SPES_GPU_TEST_SHADER_DIR) + "/mip.spv");
    const ShaderHandle shader =
        require(device.createShader({.code = code.data(), .codeSizeBytes = code.size() * sizeof(u32)}));
    GraphicsPipelineDesc pipelineDesc;
    pipelineDesc.vertexShader = shader;
    pipelineDesc.fragmentShader = shader;
    pipelineDesc.cullMode = CullMode::None;
    pipelineDesc.colorFormats[0] = Format::RGBA8Unorm;
    pipelineDesc.colorFormatCount = 1;
    pipelineDesc.pushConstantBytes = sizeof(MipPushConstants);
    const PipelineHandle pipeline = require(device.createGraphicsPipeline(pipelineDesc));

    const std::pmr::vector<u8> checkerPixels = createCheckerboardPixels(256, 8, resource);
    const TextureHandle checker = require(uploadTexture(device, checkerPixels.data(), checkerPixels.size(),
                                                        {.width = 256,
                                                         .height = 256,
                                                         .mipLevels = fullMipLevels(256, 256),
                                                         .format = Format::RGBA8Unorm,
                                                         .usage = TextureUsage::Sampled},
                                                        true));
    const SamplerHandle sampler =
        require(device.createSampler({.minFilter = Filter::Linear, .magFilter = Filter::Nearest}));
    const BufferHandle readback = require(device.createBuffer(
        {.size = kBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    RenderGraph graph(device);
    const auto sampleLod = [&](f32 lod) -> Pixel {
        graph.beginFrame();
        const GraphTexture color = graph.createTexture("color", targetDesc());
        const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);
        const MipPushConstants constants{device.bindlessIndex(checker), device.bindlessIndex(sampler), lod,
                                         1.0f};
        graph.addPass(
            "mip", [&](PassBuilder& pass) { pass.write(color); },
            [&](PassContext& context) {
                RenderPassDesc pass;
                pass.colorAttachmentCount = 1;
                pass.colorAttachments[0].texture = context.texture(color);
                context.commands.beginRendering(pass);
                context.commands.bindPipeline(pipeline);
                context.commands.setPushConstants(&constants, sizeof(constants));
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
        return pixelAt(readBytes(device, readback, kBytes), kSize, 32, 32);
    };

    const Pixel mip0 = sampleLod(0.0f);
    CHECK(std::abs(mip0.r - 230) <= 2);  // center of the checkerboard's light cell
    const Pixel fineMip = sampleLod(7.0f);
    CHECK(std::abs(fineMip.r - 145) <= 6);  // (230 + 60) / 2
    CHECK(std::abs(fineMip.g - 145) <= 6);
    CHECK(std::abs(fineMip.b - 145) <= 6);

    device.waitIdle();
    device.destroyBuffer(readback);
    device.destroySampler(sampler);
    device.destroyTexture(checker);
    device.destroyPipeline(pipeline);
    device.destroyShader(shader);
    CHECK(device.diagnosticErrorCount() == 0);
}
#endif
