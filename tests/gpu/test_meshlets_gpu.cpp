#include <doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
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
#include "spes/render/shadows.h"

#ifndef SPES_HAVE_RENDER_SHADERS
#define SPES_HAVE_RENDER_SHADERS 0
#endif

using namespace spes;
using namespace spes::gpu_test;
using namespace spes::rhi;
using namespace spes::render;

namespace {

constexpr u32 kImageSize = 128;
constexpr u32 kGridSide = 5;

#if SPES_HAVE_RENDER_SHADERS

u16 halfAt(const u8* bytes) {
    return static_cast<u16>(static_cast<u16>(bytes[0]) | (static_cast<u16>(bytes[1]) << 8u));
}

f32 halfToFloat(u16 h) {
    const u32 sign = static_cast<u32>(h & 0x8000u) << 16u;
    u32 exp = static_cast<u32>((h >> 10u) & 0x1fu);
    u32 mant = static_cast<u32>(h & 0x03ffu);
    u32 bits = 0;
    if (exp == 0u) {
        if (mant == 0u) {
            bits = sign;
        } else {
            exp = 1u;
            while ((mant & 0x0400u) == 0u) {
                mant <<= 1u;
                ++exp;
            }
            mant &= 0x03ffu;
            bits = sign | ((exp + 112u) << 23u) | (mant << 13u);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7f800000u | (mant << 13u);
    } else {
        bits = sign | ((exp + 112u) << 23u) | (mant << 13u);
    }
    f32 out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

std::vector<f32> readHdrPixels(Device& device, BufferHandle readback) {
    device.invalidateBuffer(readback);
    const u8* mapped = static_cast<const u8*>(device.mapBuffer(readback));
    REQUIRE(mapped != nullptr);
    std::vector<f32> pixels(static_cast<usize>(kImageSize) * kImageSize * 3u);
    for (u32 y = 0; y < kImageSize; ++y) {
        for (u32 x = 0; x < kImageSize; ++x) {
            const usize i = (static_cast<usize>(y) * kImageSize + x) * 8u;
            const usize o = (static_cast<usize>(y) * kImageSize + x) * 3u;
            pixels[o] = halfToFloat(halfAt(mapped + i));
            pixels[o + 1u] = halfToFloat(halfAt(mapped + i + 2u));
            pixels[o + 2u] = halfToFloat(halfAt(mapped + i + 4u));
        }
    }
    return pixels;
}

u32 countNonBackgroundPixels(const std::vector<f32>& pixels) {
    const f32 bgR = pixels[0];
    const f32 bgG = pixels[1];
    const f32 bgB = pixels[2];
    u32 count = 0;
    for (usize i = 0; i < pixels.size(); i += 3) {
        const f32 dr = pixels[i] - bgR;
        const f32 dg = pixels[i + 1u] - bgG;
        const f32 db = pixels[i + 2u] - bgB;
        if (std::sqrt(dr * dr + dg * dg + db * db) > 0.05f) {
            ++count;
        }
    }
    return count;
}

void checkImagesClose(const std::vector<f32>& a, const std::vector<f32>& b, f32 maxDifferingFraction) {
    REQUIRE(a.size() == b.size());
    usize differing = 0;
    f32 maxDiff = 0.0f;
    for (usize i = 0; i < a.size(); ++i) {
        const f32 d = std::abs(a[i] - b[i]);
        maxDiff = std::max(maxDiff, d);
        if (d > 0.02f) {
            ++differing;
        }
    }
    const f32 total = static_cast<f32>(a.size());
    const f32 fraction = static_cast<f32>(differing) / total;
    CHECK_MESSAGE(fraction <= maxDifferingFraction,
                  "differing fraction " << fraction << " max diff " << maxDiff);
}

void runGraphOnce(Device& device, RenderGraph& graph) {
    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    REQUIRE(graph.execute(*commands));
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));
}

struct PassOutcome {
    u32 gpuVisibleCount = 0;
    std::vector<u32> sortedVisibleCandidates;
    std::vector<f32> pixels;
};

struct MeshletScene {
    Device& device;
    std::pmr::memory_resource& resource;
    SamplerHandle sampler;
    u32 samplerIndex = 0;
    IblEnvironment env;
    TextureHandle shadowArray;
    u32 shadowArrayIndex = 0;
    std::array<MeshData, 2> meshDatas;
    std::vector<GpuInstance> gpuItems;

    MeshletScene(Device& dev, std::pmr::memory_resource& res)
        : device(dev), resource(res),
          meshDatas{createCubeMeshData(res), createSphereMeshData(0.5f, 16, 12, res)} {
        sampler =
            require(device.createSampler({.addressU = AddressMode::Repeat, .addressV = AddressMode::Repeat}));
        samplerIndex = device.bindlessIndex(sampler);
        REQUIRE(samplerIndex != kInvalidBindlessIndex);
        env = require(buildIblEnvironment(device, {.kind = IblSource::Kind::UniformWhite, .intensity = 1.0f},
                                          {}, defaultAllocator()));
        shadowArray =
            require(device.createTexture({.width = 256,
                                          .height = 256,
                                          .arrayLayers = kShadowCascadeCount,
                                          .format = Format::D32Float,
                                          .usage = TextureUsage::DepthStencil | TextureUsage::Sampled}));
        shadowArrayIndex = device.bindlessIndex(shadowArray);
        REQUIRE(shadowArrayIndex != kInvalidBindlessIndex);
    }

    ~MeshletScene() {
        device.waitIdle();
        destroyIblEnvironment(device, env);
        device.destroySampler(sampler);
        device.destroyTexture(shadowArray);
    }

    MeshletScene(const MeshletScene&) = delete;
    MeshletScene& operator=(const MeshletScene&) = delete;

    PbrRendererOptions defaultOptions(MeshletPath path) const {
        PbrRendererOptions options{};
        options.gpuCulling = true;
        options.meshletPath = path;
        return options;
    }

    PbrRendererDesc rendererDesc(const PbrRendererOptions& options,
                                 const std::vector<MaterialData>& materials) const {
        PbrRendererDesc desc{};
        desc.hdrFormat = Format::RGBA16Float;
        desc.depthFormat = Format::D32Float;
        desc.backbufferFormat = Format::RGBA8Unorm;
        desc.materials = materials;
        desc.samplerIndex = samplerIndex;
        desc.skySamplerIndex = samplerIndex;
        desc.options = options;
        return desc;
    }

    std::vector<MaterialData> makeMaterials() const {
        MaterialData material{};
        material.baseColorFactor = Vec4(0.85f, 0.8f, 0.75f, 1.0f);
        material.emissiveFactorStrength = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
        material.params = Vec4(0.0f, 0.5f, 1.0f, static_cast<f32>(samplerIndex));
        return {material};
    }

    void populateInstances(GpuInstances& instances) {
        REQUIRE(instances.setMeshes(meshDatas));
        // Local bounding-sphere centers of the two source meshes (radii below are exact).
        const auto localCenter = [](const MeshData& m) {
            Vec3 lo = m.vertices[0].position;
            Vec3 hi = m.vertices[0].position;
            for (const Vertex& v : m.vertices) {
                lo = Vec3(std::min(lo.x, v.position.x), std::min(lo.y, v.position.y),
                          std::min(lo.z, v.position.z));
                hi = Vec3(std::max(hi.x, v.position.x), std::max(hi.y, v.position.y),
                          std::max(hi.z, v.position.z));
            }
            return (lo + hi) * 0.5f;
        };
        const Vec3 cubeCenter = localCenter(meshDatas[0]);
        const Vec3 sphereCenter = localCenter(meshDatas[1]);

        gpuItems.clear();
        const f32 invSqrt2 = 0.70710678f;
        for (u32 i = 0; i < kGridSide * kGridSide; ++i) {
            const u32 col = i % kGridSide;
            const u32 row = i / kGridSide;
            const Vec3 pos((static_cast<f32>(col) - 2.0f) * 1.4f, (static_cast<f32>(row) - 2.0f) * 1.4f,
                           (static_cast<f32>((i * 7u) % 5u) - 2.0f) * 0.45f);
            const u32 meshIndex = i % 2u;
            const f32 c = (i % 3u == 0u) ? invSqrt2 : 1.0f;
            const f32 s = (i % 3u == 0u) ? invSqrt2 : 0.0f;
            // Uniform scale (1 or sqrt(2)) with optional 45-degree Y rotation keeps cones enabled.
            const f32 scale = (i % 4u == 0u) ? 1.41421356f : 1.0f;
            const Mat4 rot(Vec4(c * scale, 0.0f, -s * scale, 0.0f), Vec4(0.0f, scale, 0.0f, 0.0f),
                           Vec4(s * scale, 0.0f, c * scale, 0.0f), Vec4(0.0f, 0.0f, 0.0f, 1.0f));
            const Mat4 model = translation(pos) * rot;
            const Vec3 center = (meshIndex == 0u) ? cubeCenter : sphereCenter;
            const f32 radius = meshIndex == 0u ? 0.8660254f : 0.5f;
            gpuItems.push_back(makeGpuInstance(model, meshIndex, 0u, 0u, center, radius));
        }
        // Non-uniformly scaled instance (cone disabled by scale guard) and a mirrored instance
        // (cone disabled by negative determinant) — both must render identically on both paths.
        const Mat4 nonUniform = translation(Vec3(0.0f, 0.0f, 1.5f)) * scaling(Vec3(1.3f, 0.8f, 1.1f));
        gpuItems.push_back(makeGpuInstance(nonUniform, 1u, 0u, 0u, Vec3(0.0f, 0.0f, 0.0f), 0.5f));
        const Mat4 mirrored = translation(Vec3(1.2f, -0.8f, 2.0f)) * scaling(Vec3(-1.0f, 1.0f, 1.0f));
        gpuItems.push_back(makeGpuInstance(mirrored, 1u, 0u, 0u, Vec3(0.0f, 0.0f, 0.0f), 0.5f));
        // Off-screen / behind-camera instances whose meshlets should all be culled for the main view.
        for (u32 k = 0; k < 4; ++k) {
            const Mat4 behind = translation(Vec3(static_cast<f32>(k) * 2.0f, 0.0f, 20.0f));
            gpuItems.push_back(makeGpuInstance(behind, k % 2u, 0u, 0u, Vec3(0.0f, 0.0f, 0.0f), 0.5f));
        }
        REQUIRE(instances.upload(gpuItems));
    }

    PassOutcome runPass(PbrRenderer& renderer, GpuInstances& instances, MeshletPath path, bool meshletPass,
                        const Camera& camera) {
        const Mat4 viewProj = camera.viewProjectionMatrix(1.0f);
        const FrustumPlanes frustum = FrustumCulling::extractPlanes(viewProj);
        ShadowSettings shadows;
        shadows.mapSize = 256;
        const FrameConstants frame = makeFrameConstants(
            viewProj, camera.position, normalize(Vec3(0.3f, 1.0f, 0.2f)), Vec3(1.0f, 1.0f, 1.0f), 4.0f, env,
            samplerIndex, samplerIndex, 0.0f, 0.0f, TonemapOperator::ACES, shadows, camera.nearPlane,
            shadowArrayIndex, samplerIndex, false, false);
        renderer.beginFrame(frame);

        const usize readbackBytes = static_cast<usize>(kImageSize) * kImageSize * 8u;
        const BufferHandle readback = require(device.createBuffer(
            {.size = readbackBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

        RenderGraph graph(device);
        graph.beginFrame();
        const GraphTexture hdr = graph.createTexture(
            "hdr", TextureDesc{.width = kImageSize,
                               .height = kImageSize,
                               .format = Format::RGBA16Float,
                               .usage = TextureUsage::RenderTarget | TextureUsage::CopySource});
        const GraphTexture depth =
            graph.createTexture("depth", TextureDesc{.width = kImageSize,
                                                     .height = kImageSize,
                                                     .format = Format::D32Float,
                                                     .usage = TextureUsage::DepthStencil});
        const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);

        const bool isMesh = meshletPass && path == MeshletPath::ForceMesh;
        const bool isFallback = meshletPass && path == MeshletPath::ForceFallback;

        const GraphBuffer gbMeshCount =
            graph.importBuffer("mesh_count", instances.countBuffer(), ResourceState::IndirectArgument);
        const GraphBuffer gbMeshCommands =
            graph.importBuffer("mesh_commands", instances.commandBuffer(), ResourceState::IndirectArgument);
        const GraphBuffer gbInstances =
            graph.importBuffer("instances", instances.instanceBuffer(), ResourceState::ShaderRead);
        const GraphBuffer gbMeshInfo =
            graph.importBuffer("mesh_info", instances.meshBuffer(), ResourceState::ShaderRead);

        const GraphBuffer gbMlCandidates = graph.importBuffer(
            "ml_candidates", instances.meshletCandidateBuffer(), ResourceState::ShaderRead);
        const GraphBuffer gbMlCount =
            graph.importBuffer("ml_count", instances.meshletCountBuffer(), ResourceState::IndirectArgument);
        const GraphBuffer gbMlCommands = graph.importBuffer("ml_commands", instances.meshletCommandBuffer(),
                                                            ResourceState::IndirectArgument);
        const GraphBuffer gbMlVisible =
            graph.importBuffer("ml_visible", instances.meshletVisibleBuffer(), ResourceState::ShaderRead);
        const GraphBuffer gbMlTable =
            graph.importBuffer("ml_table", instances.meshletTableBuffer(), ResourceState::ShaderRead);
        const GraphBuffer gbMlVertIdx = graph.importBuffer(
            "ml_vert_idx", instances.meshletVertexIndexBuffer(), ResourceState::ShaderRead);
        const GraphBuffer gbMlTris = graph.importBuffer(
            "ml_packed_tris", instances.meshletPackedTriangleBuffer(), ResourceState::ShaderRead);
        const GraphBuffer gbMlSrcVerts = graph.importBuffer(
            "ml_src_verts", instances.meshletSourceVertexBuffer(), ResourceState::ShaderRead);

        if (meshletPass) {
            graph.addPass(
                "ml_clear",
                [&](PassBuilder& pass) {
                    pass.write(gbMlCount, ResourceState::CopyDest);
                    pass.write(gbMlCommands, ResourceState::CopyDest);
                },
                [&](PassContext& context) { renderer.clearMeshletCullBuffers(context.commands, instances); });
            graph.addPass(
                "ml_cull",
                [&](PassBuilder& pass) {
                    pass.read(gbMlCandidates, ResourceState::ShaderRead);
                    pass.readWrite(gbMlCount, ResourceState::ShaderWrite);
                    pass.write(gbMlCommands, ResourceState::ShaderWrite);
                    pass.write(gbMlVisible, ResourceState::ShaderWrite);
                },
                [&](PassContext& context) {
                    renderer.cullMeshlets(context.commands, instances, camera.position, frustum);
                });
        } else {
            graph.addPass(
                "instance_clear",
                [&](PassBuilder& pass) {
                    pass.write(gbMeshCount, ResourceState::CopyDest);
                    pass.write(gbMeshCommands, ResourceState::CopyDest);
                },
                [&](PassContext& context) {
                    renderer.clearCullBuffers(context.commands, instances.countBuffer(),
                                              instances.commandBuffer());
                });
            graph.addPass(
                "instance_cull",
                [&](PassBuilder& pass) {
                    pass.read(gbInstances, ResourceState::ShaderRead);
                    pass.read(gbMeshInfo, ResourceState::ShaderRead);
                    pass.readWrite(gbMeshCount, ResourceState::ShaderWrite);
                    pass.write(gbMeshCommands, ResourceState::ShaderWrite);
                },
                [&](PassContext& context) { renderer.cullInstances(context.commands, instances, frustum); });
        }

        graph.addPass(
            "scene",
            [&](PassBuilder& pass) {
                if (isMesh) {
                    pass.read(gbMlCount, ResourceState::ShaderRead);
                    pass.read(gbMlVisible, ResourceState::ShaderRead);
                    pass.read(gbMlCandidates, ResourceState::ShaderRead);
                    pass.read(gbMlTable, ResourceState::ShaderRead);
                    pass.read(gbMlVertIdx, ResourceState::ShaderRead);
                    pass.read(gbMlTris, ResourceState::ShaderRead);
                    pass.read(gbMlSrcVerts, ResourceState::ShaderRead);
                    pass.read(gbInstances, ResourceState::ShaderRead);
                } else if (isFallback) {
                    pass.read(gbMlCommands, ResourceState::IndirectArgument);
                    pass.read(gbMlCount, ResourceState::IndirectArgument);
                } else {
                    pass.read(gbMeshCommands, ResourceState::IndirectArgument);
                    pass.read(gbMeshCount, ResourceState::IndirectArgument);
                }
                pass.write(hdr);
                pass.write(depth, ResourceState::DepthWrite);
            },
            [&](PassContext& context) {
                renderer.beginScene(context.commands, context.texture(hdr), context.texture(depth));
                if (isMesh) {
                    renderer.drawMeshlets(context.commands, instances);
                } else if (isFallback) {
                    renderer.drawMeshletsIndirect(context.commands, instances);
                } else {
                    renderer.drawInstancesIndirect(context.commands, instances);
                }
                renderer.endScene(context.commands);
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
        runGraphOnce(device, graph);

        PassOutcome outcome;
        outcome.pixels = readHdrPixels(device, readback);
        device.destroyBuffer(readback);

        if (meshletPass) {
            device.invalidateBuffer(instances.meshletCountBuffer());
            const u32* countPtr = static_cast<const u32*>(device.mapBuffer(instances.meshletCountBuffer()));
            REQUIRE(countPtr != nullptr);
            outcome.gpuVisibleCount = *countPtr;
            REQUIRE(outcome.gpuVisibleCount <= instances.meshletCandidateCount());

            device.invalidateBuffer(instances.meshletVisibleBuffer());
            const u32* visible = static_cast<const u32*>(device.mapBuffer(instances.meshletVisibleBuffer()));
            REQUIRE(visible != nullptr);

            device.invalidateBuffer(instances.meshletCommandBuffer());
            const auto* commands = static_cast<const DrawIndexedIndirectCommand*>(
                device.mapBuffer(instances.meshletCommandBuffer()));
            REQUIRE(commands != nullptr);

            outcome.sortedVisibleCandidates.reserve(outcome.gpuVisibleCount);
            for (u32 i = 0; i < outcome.gpuVisibleCount; ++i) {
                const u32 candIdx = visible[i];
                REQUIRE(candIdx < instances.meshletCandidateCount());
                const GpuMeshletCandidate& cand = instances.meshletCandidates()[candIdx];
                // Both compaction outputs must describe the exact same candidate at slot i.
                CHECK(commands[i].indexCount == cand.triangleCount * 3u);
                CHECK(commands[i].instanceCount == 1u);
                CHECK(commands[i].firstIndex == cand.flatFirstIndex);
                CHECK(commands[i].vertexOffset == cand.vertexOffset);
                CHECK(commands[i].firstInstance == cand.instanceIndex);
                outcome.sortedVisibleCandidates.push_back(candIdx);
            }
            std::sort(outcome.sortedVisibleCandidates.begin(), outcome.sortedVisibleCandidates.end());
        } else {
            device.invalidateBuffer(instances.countBuffer());
            const u32* countPtr = static_cast<const u32*>(device.mapBuffer(instances.countBuffer()));
            REQUIRE(countPtr != nullptr);
            outcome.gpuVisibleCount = *countPtr;
        }
        return outcome;
    }
};

void checkMeshletPassMatchesCpu(Device& device, GpuInstances& instances, const Camera& camera,
                                const PassOutcome& outcome, std::pmr::memory_resource& resource,
                                bool expectNonEmpty) {
    const FrustumPlanes frustum = FrustumCulling::extractPlanes(camera.viewProjectionMatrix(1.0f));
    const std::pmr::vector<u32> cpuVisiblePm = FrustumCulling::cullMeshletsReference(
        instances.meshletCandidates(), camera.position, frustum, resource);
    std::vector<u32> cpuVisible(cpuVisiblePm.begin(), cpuVisiblePm.end());
    std::sort(cpuVisible.begin(), cpuVisible.end());
    CHECK(outcome.gpuVisibleCount == cpuVisible.size());
    CHECK(outcome.sortedVisibleCandidates == cpuVisible);
    if (expectNonEmpty) {
        CHECK(outcome.gpuVisibleCount > 0u);
        CHECK(outcome.gpuVisibleCount < instances.meshletCandidateCount());
        CHECK(countNonBackgroundPixels(outcome.pixels) > 2000u);
    } else {
        CHECK(outcome.gpuVisibleCount == 0u);
        CHECK(countNonBackgroundPixels(outcome.pixels) == 0u);
    }
    CHECK(device.diagnosticErrorCount() == 0u);
}

#endif  // SPES_HAVE_RENDER_SHADERS

}  // namespace

TEST_CASE("GPU meshlet culling, fallback indirect and mesh-shader paths match CPU reference") {
#if SPES_HAVE_RENDER_SHADERS
    GpuFixture fixture;
    if (fixture.skipped) {
        return;
    }
    Device& device = *fixture.device;
    AllocatorResource resource(defaultAllocator());
    const bool meshSupported = device.info().meshShadersSupported;
    MESSAGE("device meshShadersSupported = " << (meshSupported ? 1 : 0));

    if (!meshSupported) {
        const Result<PipelineHandle> meshPipeline = device.createMeshPipeline(MeshPipelineDesc{});
        REQUIRE_FALSE(meshPipeline.hasValue());
        CHECK(meshPipeline.error().code == ErrorCode::Unsupported);
    }

    MeshletScene scene(device, resource);
    {
        GpuInstances instances(device, resource, {.readback = true});
        scene.populateInstances(instances);
        REQUIRE(instances.meshletCandidateCount() > 0u);
        REQUIRE(instances.totalMeshletCount() > 0u);

        const std::vector<MaterialData> materials = scene.makeMaterials();
        {
            auto fallbackRenderer = require(PbrRenderer::create(
                device, scene.rendererDesc(scene.defaultOptions(MeshletPath::ForceFallback), materials)));
            CHECK(fallbackRenderer->activeMeshletPath() == MeshletPath::ForceFallback);

            Camera camera;
            camera.position = Vec3(0.0f, 0.0f, 7.0f);
            camera.verticalFov = 1.2f;

            const PassOutcome baseline =
                scene.runPass(*fallbackRenderer, instances, MeshletPath::Auto, false, camera);
            const PassOutcome fallback =
                scene.runPass(*fallbackRenderer, instances, MeshletPath::ForceFallback, true, camera);
            checkMeshletPassMatchesCpu(device, instances, camera, fallback, resource, true);
            CHECK(countNonBackgroundPixels(baseline.pixels) > 2000u);
            checkImagesClose(baseline.pixels, fallback.pixels, 0.01f);

            // Camera at (0,0,30) looking +Z (away from the scene) sees zero meshlets and draws nothing.
            Camera awayCamera;
            awayCamera.position = Vec3(0.0f, 0.0f, 30.0f);
            awayCamera.yaw = 3.14159265f;
            awayCamera.verticalFov = 1.2f;
            const PassOutcome away =
                scene.runPass(*fallbackRenderer, instances, MeshletPath::ForceFallback, true, awayCamera);
            checkMeshletPassMatchesCpu(device, instances, awayCamera, away, resource, false);

            // Keep the culling and indirect-fallback checks on CPU devices and run the mesh-shader
            // path checks only where autoMeshletPathUsable() says the driver can render them.
            if (meshSupported && !autoMeshletPathUsable(device.info())) {
                MESSAGE("skipped: mesh-shader path checks on CPU Vulkan driver (lavapipe task/mesh "
                        "payload bug)");
            } else if (meshSupported) {
                CHECK(fallbackRenderer->activeMeshletPath() == MeshletPath::ForceFallback);
                REQUIRE(fallbackRenderer->setMeshletPath(MeshletPath::ForceMesh));
                CHECK(fallbackRenderer->activeMeshletPath() == MeshletPath::ForceMesh);
                const PassOutcome mesh =
                    scene.runPass(*fallbackRenderer, instances, MeshletPath::ForceMesh, true, camera);
                checkMeshletPassMatchesCpu(device, instances, camera, mesh, resource, true);
                checkImagesClose(baseline.pixels, mesh.pixels, 0.01f);
                checkImagesClose(fallback.pixels, mesh.pixels, 0.01f);

                const PassOutcome meshAway =
                    scene.runPass(*fallbackRenderer, instances, MeshletPath::ForceMesh, true, awayCamera);
                checkMeshletPassMatchesCpu(device, instances, awayCamera, meshAway, resource, false);

                // Auto resolves to the mesh-shader path on a capable device.
                auto autoRenderer = require(PbrRenderer::create(
                    device, scene.rendererDesc(scene.defaultOptions(MeshletPath::Auto), materials)));
                CHECK(autoRenderer->meshletPath() == MeshletPath::Auto);
                CHECK(autoRenderer->activeMeshletPath() == MeshletPath::ForceMesh);
                autoRenderer.reset();

                // Switching back to fallback on the same renderer also works.
                REQUIRE(fallbackRenderer->setMeshletPath(MeshletPath::ForceFallback));
                CHECK(fallbackRenderer->activeMeshletPath() == MeshletPath::ForceFallback);
            } else {
                MESSAGE("skipped: mesh-shader path checks (VK_EXT_mesh_shader taskShader + meshShader "
                        "not supported by device)");
                const Result<void> rejectedSwitch = fallbackRenderer->setMeshletPath(MeshletPath::ForceMesh);
                REQUIRE_FALSE(rejectedSwitch.hasValue());
                CHECK(rejectedSwitch.error().code == ErrorCode::Unsupported);
                CHECK(fallbackRenderer->activeMeshletPath() == MeshletPath::ForceFallback);

                PbrRendererOptions forceMeshOpts = scene.defaultOptions(MeshletPath::ForceMesh);
                auto rejected = PbrRenderer::create(device, scene.rendererDesc(forceMeshOpts, materials));
                REQUIRE_FALSE(rejected.hasValue());
                CHECK(rejected.error().code == ErrorCode::Unsupported);

                // Auto falls back to compute cull + indirect draws when mesh shaders are missing.
                CHECK(fallbackRenderer->setMeshletPath(MeshletPath::Auto).hasValue());
                CHECK(fallbackRenderer->activeMeshletPath() == MeshletPath::ForceFallback);
            }
            CHECK(device.diagnosticErrorCount() == 0u);
        }
    }
    device.waitIdle();
    CHECK(device.diagnosticErrorCount() == 0u);

    if (!meshSupported && envIsSet("SPES_REQUIRE_MESH")) {
        FAIL("SPES_REQUIRE_MESH is set but the device does not support VK_EXT_mesh_shader "
             "(taskShader + meshShader)");
    }
#else
    MESSAGE("skipped: render shaders were not compiled");
#endif
}
