#include <doctest.h>

#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "gpu_test_support.h"
#include "spes/render/camera.h"
#include "spes/render/ibl.h"
#include "spes/render/mesh.h"
#include "spes/render/pbr_renderer.h"
#include "spes/render/pbr_types.h"
#include "spes/render/render_graph.h"
#include "spes/render/upload.h"

#ifndef SPES_HAVE_RENDER_SHADERS
#define SPES_HAVE_RENDER_SHADERS 0
#endif
#ifndef SPES_HAVE_TEST_SHADERS
#define SPES_HAVE_TEST_SHADERS 0
#endif

using namespace spes;
using namespace spes::gpu_test;
using namespace spes::rhi;
using namespace spes::render;

namespace {

constexpr u32 kTargetSize = 64;

struct CubeSamplePushConstants {
    Vec4 direction;
    u32 cubeIndex;
    u32 samplerIndex;
    u32 pad[2] = {0, 0};
};
static_assert(sizeof(CubeSamplePushConstants) == 32, "unexpected cube sample push constant size");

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

u16 halfAt(const std::vector<u8>& bytes, usize i) {
    return static_cast<u16>(static_cast<u16>(bytes[i]) | (static_cast<u16>(bytes[i + 1]) << 8u));
}

// Reads one RGBA16F texel from a readback buffer that received copyTextureToBuffer().
Vec4 halfPixelAt(const std::vector<u8>& bytes, u32 width, u32 x, u32 y) {
    const usize i = (static_cast<usize>(y) * width + x) * 8;
    return Vec4(halfToFloat(halfAt(bytes, i)), halfToFloat(halfAt(bytes, i + 2)),
                halfToFloat(halfAt(bytes, i + 4)), halfToFloat(halfAt(bytes, i + 6)));
}

TextureDesc hdrTargetDesc(u32 size = kTargetSize) {
    return TextureDesc{.width = size,
                       .height = size,
                       .format = Format::RGBA16Float,
                       .usage =
                           TextureUsage::RenderTarget | TextureUsage::Sampled | TextureUsage::CopySource};
}

#if SPES_HAVE_RENDER_SHADERS
// Renders a unit sphere with `roughness` into an HDR target and reads back its center texel.
Vec3 renderWhiteFurnaceCenter(Device& device, Allocator& allocator, TextureHandle brdfLut,
                              SamplerHandle sampler, const Mesh& sphere, f32 roughness) {
    const u32 samplerIndex = device.bindlessIndex(sampler);
    REQUIRE(samplerIndex != kInvalidBindlessIndex);
    const IblSource source{.kind = IblSource::Kind::UniformWhite, .intensity = 1.0f};
    IblEnvironment env = require(buildIblEnvironment(device, source, brdfLut, allocator));

    MaterialData material{};
    material.baseColorFactor = Vec4(1.0f, 1.0f, 1.0f, 0.5f);
    material.emissiveFactorStrength = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    material.params = Vec4(0.0f, roughness, 1.0f, static_cast<f32>(samplerIndex));
    std::array<MaterialData, 1> materials{material};
    auto renderer = require(PbrRenderer::create(device, {.hdrFormat = Format::RGBA16Float,
                                                         .depthFormat = Format::D32Float,
                                                         .backbufferFormat = Format::RGBA8Unorm,
                                                         .materials = materials,
                                                         .samplerIndex = samplerIndex,
                                                         .skySamplerIndex = samplerIndex}));

    const render::Camera camera;  // at (0, 0, 3) looking down -Z
    const FrameConstants frame = makeFrameConstants(
        camera.viewProjectionMatrix(1.0f), camera.position, Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, 0.0f),
        0.0f, env, samplerIndex, samplerIndex, 1.0f, 0.0f, TonemapOperator::ACES);
    renderer->beginFrame(frame);

    const usize readbackBytes = static_cast<usize>(kTargetSize) * kTargetSize * 8;
    const BufferHandle readback = require(device.createBuffer(
        {.size = readbackBytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    RenderGraph graph(device);
    graph.beginFrame();
    const GraphTexture hdr = graph.createTexture("hdr", hdrTargetDesc());
    const GraphTexture depth = graph.createTexture("depth", TextureDesc{.width = kTargetSize,
                                                                        .height = kTargetSize,
                                                                        .format = Format::D32Float,
                                                                        .usage = TextureUsage::DepthStencil});
    const GraphBuffer out = graph.importBuffer("readback", readback, ResourceState::CopyDest);
    graph.addPass(
        "scene",
        [&](PassBuilder& pass) {
            pass.write(hdr);
            pass.write(depth, ResourceState::DepthWrite);
        },
        [&](PassContext& context) {
            renderer->beginScene(context.commands, context.texture(hdr), context.texture(depth));
            renderer->drawMesh(context.commands, sphere, 0, Mat4());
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

    const std::vector<u8> pixels = readBytes(device, readback, readbackBytes);
    const Vec4 center = halfPixelAt(pixels, kTargetSize, kTargetSize / 2u, kTargetSize / 2u);
    device.destroyBuffer(readback);
    renderer.reset();
    destroyIblEnvironment(device, env);
    return center.xyz();
}
#endif

}  // namespace

#if SPES_HAVE_RENDER_SHADERS
TEST_CASE("white furnace: a dielectric in uniform white IBL conserves energy at two roughnesses") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    Allocator& allocator = defaultAllocator();
    const TextureHandle brdfLut = require(buildBrdfLut(device, allocator));
    const SamplerHandle sampler = require(
        device.createSampler({.addressU = AddressMode::ClampToEdge, .addressV = AddressMode::ClampToEdge}));
    AllocatorResource resource(allocator);
    const MeshData sphereData = createSphereMeshData(1.0f, 48, 32, resource);
    Mesh sphere = require(uploadMesh(device, sphereData, "white_furnace_sphere"));

    for (const f32 roughness : {0.3f, 0.8f}) {
        const Vec3 center = renderWhiteFurnaceCenter(device, allocator, brdfLut, sampler, sphere, roughness);
        CHECK(center.x == doctest::Approx(1.0f).epsilon(0.08f));
        CHECK(center.y == doctest::Approx(1.0f).epsilon(0.08f));
        CHECK(center.z == doctest::Approx(1.0f).epsilon(0.08f));
    }

    destroyMesh(device, sphere);
    device.destroySampler(sampler);
    device.destroyTexture(brdfLut);
    CHECK(device.diagnosticErrorCount() == 0);
}

TEST_CASE("BRDF integration LUT has sane endpoints and stays in [0, 1]") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    const TextureHandle lut = require(buildBrdfLut(device));
    constexpr u32 kLutSize = 256;
    const usize bytes = static_cast<usize>(kLutSize) * kLutSize * 4;  // RG16F
    const BufferHandle readback = require(
        device.createBuffer({.size = bytes, .usage = BufferUsage::CopyDest, .memory = MemoryType::Readback}));

    std::unique_ptr<CommandList> commands = require(device.createCommandList());
    commands->begin();
    commands->transition(lut, ResourceState::CopySource);
    commands->transition(readback, ResourceState::CopyDest);
    commands->copyTextureToBuffer(lut, readback);
    commands->transition(lut, ResourceState::ShaderRead);
    REQUIRE(commands->end());
    REQUIRE(device.submit(*commands));

    const std::vector<u8> pixels = readBytes(device, readback, bytes);
    const auto entry = [&](u32 x, u32 y) {
        const usize i = (static_cast<usize>(y) * kLutSize + x) * 4;
        return std::pair<f32, f32>(halfToFloat(halfAt(pixels, i)), halfToFloat(halfAt(pixels, i + 2)));
    };
    bool foundSmoothEndpoint = false;
    for (const u32 y : {0u, kLutSize - 1u}) {
        const auto [scale, bias] = entry(kLutSize - 1u, y);
        if (std::abs(scale - 1.0f) < 0.05f && bias < 0.05f) {
            foundSmoothEndpoint = true;
        }
    }
    CHECK(foundSmoothEndpoint);
    for (const u32 y : {0u, 64u, 128u, 192u, kLutSize - 1u}) {
        for (const u32 x : {0u, 64u, 128u, 192u, kLutSize - 1u}) {
            const auto [scale, bias] = entry(x, y);
            CHECK(scale >= 0.0f);
            CHECK(scale <= 1.0f);
            CHECK(bias >= 0.0f);
            CHECK(bias <= 1.0f);
        }
    }

    device.destroyBuffer(readback);
    device.destroyTexture(lut);
    CHECK(device.diagnosticErrorCount() == 0);
}

#if SPES_HAVE_TEST_SHADERS
TEST_CASE("an equirectangular HDR source converts to a cube with matching directions") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    Allocator& allocator = defaultAllocator();
    const TextureHandle brdfLut = require(buildBrdfLut(device, allocator));
    const SamplerHandle sampler = require(
        device.createSampler({.addressU = AddressMode::Repeat, .addressV = AddressMode::ClampToEdge}));
    const u32 samplerIndex = device.bindlessIndex(sampler);
    REQUIRE(samplerIndex != kInvalidBindlessIndex);

    // Color encodes the direction of each equirectangular texel:
    // u = atan2(d.z, d.x)/(2*pi) + 0.5, v = acos(d.y)/pi.
    constexpr u32 kEquirectWidth = 64;
    constexpr u32 kEquirectHeight = 32;
    std::vector<Vec4> equirect(static_cast<usize>(kEquirectWidth) * kEquirectHeight);
    for (u32 y = 0; y < kEquirectHeight; ++y) {
        const f32 theta = kPi * (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kEquirectHeight);
        for (u32 x = 0; x < kEquirectWidth; ++x) {
            const f32 phi = kTwoPi * (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kEquirectWidth) - kPi;
            const Vec3 d(std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi));
            equirect[static_cast<usize>(y) * kEquirectWidth + x] =
                Vec4(0.5f + 0.5f * d.x, 0.5f + 0.5f * d.y, 0.5f + 0.5f * d.z, 1.0f);
        }
    }
    const IblSource source{.kind = IblSource::Kind::EquirectHdr,
                           .intensity = 1.0f,
                           .width = kEquirectWidth,
                           .height = kEquirectHeight,
                           .pixels = equirect.data()};
    IblEnvironment env = require(buildIblEnvironment(device, source, brdfLut, allocator));

    const std::string path = std::string(SPES_GPU_TEST_SHADER_DIR) + "/cube_sample.spv";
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
    pipelineDesc.vertexEntry = "vsFullscreen";
    pipelineDesc.fragmentShader = shader;
    pipelineDesc.fragmentEntry = "fsSampleDirection";
    pipelineDesc.cullMode = CullMode::None;
    pipelineDesc.colorFormats[0] = Format::RGBA8Unorm;
    pipelineDesc.colorFormatCount = 1;
    pipelineDesc.pushConstantBytes = sizeof(CubeSamplePushConstants);
    const PipelineHandle pipeline = require(device.createGraphicsPipeline(pipelineDesc));

    constexpr u32 kProbeSize = 8;
    const TextureHandle target =
        require(device.createTexture({.width = kProbeSize,
                                      .height = kProbeSize,
                                      .format = Format::RGBA8Unorm,
                                      .usage = TextureUsage::RenderTarget | TextureUsage::CopySource}));
    const BufferHandle readback =
        require(device.createBuffer({.size = static_cast<usize>(kProbeSize) * kProbeSize * 4,
                                     .usage = BufferUsage::CopyDest,
                                     .memory = MemoryType::Readback}));

    const std::array<Vec3, 7> directions{Vec3(1.0f, 0.0f, 0.0f),           Vec3(-1.0f, 0.0f, 0.0f),
                                         Vec3(0.0f, 1.0f, 0.0f),           Vec3(0.0f, -1.0f, 0.0f),
                                         Vec3(0.0f, 0.0f, 1.0f),           Vec3(0.0f, 0.0f, -1.0f),
                                         normalize(Vec3(1.0f, 1.0f, 1.0f))};
    for (const Vec3& direction : directions) {
        std::unique_ptr<CommandList> commands = require(device.createCommandList());
        commands->begin();
        commands->transition(target, ResourceState::RenderTarget);
        commands->bindPipeline(pipeline);
        const CubeSamplePushConstants pc{.direction = Vec4(direction, 0.0f),
                                         .cubeIndex = env.environmentIndex,
                                         .samplerIndex = samplerIndex};
        commands->setPushConstants(&pc, sizeof(pc));
        RenderPassDesc pass;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments[0].texture = target;
        commands->beginRendering(pass);
        commands->draw(3, 1, 0, 0);
        commands->endRendering();
        commands->transition(target, ResourceState::CopySource);
        commands->transition(readback, ResourceState::CopyDest);
        commands->copyTextureToBuffer(target, readback);
        REQUIRE(commands->end());
        REQUIRE(device.submit(*commands));

        const std::vector<u8> pixels =
            readBytes(device, readback, static_cast<usize>(kProbeSize) * kProbeSize * 4);
        const Pixel p = pixelAt(pixels, kProbeSize, kProbeSize / 2u, kProbeSize / 2u);
        const Vec3 expected(0.5f + 0.5f * direction.x, 0.5f + 0.5f * direction.y, 0.5f + 0.5f * direction.z);
        CHECK(std::abs(static_cast<f32>(p.r) / 255.0f - expected.x) <= 0.04f);
        CHECK(std::abs(static_cast<f32>(p.g) / 255.0f - expected.y) <= 0.04f);
        CHECK(std::abs(static_cast<f32>(p.b) / 255.0f - expected.z) <= 0.04f);
    }

    device.destroyBuffer(readback);
    device.destroyTexture(target);
    device.destroyPipeline(pipeline);
    device.destroyShader(shader);
    destroyIblEnvironment(device, env);
    device.destroySampler(sampler);
    device.destroyTexture(brdfLut);
    CHECK(device.diagnosticErrorCount() == 0);
}
#endif

TEST_CASE("the tonemap pass matches the CPU reference for ACES and Reinhard") {
    GpuFixture gpu;
    if (gpu.skipped) {
        return;
    }
    Device& device = *gpu.device;
    const SamplerHandle sampler = require(
        device.createSampler({.addressU = AddressMode::ClampToEdge, .addressV = AddressMode::ClampToEdge}));
    const u32 samplerIndex = device.bindlessIndex(sampler);
    REQUIRE(samplerIndex != kInvalidBindlessIndex);
    auto renderer = require(PbrRenderer::create(
        device, {.hdrFormat = Format::RGBA16Float,
                 .depthFormat = Format::D32Float,
                 .backbufferFormat = Format::RGBA8Unorm,  // linear readback for reference comparison
                 .materials = {},
                 .samplerIndex = samplerIndex,
                 .skySamplerIndex = samplerIndex}));

    constexpr u32 kSize = 32;
    const TextureHandle hdr = require(device.createTexture(hdrTargetDesc(kSize)));
    const TextureHandle backbuffer =
        require(device.createTexture({.width = kSize,
                                      .height = kSize,
                                      .format = Format::RGBA8Unorm,
                                      .usage = TextureUsage::RenderTarget | TextureUsage::CopySource}));
    const BufferHandle readback = require(device.createBuffer({.size = static_cast<usize>(kSize) * kSize * 4,
                                                               .usage = BufferUsage::CopyDest,
                                                               .memory = MemoryType::Readback}));

    const Vec3 constantHdr(0.8f, 0.5f, 1.5f);
    for (const auto& [exposureEV, op] : {std::pair<f32, TonemapOperator>{0.0f, TonemapOperator::ACES},
                                         std::pair<f32, TonemapOperator>{1.0f, TonemapOperator::ACES},
                                         std::pair<f32, TonemapOperator>{0.0f, TonemapOperator::Reinhard}}) {
        FrameConstants frame{};
        frame.renderParams = Vec4(exposureEV, static_cast<f32>(op), 0.0f, 0.0f);
        renderer->beginFrame(frame);

        std::unique_ptr<CommandList> commands = require(device.createCommandList());
        commands->begin();
        commands->transition(hdr, ResourceState::RenderTarget);
        RenderPassDesc clearPass;
        clearPass.colorAttachmentCount = 1;
        clearPass.colorAttachments[0].texture = hdr;
        clearPass.colorAttachments[0].clearValue[0] = constantHdr.x;
        clearPass.colorAttachments[0].clearValue[1] = constantHdr.y;
        clearPass.colorAttachments[0].clearValue[2] = constantHdr.z;
        commands->beginRendering(clearPass);
        commands->endRendering();
        commands->transition(hdr, ResourceState::ShaderRead);
        commands->transition(backbuffer, ResourceState::RenderTarget);
        renderer->drawTonemap(*commands, hdr, backbuffer);
        commands->transition(backbuffer, ResourceState::CopySource);
        commands->transition(readback, ResourceState::CopyDest);
        commands->copyTextureToBuffer(backbuffer, readback);
        REQUIRE(commands->end());
        REQUIRE(device.submit(*commands));

        const std::vector<u8> pixels = readBytes(device, readback, static_cast<usize>(kSize) * kSize * 4);
        const Pixel p = pixelAt(pixels, kSize, kSize / 2u, kSize / 2u);
        const Vec3 expected = tonemapReference(constantHdr, exposureEV, op);
        CHECK(std::abs(static_cast<f32>(p.r) / 255.0f - expected.x) <= 0.008f);
        CHECK(std::abs(static_cast<f32>(p.g) / 255.0f - expected.y) <= 0.008f);
        CHECK(std::abs(static_cast<f32>(p.b) / 255.0f - expected.z) <= 0.008f);
    }

    device.destroyBuffer(readback);
    device.destroyTexture(backbuffer);
    device.destroyTexture(hdr);
    renderer.reset();
    device.destroySampler(sampler);
    CHECK(device.diagnosticErrorCount() == 0);
}
#else
TEST_CASE("PBR GPU tests require Slang-compiled render shaders") {
    MESSAGE("skipped: render shaders were not compiled (no slangc)");
}
#endif
