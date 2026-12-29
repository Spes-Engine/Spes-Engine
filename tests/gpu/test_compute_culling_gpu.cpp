#include <doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "gpu_test_support.h"
#include "spes/core/memory_resource.h"
#include "spes/render/camera.h"
#include "spes/render/frustum_culling.h"
#include "spes/render/gpu_instances.h"
#include "spes/render/ibl.h"
#include "spes/render/mesh.h"
#include "spes/render/pbr_renderer.h"
#include "spes/render/pbr_types.h"
#include "spes/render/render_graph.h"
#include "spes/render/upload.h"

#ifndef SPES_HAVE_TEST_SHADERS
#define SPES_HAVE_TEST_SHADERS 0
#endif
#ifndef SPES_HAVE_RENDER_SHADERS
#define SPES_HAVE_RENDER_SHADERS 0
#endif

using namespace spes;
using namespace spes::gpu_test;
using namespace spes::rhi;
using namespace spes::render;

namespace {

constexpr u32 kSize = 64;
constexpr u32 kThreads = 64;
constexpr u32 kGridInstances = 128;
constexpr u32 kTangentIndex = kGridInstances;
constexpr u32 kBehindIndex = kGridInstances + 1u;
constexpr u32 kTotalInstances = kGridInstances + 2u;

u16 halfAt(const std::vector<u8>& bytes, usize i) {
    return static_cast<u16>(static_cast<u16>(bytes[i]) | (static_cast<u16>(bytes[i + 1u]) << 8u));
}

std::vector<f32> readHdr(Device& device, BufferHandle readback, usize bytes) {
    device.invalidateBuffer(readback);
    const u8* mapped = static_cast<const u8*>(device.mapBuffer(readback));
    REQUIRE(mapped != nullptr);
    const std::vector<u8> data(mapped, mapped + bytes);
    std::vector<f32> pixels(static_cast<usize>(kSize) * kSize * 3u);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            const usize i = (static_cast<usize>(y) * kSize + x) * 8u;
            const usize o = (static_cast<usize>(y) * kSize + x) * 3u;
            pixels[o] = halfToFloat(halfAt(data, i));
            pixels[o + 1u] = halfToFloat(halfAt(data, i + 2u));
            pixels[o + 2u] = halfToFloat(halfAt(data, i + 4u));
        }
    }
    return pixels;
}

std::vector<u32> loadSpirvCode(const std::string& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    REQUIRE_MESSAGE(file.good(), "cannot open " << path);
    const std::streamsize fileSize = file.tellg();
    REQUIRE(fileSize > 0);
    std::vector<u32> code(static_cast<usize>(fileSize) / sizeof(u32));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), fileSize);
    return code;
}

ShaderHandle loadSpirv(Device& device, const std::string& path) {
    const std::vector<u32> code = loadSpirvCode(path);
    return require(device.createShader({.code = code.data(), .codeSizeBytes = code.size() * sizeof(u32)}));
}

void runGraph(Device& device, RenderGraph& graph) {
    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    REQUIRE(graph.execute(*commands));
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));
}

enum class TestCullMode : u8 { Cpu, GpuCount, GpuFallback };

#if SPES_HAVE_RENDER_SHADERS

std::vector<f32> renderCullScene(Device& device, std::pmr::memory_resource& resource, TestCullMode mode) {
    device.waitIdle();
    const SamplerHandle sampler =
        require(device.createSampler({.addressU = AddressMode::Repeat, .addressV = AddressMode::Repeat}));
    const u32 samplerIndex = device.bindlessIndex(sampler);
    REQUIRE(samplerIndex != kInvalidBindlessIndex);
    IblEnvironment env = require(buildIblEnvironment(
        device, {.kind = IblSource::Kind::UniformWhite, .intensity = 1.0f}, {}, defaultAllocator()));

    MaterialData material{};
    material.baseColorFactor = Vec4(0.9f, 0.9f, 0.9f, 1.0f);
    material.emissiveFactorStrength = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    material.params = Vec4(0.0f, 0.5f, 1.0f, static_cast<f32>(samplerIndex));
    std::array<MaterialData, 1> materials{material};

    PbrRendererOptions options{};
    options.gpuCulling = mode != TestCullMode::Cpu;
    options.forceFallbackIndirect = mode == TestCullMode::GpuFallback;
    auto renderer = require(PbrRenderer::create(device, {.hdrFormat = Format::RGBA16Float,
                                                         .depthFormat = Format::D32Float,
                                                         .backbufferFormat = Format::RGBA8Unorm,
                                                         .materials = materials,
                                                         .samplerIndex = samplerIndex,
                                                         .skySamplerIndex = samplerIndex,
                                                         .options = options}));

    const TextureHandle shadowArray =
        require(device.createTexture({.width = 256,
                                      .height = 256,
                                      .arrayLayers = kShadowCascadeCount,
                                      .format = Format::D32Float,
                                      .usage = TextureUsage::DepthStencil | TextureUsage::Sampled}));
    const u32 shadowArrayIndex = device.bindlessIndex(shadowArray);
    REQUIRE(shadowArrayIndex != kInvalidBindlessIndex);

    Camera camera;
    camera.position = Vec3(0.0f, 0.0f, 6.0f);
    camera.verticalFov = 1.2f;
    const Mat4 viewProj = camera.viewProjectionMatrix(1.0f);
    const FrustumPlanes frustum = FrustumCulling::extractPlanes(viewProj);
    ShadowSettings shadows;
    shadows.mapSize = 256;
    const FrameConstants frame = makeFrameConstants(
        viewProj, camera.position, normalize(Vec3(0.3f, 1.0f, 0.2f)), Vec3(1.0f, 1.0f, 1.0f), 4.0f, env,
        samplerIndex, samplerIndex, 0.0f, 0.0f, TonemapOperator::ACES, shadows, camera.nearPlane,
        shadowArrayIndex, samplerIndex, false, false);
    renderer->beginFrame(frame);

    const MeshData cubeData = createCubeMeshData(resource);
    const MeshData sphereData = createSphereMeshData(0.5f, 10, 6, resource);
    const std::array<MeshData, 2> meshDatas{cubeData, sphereData};
    std::array<Mesh, 2> meshes{};
    for (u32 i = 0; i < 2; ++i) {
        meshes[i] = require(uploadMesh(device, meshDatas[i], "cull_test_mesh"));
    }

    std::vector<f32> pixels;
    {
        GpuInstances instances(device, resource, {.readback = true});
        REQUIRE(instances.setMeshes(meshDatas));
        std::vector<GpuInstance> gpuItems;
        std::vector<Mat4> models;
        gpuItems.reserve(kTotalInstances);
        models.reserve(kTotalInstances);
        for (u32 i = 0; i < kGridInstances; ++i) {
            const u32 col = i % 16u;
            const u32 row = i / 16u;
            const Vec3 position((static_cast<f32>(col) - 7.5f) * 0.9f, (static_cast<f32>(row) - 3.5f) * 1.1f,
                                (static_cast<f32>((i * 7u) % 11u) - 3.0f) * 1.2f);
            const u32 meshIndex = i % 2u;
            const Mat4 model = translation(position);
            models.push_back(model);
            gpuItems.push_back(makeGpuInstance(model, meshIndex, 0u, 0u, Vec3(0.0f, 0.0f, 0.0f),
                                               meshIndex == 0u ? 0.87f : 0.5f));
        }
        // Sphere straddling the right frustum plane by a small epsilon (kept conservatively) and a
        // sphere fully behind the camera (dropped). Placed at origin then offset by boundingSphere.
        const Vec4& right = frustum.planes[1];
        const f32 radius = 0.2f;
        // Solve dot(right.xyz, center) + right.w + radius == 0.002 (> 0, so kept on GPU and CPU).
        const f32 zPlane = -2.0f;
        const f32 xPlane = (-radius + 0.002f - right.w - right.z * zPlane) / right.x;
        const Vec3 tangentCenter(xPlane, 0.0f, zPlane);
        const Mat4 tangentModel = translation(tangentCenter);
        models.push_back(tangentModel);
        gpuItems.push_back(makeGpuInstance(tangentModel, 1u, 0u, 0u, Vec3(0.0f, 0.0f, 0.0f), radius));

        const Mat4 behindModel = translation(Vec3(0.0f, 0.0f, camera.position.z + 5.0f));
        models.push_back(behindModel);
        gpuItems.push_back(makeGpuInstance(behindModel, 0u, 0u, 0u, Vec3(0.0f, 0.0f, 0.0f), 0.2f));

        REQUIRE(instances.upload(gpuItems));
        REQUIRE(instances.instanceCount() == kTotalInstances);

        const std::pmr::vector<u32> visible =
            FrustumCulling::cullInstancesReference(instances.instances(), frustum, resource);
        CHECK(visible.size() > 0u);
        CHECK(visible.size() < kTotalInstances);
        CHECK(std::find(visible.begin(), visible.end(), kTangentIndex) != visible.end());
        CHECK(std::find(visible.begin(), visible.end(), kBehindIndex) == visible.end());

        const usize readbackBytes = static_cast<usize>(kSize) * kSize * 8u;
        const BufferHandle readback = require(device.createBuffer(
            {.size = readbackBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

        RenderGraph graph(device);
        graph.beginFrame();
        const GraphTexture shadowGraph =
            graph.importTexture("shadow_array", shadowArray, ResourceState::ShaderRead);
        const GraphTexture hdr = graph.createTexture(
            "hdr", TextureDesc{.width = kSize,
                               .height = kSize,
                               .format = Format::RGBA16Float,
                               .usage = TextureUsage::RenderTarget | TextureUsage::CopySource});
        const GraphTexture depth =
            graph.createTexture("depth", TextureDesc{.width = kSize,
                                                     .height = kSize,
                                                     .format = Format::D32Float,
                                                     .usage = TextureUsage::DepthStencil});
        const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);

        const GraphBuffer gbInstances =
            graph.importBuffer("instances", instances.instanceBuffer(), ResourceState::ShaderRead);
        const GraphBuffer gbMeshInfo =
            graph.importBuffer("mesh_info", instances.meshBuffer(), ResourceState::ShaderRead);
        const ResourceState cullBufferFinal =
            mode == TestCullMode::Cpu ? ResourceState::CopyDest : ResourceState::IndirectArgument;
        const GraphBuffer gbCount =
            graph.importBuffer("visible_count", instances.countBuffer(), cullBufferFinal);
        const GraphBuffer gbCommands =
            graph.importBuffer("draw_commands", instances.commandBuffer(), cullBufferFinal);

        if (mode != TestCullMode::Cpu) {
            graph.addPass(
                "cull_clear",
                [&](PassBuilder& pass) {
                    pass.write(gbCount, ResourceState::CopyDest);
                    pass.write(gbCommands, ResourceState::CopyDest);
                },
                [&](PassContext& context) {
                    renderer->clearCullBuffers(context.commands, instances.countBuffer(),
                                               instances.commandBuffer());
                });
            graph.addPass(
                "cull",
                [&](PassBuilder& pass) {
                    pass.read(gbInstances, ResourceState::ShaderRead);
                    pass.read(gbMeshInfo, ResourceState::ShaderRead);
                    pass.readWrite(gbCount, ResourceState::ShaderWrite);
                    pass.write(gbCommands, ResourceState::ShaderWrite);
                },
                [&](PassContext& context) { renderer->cullInstances(context.commands, instances, frustum); });
        }

        graph.addPass(
            "scene",
            [&](PassBuilder& pass) {
                pass.read(shadowGraph, ResourceState::ShaderRead);
                if (mode != TestCullMode::Cpu) {
                    pass.read(gbCommands, ResourceState::IndirectArgument);
                    pass.read(gbCount, ResourceState::IndirectArgument);
                }
                pass.write(hdr);
                pass.write(depth, ResourceState::DepthWrite);
            },
            [&](PassContext& context) {
                renderer->beginScene(context.commands, context.texture(hdr), context.texture(depth));
                renderer->drawSkybox(context.commands, env.environmentCube);
                if (mode == TestCullMode::Cpu) {
                    for (u32 index : visible) {
                        renderer->drawMesh(context.commands, meshes[instances.instances()[index].meshIndex],
                                           0u, models[index]);
                    }
                } else {
                    renderer->drawInstancesIndirect(context.commands, instances);
                }
                renderer->endScene(context.commands);
            });
        graph.addPass(
            "copy-out",
            [&](PassBuilder& pass) {
                pass.read(hdr, ResourceState::CopySource);
                pass.write(out, ResourceState::CopyDest);
            },
            [&](PassContext& context) {
                context.commands.copyTextureToBuffer(context.texture(hdr), context.buffer(out));
            });
        REQUIRE(graph.compile());
        runGraph(device, graph);
        pixels = readHdr(device, readback, readbackBytes);

        if (mode != TestCullMode::Cpu) {
            // The GPU visible set (count + command buffers) must equal cullInstancesReference for both
            // count-driven and fallback paths. Order is non-deterministic (InterlockedAdd), so sort.
            device.invalidateBuffer(instances.countBuffer());
            const u32* gpuCount = static_cast<const u32*>(device.mapBuffer(instances.countBuffer()));
            REQUIRE(gpuCount != nullptr);
            REQUIRE(*gpuCount == visible.size());
            device.invalidateBuffer(instances.commandBuffer());
            const auto* commands =
                static_cast<const DrawIndexedIndirectCommand*>(device.mapBuffer(instances.commandBuffer()));
            REQUIRE(commands != nullptr);
            u32 expectedFirstIndex = 0;
            u32 expectedVertexOffset = 0;
            std::array<u32, 2> firstIndexByMesh{};
            std::array<i32, 2> vertexOffsetByMesh{};
            for (u32 m = 0; m < meshDatas.size(); ++m) {
                firstIndexByMesh[m] = expectedFirstIndex;
                vertexOffsetByMesh[m] = static_cast<i32>(expectedVertexOffset);
                expectedFirstIndex += static_cast<u32>(meshDatas[m].indices.size());
                expectedVertexOffset += static_cast<u32>(meshDatas[m].vertices.size());
            }
            std::vector<u32> gpuVisible;
            gpuVisible.reserve(*gpuCount);
            for (u32 i = 0; i < *gpuCount; ++i) {
                const DrawIndexedIndirectCommand& cmd = commands[i];
                const u32 meshIndex = instances.instances()[cmd.firstInstance].meshIndex;
                CHECK(cmd.indexCount == meshDatas[meshIndex].indices.size());
                CHECK(cmd.instanceCount == 1u);
                CHECK(cmd.firstIndex == firstIndexByMesh[meshIndex]);
                CHECK(cmd.vertexOffset == vertexOffsetByMesh[meshIndex]);
                gpuVisible.push_back(cmd.firstInstance);
            }
            std::sort(gpuVisible.begin(), gpuVisible.end());
            REQUIRE(gpuVisible == std::vector<u32>(visible.begin(), visible.end()));
        }
        device.destroyBuffer(readback);
    }

    for (Mesh& mesh : meshes) {
        destroyMesh(device, mesh);
    }
    renderer.reset();
    destroyIblEnvironment(device, env);
    device.destroySampler(sampler);
    device.destroyTexture(shadowArray);
    device.waitIdle();
    return pixels;
}

void checkImagesMatch(const std::vector<f32>& a, const std::vector<f32>& b) {
    REQUIRE(a.size() == b.size());
    usize differences = 0;
    for (usize i = 0; i < a.size(); ++i) {
        if (std::abs(a[i] - b[i]) > 1e-3f) {
            ++differences;
        }
    }
    CHECK(differences == 0u);
}

#endif  // SPES_HAVE_RENDER_SHADERS

}  // namespace

TEST_CASE("compute dispatch and dispatchIndirect round-trip through a storage buffer") {
#if SPES_HAVE_TEST_SHADERS
    GpuFixture fixture;
    if (fixture.skipped) {
        return;
    }
    Device& device = *fixture.device;
    const ShaderHandle shader =
        loadSpirv(device, std::string(SPES_GPU_TEST_SHADER_DIR) + "/compute_roundtrip.spv");
    const PipelineHandle pipeline = require(device.createComputePipeline({.computeShader = shader,
                                                                          .entry = "main",
                                                                          .pushConstantBytes = 16,
                                                                          .debugName = "compute_roundtrip"}));

    const usize bytes = kThreads * sizeof(u32);
    const BufferHandle data = require(
        device.createBuffer({.size = bytes,
                             .usage = BufferUsage::Storage | BufferUsage::CopyDest | BufferUsage::CopySource,
                             .memory = MemoryType::Readback,
                             .debugName = "compute_roundtrip_data"}));
    const u32 bindless = device.bindlessIndex(data);
    REQUIRE(bindless != kInvalidBindlessIndex);
    u32* mapped = static_cast<u32*>(device.mapBuffer(data));
    REQUIRE(mapped != nullptr);
    for (u32 i = 0; i < kThreads; ++i) {
        mapped[i] = i;
    }
    device.flushBuffer(data);

    const u32 dispatchArgs[3] = {1u, 1u, 1u};
    const BufferHandle indirect = require(device.createBuffer({.size = sizeof(dispatchArgs),
                                                               .usage = BufferUsage::Indirect,
                                                               .memory = MemoryType::Upload,
                                                               .debugName = "dispatch_indirect_args"}));
    void* argMapped = device.mapBuffer(indirect);
    REQUIRE(argMapped != nullptr);
    std::memcpy(argMapped, dispatchArgs, sizeof(dispatchArgs));
    device.flushBuffer(indirect);

    struct Push {
        u32 bufferIndex;
        u32 count;
        u32 pad0;
        u32 pad1;
    } pc{bindless, kThreads, 0u, 0u};

    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    commands->transition(data, ResourceState::ShaderWrite);
    commands->transition(indirect, ResourceState::IndirectArgument);
    commands->bindComputePipeline(pipeline);
    commands->setPushConstants(&pc, sizeof(pc));
    commands->dispatch(1, 1, 1);
    // A write-to-write barrier makes the first dispatch's writes visible to the second dispatch.
    commands->transition(data, ResourceState::ShaderWrite);
    commands->dispatchIndirect(indirect, 0);
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));

    device.invalidateBuffer(data);
    mapped = static_cast<u32*>(device.mapBuffer(data));
    REQUIRE(mapped != nullptr);
    for (u32 i = 0; i < kThreads; ++i) {
        CHECK(mapped[i] == (i * 2u + 1u) * 2u + 1u);
    }
    device.waitIdle();
    CHECK(device.diagnosticErrorCount() == 0u);
    device.destroyBuffer(indirect);
    device.destroyBuffer(data);
    device.destroyPipeline(pipeline);
    device.destroyShader(shader);
#else
    MESSAGE("skipped: test shaders were not compiled");
#endif
}

TEST_CASE("indirect draw uses a command buffer written by compute") {
#if SPES_HAVE_TEST_SHADERS
    GpuFixture fixture;
    if (fixture.skipped) {
        return;
    }
    Device& device = *fixture.device;
    const ShaderHandle csShader =
        loadSpirv(device, std::string(SPES_GPU_TEST_SHADER_DIR) + "/write_indirect.spv");
    const ShaderHandle gfxShader = loadSpirv(device, std::string(SPES_GPU_TEST_SHADER_DIR) + "/triangle.spv");
    const PipelineHandle csPipeline = require(
        device.createComputePipeline({.computeShader = csShader, .entry = "main", .pushConstantBytes = 16}));

    GraphicsPipelineDesc gfxDesc;
    gfxDesc.vertexShader = gfxShader;
    gfxDesc.vertexEntry = "vsMain";
    gfxDesc.fragmentShader = gfxShader;
    gfxDesc.fragmentEntry = "fsMain";
    gfxDesc.colorFormats[0] = Format::RGBA8Unorm;
    gfxDesc.colorFormatCount = 1;
    gfxDesc.cullMode = CullMode::None;
    const PipelineHandle gfxPipeline = require(device.createGraphicsPipeline(gfxDesc));

    // Storage usage binds the slot at bindless bindings 7 and 8 used by write_indirect.slang.
    const BufferHandle args =
        require(device.createBuffer({.size = sizeof(DrawIndexedIndirectCommand),
                                     .usage = BufferUsage::Storage | BufferUsage::Indirect,
                                     .memory = MemoryType::GpuOnly,
                                     .debugName = "gpu_written_indirect_args"}));
    const BufferHandle count =
        require(device.createBuffer({.size = sizeof(u32),
                                     .usage = BufferUsage::Storage | BufferUsage::Indirect,
                                     .memory = MemoryType::GpuOnly,
                                     .debugName = "gpu_written_draw_count"}));
    const u32 argsIndex = device.bindlessIndex(args);
    const u32 countIndex = device.bindlessIndex(count);
    REQUIRE(argsIndex != kInvalidBindlessIndex);
    REQUIRE(countIndex != kInvalidBindlessIndex);

    const u32 indices[3] = {0u, 1u, 2u};
    const BufferHandle indexBuffer =
        require(uploadBuffer(device, indices, sizeof(indices), BufferUsage::Index));

    struct Push {
        u32 argsIndex;
        u32 countIndex;
        u32 indexCount;
        u32 firstIndex;
    } pc{argsIndex, countIndex, 3u, 0u};

    // Two independent render targets: one drawn by drawIndexedIndirect, one by drawIndexedIndirectCount.
    const u32 modeCount = device.info().drawIndirectCount ? 2u : 1u;
    std::array<TextureHandle, 2> targets{};
    std::array<BufferHandle, 2> readbacks{};
    for (u32 i = 0; i < modeCount; ++i) {
        targets[i] =
            require(device.createTexture({.width = kSize,
                                          .height = kSize,
                                          .format = Format::RGBA8Unorm,
                                          .usage = TextureUsage::RenderTarget | TextureUsage::CopySource}));
        readbacks[i] = require(device.createBuffer({.size = static_cast<usize>(kSize) * kSize * 4u,
                                                    .usage = BufferUsage::CopyDest,
                                                    .memory = MemoryType::Readback}));
    }

    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    commands->transition(args, ResourceState::ShaderWrite);
    commands->transition(count, ResourceState::ShaderWrite);
    commands->bindComputePipeline(csPipeline);
    commands->setPushConstants(&pc, sizeof(pc));
    commands->dispatch(1, 1, 1);
    commands->transition(args, ResourceState::IndirectArgument);
    commands->transition(count, ResourceState::IndirectArgument);

    for (u32 i = 0; i < modeCount; ++i) {
        commands->transition(targets[i], ResourceState::RenderTarget);
        RenderPassDesc pass;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments[0].texture = targets[i];
        pass.colorAttachments[0].clearValue[0] = 0.0f;
        pass.colorAttachments[0].clearValue[1] = 0.0f;
        pass.colorAttachments[0].clearValue[2] = 0.0f;
        pass.colorAttachments[0].clearValue[3] = 1.0f;
        commands->beginRendering(pass);
        commands->bindPipeline(gfxPipeline);
        commands->bindIndexBuffer(indexBuffer, IndexType::Uint32, 0);
        if (i == 0u) {
            commands->drawIndexedIndirect(args, 0, 1, sizeof(DrawIndexedIndirectCommand));
        } else {
            commands->drawIndexedIndirectCount(args, 0, count, 0, 1, sizeof(DrawIndexedIndirectCommand));
        }
        commands->endRendering();
        commands->transition(targets[i], ResourceState::CopySource);
        commands->transition(readbacks[i], ResourceState::CopyDest);
        commands->copyTextureToBuffer(targets[i], readbacks[i]);
    }
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));

    for (u32 i = 0; i < modeCount; ++i) {
        device.invalidateBuffer(readbacks[i]);
        const auto* pixels = static_cast<const u8*>(device.mapBuffer(readbacks[i]));
        REQUIRE(pixels != nullptr);
        std::vector<u8> copy(pixels, pixels + static_cast<usize>(kSize) * kSize * 4u);
        const Pixel center = pixelAt(copy, kSize, kSize / 2u, kSize / 2u);
        const Pixel corner = pixelAt(copy, kSize, 2u, 2u);
        CHECK(center.r > 40);
        CHECK(center.g > 40);
        CHECK(center.b > 40);
        CHECK(corner.r == 0);
        CHECK(corner.g == 0);
        CHECK(corner.b == 0);
    }
    device.waitIdle();
    CHECK(device.diagnosticErrorCount() == 0u);
    for (u32 i = 0; i < modeCount; ++i) {
        device.destroyBuffer(readbacks[i]);
        device.destroyTexture(targets[i]);
    }
    device.destroyBuffer(indexBuffer);
    device.destroyBuffer(count);
    device.destroyBuffer(args);
    device.destroyPipeline(gfxPipeline);
    device.destroyPipeline(csPipeline);
    device.destroyShader(gfxShader);
    device.destroyShader(csShader);
#else
    MESSAGE("skipped: test shaders were not compiled");
#endif
}

TEST_CASE("GPU frustum culling matches CPU-culled draws on count and fallback paths") {
#if SPES_HAVE_RENDER_SHADERS
    GpuFixture fixture;
    if (fixture.skipped) {
        return;
    }
    Device& device = *fixture.device;
    AllocatorResource resource(defaultAllocator());
    const std::vector<f32> cpu = renderCullScene(device, resource, TestCullMode::Cpu);
    const std::vector<f32> fallback = renderCullScene(device, resource, TestCullMode::GpuFallback);
    checkImagesMatch(cpu, fallback);
    if (device.info().drawIndirectCount) {
        const std::vector<f32> counted = renderCullScene(device, resource, TestCullMode::GpuCount);
        checkImagesMatch(cpu, counted);
    }
    device.waitIdle();
    CHECK(device.diagnosticErrorCount() == 0u);
#else
    MESSAGE("skipped: render shaders were not compiled");
#endif
}
