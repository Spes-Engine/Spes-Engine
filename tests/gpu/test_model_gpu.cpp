#include <doctest.h>

#include <cmath>
#include <cstring>
#include <fstream>
#include <memory_resource>
#include <string>
#include <vector>

#include "gpu_test_support.h"
#include "spes/assets/asset_database.h"
#include "spes/platform/filesystem.h"
#include "spes/platform/timing.h"
#include "spes/render/camera.h"
#include "spes/render/model_loader.h"
#include "spes/render/render_graph.h"
#include "spes/render/vertex.h"

#ifndef SPES_HAVE_TEST_SHADERS
#define SPES_HAVE_TEST_SHADERS 0
#endif
#ifndef SPES_TEST_DATA_DIR
#define SPES_TEST_DATA_DIR "tests/data"
#endif

using namespace spes;
using namespace spes::assets;
using namespace spes::gpu_test;
using namespace spes::rhi;
using namespace spes::render;

namespace {

constexpr u32 kSize = 64;

struct TempDir {
    TempDir() {
        for (int i = 0; i < 1000; ++i) {
            path = std::string("build/tmp_gpu_model_") + std::to_string(nowMonotonicNanoseconds()) + "_" +
                   std::to_string(i);
            if (!pathExists(path)) {
                (void)createDirectories(path);
                return;
            }
        }
        path = "build/tmp_gpu_model_fallback";
        (void)createDirectories(path);
    }
    std::string file(const char* name) const { return path + "/" + name; }
    std::string path;
};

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

}  // namespace

#if SPES_HAVE_TEST_SHADERS
TEST_CASE("imported gltf model renders a textured pixel") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;

    TempDir temp;
    const std::string fixture = std::string(SPES_TEST_DATA_DIR) + "/test_quad.gltf";
    std::pmr::unsynchronized_pool_resource pool;
    AssetDatabase db(temp.file("db"), &pool);
    auto imported = db.importGltf(fixture);
    REQUIRE(imported);
    CHECK_FALSE(imported.value().cacheHit);
    CHECK(imported.value().meshes == 1);
    CHECK(imported.value().textures == 1);
    CHECK(imported.value().materials == 1);
    CHECK(imported.value().models == 1);

    LoadedModel loaded = require(loadModelFromDatabase(device, db, imported.value().modelId, pool));
    REQUIRE(loaded.instances.size() == 1);
    CHECK(loaded.instances[0].mesh.indexCount == 6);
    CHECK(loaded.instances[0].textureIndex != kInvalidBindlessIndex);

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

    constexpr usize kBytes = static_cast<usize>(kSize) * kSize * 4;
    const BufferHandle readback = require(device.createBuffer(
        {.size = kBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    Camera camera;
    const MeshPushConstants constants = makeMeshPushConstants(
        camera.viewProjectionMatrix(1.0f) * loaded.instances[0].world, loaded.instances[0].world,
        loaded.instances[0].textureIndex, device.bindlessIndex(loaded.sampler));

    RenderGraph graph(device);
    graph.beginFrame();
    const GraphTexture color =
        graph.createTexture("color", {.width = kSize,
                                      .height = kSize,
                                      .format = Format::RGBA8Unorm,
                                      .usage = TextureUsage::RenderTarget | TextureUsage::CopySource});
    const GraphTexture depth = graph.createTexture(
        "depth",
        {.width = kSize, .height = kSize, .format = Format::D32Float, .usage = TextureUsage::DepthStencil});
    const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);
    graph.addPass(
        "model",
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
            context.commands.setPushConstants(&constants, sizeof(constants));
            context.commands.bindVertexBuffer(0, loaded.instances[0].mesh.vertexBuffer, 0);
            context.commands.bindIndexBuffer(loaded.instances[0].mesh.indexBuffer, IndexType::Uint32, 0);
            context.commands.drawIndexed(loaded.instances[0].mesh.indexCount, 1, 0, 0, 0);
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
    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    REQUIRE(graph.execute(*commands));
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));

    device.invalidateBuffer(readback);
    const u8* mapped = static_cast<const u8*>(device.mapBuffer(readback));
    REQUIRE(mapped != nullptr);
    const std::vector<u8> pixels(mapped, mapped + kBytes);

    const Pixel background = pixelAt(pixels, kSize, 2, 2);
    CHECK(std::abs(background.r - 13) <= 1);
    CHECK(std::abs(background.g - 26) <= 1);
    CHECK(std::abs(background.b - 38) <= 1);
    CHECK(background.a == 255);
    // The central 2x2 texels of the fixture PNG are green; front-face lighting factor is ~0.571,
    // so the center of the quad is lit green (about 145), not white or the clear color.
    const Pixel center = pixelAt(pixels, kSize, 32, 32);
    CHECK(center.g > 120);
    CHECK(center.r < 20);
    CHECK(center.b < 20);

    device.waitIdle();
    device.destroyBuffer(readback);
    device.destroyPipeline(pipeline);
    device.destroyShader(shader);
    destroyLoadedModel(device, loaded);
    CHECK(device.diagnosticErrorCount() == 0);
}
#endif
