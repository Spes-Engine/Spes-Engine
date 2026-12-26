#include <doctest.h>

#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "gpu_test_support.h"
#include "spes/render/bloom.h"
#include "spes/render/camera.h"
#include "spes/render/fxaa.h"
#include "spes/render/ibl.h"
#include "spes/render/mesh.h"
#include "spes/render/pbr_renderer.h"
#include "spes/render/pbr_types.h"
#include "spes/render/render_graph.h"
#include "spes/render/shadows.h"
#include "spes/render/upload.h"

#ifndef SPES_HAVE_RENDER_SHADERS
#define SPES_HAVE_RENDER_SHADERS 0
#endif

using namespace spes;
using namespace spes::gpu_test;
using namespace spes::rhi;
using namespace spes::render;

namespace {

constexpr u32 kSize = 64;

u16 floatToHalf(f32 value) {
    u32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const u32 sign = (bits >> 16u) & 0x8000u;
    const u32 exponent = ((bits >> 23u) & 0xFFu) - 127u + 15u;
    const u32 mantissa = bits & 0x7FFFFFu;
    if (exponent >= 31u) {
        return static_cast<u16>(sign | 0x7C00u);
    }
    if (exponent == 0u) {
        return static_cast<u16>(sign);
    }
    return static_cast<u16>(sign | (exponent << 10u) | (mantissa >> 13u));
}

u16 halfAt(const std::vector<u8>& bytes, usize i) {
    return static_cast<u16>(static_cast<u16>(bytes[i]) | (static_cast<u16>(bytes[i + 1]) << 8u));
}

Vec4 halfPixelAt(const std::vector<u8>& bytes, u32 width, u32 x, u32 y) {
    const usize i = (static_cast<usize>(y) * width + x) * 8u;
    return Vec4(halfToFloat(halfAt(bytes, i)), halfToFloat(halfAt(bytes, i + 2u)),
                halfToFloat(halfAt(bytes, i + 4u)), halfToFloat(halfAt(bytes, i + 6u)));
}

std::vector<u8> readBytes(Device& device, BufferHandle buffer, usize sizeBytes) {
    device.invalidateBuffer(buffer);
    const u8* mapped = static_cast<const u8*>(device.mapBuffer(buffer));
    REQUIRE(mapped != nullptr);
    return std::vector<u8>(mapped, mapped + sizeBytes);
}

void runGraph(Device& device, RenderGraph& graph) {
    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    REQUIRE(graph.execute(*commands));
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));
}

TextureDesc hdrDesc(u32 size = kSize) {
    return TextureDesc{.width = size,
                       .height = size,
                       .format = Format::RGBA16Float,
                       .usage = TextureUsage::RenderTarget | TextureUsage::Sampled | TextureUsage::CopyDest |
                                TextureUsage::CopySource};
}

TextureDesc ldrDesc(u32 size = kSize) {
    return TextureDesc{.width = size,
                       .height = size,
                       .format = Format::RGBA8Unorm,
                       .usage = TextureUsage::RenderTarget | TextureUsage::Sampled | TextureUsage::CopyDest |
                                TextureUsage::CopySource};
}

#if SPES_HAVE_RENDER_SHADERS

// Renders a ground plane and a cube occluder with a single shadow-casting sun, optionally with
// shadows disabled, and returns the HDR image.
std::vector<f32> renderShadowScene(Device& device, Allocator& allocator, const Mesh& ground, const Mesh& cube,
                                   bool shadowsEnabled) {
    const SamplerHandle sampler = require(
        device.createSampler({.addressU = AddressMode::ClampToEdge, .addressV = AddressMode::ClampToEdge}));
    const u32 samplerIndex = device.bindlessIndex(sampler);
    IblEnvironment env = require(buildIblEnvironment(
        device, {.kind = IblSource::Kind::UniformWhite, .intensity = 1.0f}, {}, allocator));
    MaterialData material{};
    material.baseColorFactor = Vec4(0.8f, 0.8f, 0.8f, 0.5f);
    material.emissiveFactorStrength = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    material.params = Vec4(0.0f, 0.9f, 1.0f, static_cast<f32>(samplerIndex));
    std::array<MaterialData, 1> materials{material};
    auto renderer = require(PbrRenderer::create(device, {.hdrFormat = Format::RGBA16Float,
                                                         .depthFormat = Format::D32Float,
                                                         .backbufferFormat = Format::RGBA8Unorm,
                                                         .materials = materials,
                                                         .samplerIndex = samplerIndex,
                                                         .skySamplerIndex = samplerIndex}));

    const TextureHandle shadowArray =
        require(device.createTexture({.width = 256,
                                      .height = 256,
                                      .arrayLayers = kShadowCascadeCount,
                                      .format = Format::D32Float,
                                      .usage = TextureUsage::DepthStencil | TextureUsage::Sampled}));
    const u32 shadowArrayIndex = device.bindlessIndex(shadowArray);
    REQUIRE(shadowArrayIndex != kInvalidBindlessIndex);

    Camera camera;
    camera.position = Vec3(0.0f, 10.0f, 8.0f);
    camera.pitch = -0.9f;
    ShadowSettings settings;
    settings.mapSize = 256;
    settings.shadowDistance = 40.0f;
    // Angled sun so the cube's shadow lands on the visible ground to its right (+X, +Z).
    const Vec3 lightDirection = normalize(Vec3(-0.6f, 0.75f, -0.3f));
    const FrameConstants frame =
        makeFrameConstants(camera.viewProjectionMatrix(1.0f), camera.position, lightDirection,
                           Vec3(1.0f, 1.0f, 1.0f), 3.0f, env, samplerIndex, samplerIndex,
                           0.0f /* no IBL: shadows affect all direct light */, 0.0f, TonemapOperator::ACES,
                           settings, camera.nearPlane, shadowArrayIndex, samplerIndex, shadowsEnabled, false);
    renderer->beginFrame(frame);

    const Mat4 groundModel = Mat4();
    const Mat4 cubeModel = translation(Vec3(0.0f, 0.9f, 0.0f)) * scaling(Vec3(1.8f, 1.8f, 1.8f));
    const usize readbackBytes = static_cast<usize>(kSize) * kSize * 8u;
    const BufferHandle readback = require(device.createBuffer(
        {.size = readbackBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    RenderGraph graph(device);
    graph.beginFrame();
    const GraphTexture shadowGraph =
        graph.importTexture("shadow_array", shadowArray, ResourceState::ShaderRead);
    const GraphTexture hdr = graph.createTexture("hdr", hdrDesc());
    const GraphTexture depth = graph.createTexture("depth", TextureDesc{.width = kSize,
                                                                        .height = kSize,
                                                                        .format = Format::D32Float,
                                                                        .usage = TextureUsage::DepthStencil});
    const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);
    for (u32 cascade = 0; cascade < kShadowCascadeCount; ++cascade) {
        graph.addPass(
            "shadow_cascade", [&](PassBuilder& pass) { pass.write(shadowGraph, ResourceState::DepthWrite); },
            [&, cascade](PassContext& context) {
                Mat4 lightViewProj;
                for (u32 c = 0; c < 4; ++c) {
                    lightViewProj.cols[c] = frame.cascadeViewProjCols[cascade][c];
                }
                renderer->beginShadowCascade(context.commands, shadowArray, cascade, lightViewProj);
                renderer->drawShadowMesh(context.commands, ground, groundModel);
                renderer->drawShadowMesh(context.commands, cube, cubeModel);
                renderer->endShadowCascade(context.commands);
            });
    }
    graph.addPass(
        "scene",
        [&](PassBuilder& pass) {
            pass.read(shadowGraph, ResourceState::ShaderRead);
            pass.write(hdr);
            pass.write(depth, ResourceState::DepthWrite);
        },
        [&](PassContext& context) {
            renderer->beginScene(context.commands, context.texture(hdr), context.texture(depth));
            renderer->drawSkybox(context.commands, env.environmentCube);
            renderer->drawMesh(context.commands, ground, 0, groundModel);
            renderer->drawMesh(context.commands, cube, 0, cubeModel);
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

    const std::vector<u8> bytes = readBytes(device, readback, readbackBytes);
    std::vector<f32> result(static_cast<usize>(kSize) * kSize * 3u);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            const Vec4 pixel = halfPixelAt(bytes, kSize, x, y);
            const usize i = (static_cast<usize>(y) * kSize + x) * 3u;
            result[i] = pixel.x;
            result[i + 1u] = pixel.y;
            result[i + 2u] = pixel.z;
        }
    }
    device.destroyBuffer(readback);
    device.destroyTexture(shadowArray);
    renderer.reset();
    destroyIblEnvironment(device, env);
    device.destroySampler(sampler);
    return result;
}

std::vector<u8> runBloomOrFxaa(Device& device, RenderGraph& graph, BufferHandle readback, usize bytes) {
    REQUIRE(graph.compile());
    runGraph(device, graph);
    device.invalidateBuffer(readback);
    const u8* mapped = static_cast<const u8*>(device.mapBuffer(readback));
    REQUIRE(mapped != nullptr);
    return std::vector<u8>(mapped, mapped + bytes);
}

#endif

}  // namespace

#if SPES_HAVE_RENDER_SHADERS
TEST_CASE("cascaded shadows: occluder darkens ground directly beneath it with zero validation errors") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    AllocatorResource resource(defaultAllocator());
    Mesh ground = require(uploadMesh(device, createPlaneMeshData(20.0f, resource), "shadow_ground"));
    Mesh cube = require(uploadMesh(device, createCubeMeshData(resource), "shadow_cube"));

    const std::vector<f32> lit = renderShadowScene(device, defaultAllocator(), ground, cube, false);
    const std::vector<f32> shadowed = renderShadowScene(device, defaultAllocator(), ground, cube, true);
    const auto rgb = [](const std::vector<f32>& image, u32 x, u32 y) {
        const usize i = (static_cast<usize>(y) * kSize + x) * 3u;
        return Vec3(image[i], image[i + 1u], image[i + 2u]);
    };
    // (39, 35) is ground inside the cube's shadow; (19, 32) is lit ground well away from it.
    const Vec3 centerLit = rgb(lit, 39u, 35u);
    const Vec3 centerShadow = rgb(shadowed, 39u, 35u);
    const Vec3 awayLit = rgb(lit, 19u, 32u);
    const Vec3 awayShadow = rgb(shadowed, 19u, 32u);
    CHECK(centerLit.x > 0.2f);
    CHECK(awayLit.x > 0.2f);
    CHECK(centerShadow.x < 0.25f * centerLit.x);
    CHECK(awayShadow.x > 0.75f * awayLit.x);

    destroyMesh(device, cube);
    destroyMesh(device, ground);
    CHECK(device.diagnosticErrorCount() == 0);
}

TEST_CASE("bloom: bright HDR pixel bleeds into neighbors, intensity 0 is a no-op") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    auto bloom = require(Bloom::create(device));
    const usize bytes = static_cast<usize>(kSize) * kSize * 4u;

    // One bright HDR texel surrounded by black.
    std::vector<u16> hdrPixels(static_cast<usize>(kSize) * kSize * 4u);
    for (u32 i = 0; i < kSize * kSize; ++i) {
        hdrPixels[i * 4u + 3u] = floatToHalf(1.0f);
    }
    constexpr u32 kBright = (kSize / 2u) * kSize + (kSize / 2u);
    constexpr f32 kBrightValue = 24.0f;
    const usize bright = static_cast<usize>(kBright) * 4u;
    hdrPixels[bright] = floatToHalf(kBrightValue);
    hdrPixels[bright + 1u] = floatToHalf(kBrightValue);
    hdrPixels[bright + 2u] = floatToHalf(kBrightValue);
    const TextureHandle hdr =
        require(uploadTexture(device, hdrPixels.data(), hdrPixels.size() * 2u, hdrDesc()));

    const auto renderComposite = [&](f32 intensity) {
        const BufferHandle readback = require(device.createBuffer(
            {.size = bytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));
        RenderGraph graph(device);
        graph.beginFrame();
        const GraphTexture hdrGraph = graph.importTexture("hdr", hdr, ResourceState::ShaderRead);
        const GraphTexture ldr = graph.createTexture("ldr", ldrDesc());
        const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);
        const BloomTargets targets = bloom->createTargets(graph, kSize, kSize, 3);
        graph.addPass(
            "bloom", [&](PassBuilder& pass) { bloom->setupPass(pass, targets, hdrGraph); },
            [&](PassContext& context) {
                bloom->execute(context, hdrGraph, targets,
                               BloomSettings{.threshold = 1.0f, .softKnee = 0.5f});
            });
        graph.addPass(
            "composite",
            [&](PassBuilder& pass) {
                pass.read(hdrGraph);
                pass.read(targets.result);
                pass.write(ldr);
            },
            [&](PassContext& context) {
                bloom->drawComposite(context.commands, context.texture(hdrGraph),
                                     context.texture(targets.result), context.texture(ldr),
                                     BloomSettings{.intensity = intensity}, 0.0f, TonemapOperator::ACES);
            });
        graph.addPass(
            "copy-out",
            [&](PassBuilder& pass) {
                pass.read(ldr, ResourceState::CopySource);
                pass.write(out, ResourceState::CopyDest);
            },
            [&](PassContext& context) {
                context.commands.copyTextureToBuffer(context.texture(ldr), context.buffer(out));
            });
        const std::vector<u8> pixels = runBloomOrFxaa(device, graph, readback, bytes);
        device.destroyBuffer(readback);
        return pixels;
    };

    const std::vector<u8> withBloom = renderComposite(1.0f);
    const std::vector<u8> withoutBloom = renderComposite(0.0f);
    const auto luma = [](const std::vector<u8>& image, u32 x, u32 y) {
        const Pixel p = pixelAt(image, kSize, x, y);
        return p.r;
    };
    CHECK(luma(withBloom, kSize / 2u, kSize / 2u + 2u) > luma(withoutBloom, kSize / 2u, kSize / 2u + 2u));
    CHECK(luma(withoutBloom, kSize / 2u, kSize / 2u + 2u) == 0);
    // intensity 0 must reproduce the tonemap reference on the bright pixel.
    const f32 expected =
        tonemapReference(Vec3(kBrightValue, kBrightValue, kBrightValue), 0.0f, TonemapOperator::ACES).x;
    CHECK(luma(withoutBloom, kSize / 2u, kSize / 2u) == doctest::Approx(expected * 255.0f).epsilon(0.02f));

    device.destroyTexture(hdr);
    bloom.reset();
    CHECK(device.diagnosticErrorCount() == 0);
}

TEST_CASE("FXAA: softens a high-contrast edge and leaves flat regions unchanged") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    auto fxaa = require(Fxaa::create(device, Format::RGBA8Unorm));
    const usize bytes = static_cast<usize>(kSize) * kSize * 4u;
    std::vector<u8> input(bytes, 0);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = kSize / 2u; x < kSize; ++x) {
            const usize i = (static_cast<usize>(y) * kSize + x) * 4u;
            input[i] = 255;
            input[i + 1u] = 255;
            input[i + 2u] = 255;
            input[i + 3u] = 255;
        }
    }
    const TextureHandle ldrIn = require(uploadTexture(device, input.data(), bytes, ldrDesc()));

    const auto renderFxaa = [&](bool enabled) {
        const BufferHandle readback = require(device.createBuffer(
            {.size = bytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));
        RenderGraph graph(device);
        graph.beginFrame();
        const GraphTexture ldrGraph = graph.importTexture("ldr_in", ldrIn, ResourceState::ShaderRead);
        const GraphTexture outTex = graph.createTexture("fxaa_out", ldrDesc());
        const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);
        graph.addPass(
            "fxaa",
            [&](PassBuilder& pass) {
                pass.read(ldrGraph);
                pass.write(outTex);
            },
            [&](PassContext& context) {
                fxaa->draw(context.commands, context.texture(ldrGraph), context.texture(outTex), kSize, kSize,
                           {.enabled = enabled});
            });
        graph.addPass(
            "copy-out",
            [&](PassBuilder& pass) {
                pass.read(outTex, ResourceState::CopySource);
                pass.write(out, ResourceState::CopyDest);
            },
            [&](PassContext& context) {
                context.commands.copyTextureToBuffer(context.texture(outTex), context.buffer(out));
            });
        const std::vector<u8> pixels = runBloomOrFxaa(device, graph, readback, bytes);
        device.destroyBuffer(readback);
        return pixels;
    };

    const std::vector<u8> smoothed = renderFxaa(true);
    const std::vector<u8> copied = renderFxaa(false);
    const Pixel edge = pixelAt(smoothed, kSize, kSize / 2u - 1u, kSize / 2u);
    const Pixel edgeCopy = pixelAt(copied, kSize, kSize / 2u - 1u, kSize / 2u);
    CHECK(edge.r > 0);
    CHECK(edge.r < 255);
    CHECK(edgeCopy.r == 0);
    CHECK(pixelAt(smoothed, kSize, 4u, 4u).r == 0);  // flat region unchanged

    device.destroyTexture(ldrIn);
    fxaa.reset();
    CHECK(device.diagnosticErrorCount() == 0);
}
#endif
