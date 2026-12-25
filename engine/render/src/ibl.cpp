#include "spes/render/ibl.h"

#include <algorithm>
#include <cstring>
#include <memory>

#include "spes/core/log.h"
#include "spes/render/pbr_types.h"
#include "spes/render/render_shaders.h"
#include "spes/render/upload.h"
#include "spes/rhi/types.h"

namespace spes::render {
namespace {

constexpr u32 kEnvCubeSize = 128;
constexpr u32 kIrradianceSize = 32;
constexpr u32 kPrefilterSize = 128;
constexpr u32 kPrefilterMips = 5;
constexpr u32 kBrdfLutSize = 256;
constexpr u32 kCosineSamples = 256;
constexpr u32 kPrefilterSamples = 128;
constexpr u32 kBrdfSamples = 256;

template <typename F> Result<void> runStage(rhi::Device& device, F&& record) {
    Result<std::unique_ptr<rhi::CommandList>> commandsResult = device.createCommandList();
    if (!commandsResult) {
        return commandsResult.error();
    }
    std::unique_ptr<rhi::CommandList> commands = std::move(commandsResult.value());
    commands->begin();
    record(*commands);
    Result<void> ended = commands->end();
    if (ended) {
        ended = device.submit(*commands);
    }
    return ended;
}

Result<rhi::PipelineHandle> makeFullscreenPipeline(rhi::Device& device, rhi::ShaderHandle shader,
                                                   const char* fragmentEntry, rhi::Format format,
                                                   const char* debugName) {
    rhi::GraphicsPipelineDesc desc;
    desc.vertexShader = shader;
    desc.vertexEntry = "vsFullscreen";
    desc.fragmentShader = shader;
    desc.fragmentEntry = fragmentEntry;
    desc.cullMode = rhi::CullMode::None;
    desc.colorFormats[0] = format;
    desc.colorFormatCount = 1;
    desc.pushConstantBytes = sizeof(IblPushConstants);
    desc.debugName = debugName;
    return device.createGraphicsPipeline(desc);
}

void drawCubeFaces(rhi::CommandList& commands, rhi::PipelineHandle pipeline, rhi::TextureHandle target,
                   u32 mipLevel, const IblPushConstants& constants) {
    commands.bindPipeline(pipeline);
    for (u32 face = 0; face < 6; ++face) {
        IblPushConstants pc = constants;
        pc.face = face;
        commands.setPushConstants(&pc, sizeof(pc));
        rhi::RenderPassDesc pass;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments[0].texture = target;
        pass.colorAttachments[0].mipLevel = mipLevel;
        pass.colorAttachments[0].arrayLayer = face;
        pass.colorAttachments[0].loadOp = rhi::LoadOp::Clear;
        commands.beginRendering(pass);
        commands.draw(3, 1, 0, 0);
        commands.endRendering();
    }
}

}  // namespace

Result<rhi::TextureHandle> buildBrdfLut(rhi::Device& device, Allocator& allocator) {
    (void)allocator;
    const Result<rhi::ShaderHandle> shader = loadRenderShader(device, "ibl", "ibl_shader");
    if (!shader) {
        return shader.error();
    }
    const Result<rhi::PipelineHandle> pipeline =
        makeFullscreenPipeline(device, shader.value(), "fsBrdfLut", rhi::Format::RG16Float, "brdf_lut");
    if (!pipeline) {
        device.destroyShader(shader.value());
        return pipeline.error();
    }
    const Result<rhi::TextureHandle> lut =
        device.createTexture({.width = kBrdfLutSize,
                              .height = kBrdfLutSize,
                              .format = rhi::Format::RG16Float,
                              .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::Sampled |
                                       rhi::TextureUsage::CopySource,
                              .debugName = "brdf_lut"});
    if (!lut) {
        device.destroyPipeline(pipeline.value());
        device.destroyShader(shader.value());
        return lut.error();
    }
    const u32 lutIndex = device.bindlessIndex(lut.value());
    if (lutIndex == rhi::kInvalidBindlessIndex) {
        device.destroyTexture(lut.value());
        device.destroyPipeline(pipeline.value());
        device.destroyShader(shader.value());
        return makeError(ErrorCode::OutOfRange, "BRDF LUT has no bindless index");
    }
    IblPushConstants pc{};
    pc.sampleCount = kBrdfSamples;
    const Result<void> recorded = runStage(device, [&](rhi::CommandList& commands) {
        commands.transition(lut.value(), rhi::ResourceState::RenderTarget);
        commands.bindPipeline(pipeline.value());
        commands.setPushConstants(&pc, sizeof(pc));
        rhi::RenderPassDesc pass;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments[0].texture = lut.value();
        commands.beginRendering(pass);
        commands.draw(3, 1, 0, 0);
        commands.endRendering();
        commands.transition(lut.value(), rhi::ResourceState::ShaderRead);
    });
    device.destroyPipeline(pipeline.value());
    device.destroyShader(shader.value());
    if (!recorded) {
        device.destroyTexture(lut.value());
        return recorded.error();
    }
    return lut.value();
}

Result<IblEnvironment> buildIblEnvironment(rhi::Device& device, const IblSource& source,
                                           rhi::TextureHandle brdfLut, Allocator& allocator) {
    (void)allocator;
    IblEnvironment env;
    if (source.kind == IblSource::Kind::EquirectHdr &&
        (source.pixels == nullptr || source.width == 0 || source.height == 0 || source.width > 8192 ||
         source.height > 4096)) {
        return makeError(ErrorCode::InvalidArgument, "invalid equirectangular HDR source");
    }
    if (source.kind != IblSource::Kind::EquirectHdr && source.kind != IblSource::Kind::UniformWhite &&
        source.kind != IblSource::Kind::ProceduralSky) {
        return makeError(ErrorCode::InvalidArgument, "unknown IBL source kind");
    }

    rhi::TextureHandle equirectTexture;
    if (source.kind == IblSource::Kind::EquirectHdr) {
        const usize bytes = static_cast<usize>(source.width) * source.height * sizeof(Vec4);
        Result<rhi::TextureHandle> uploaded = uploadTexture(device, source.pixels, bytes,
                                                            {.width = source.width,
                                                             .height = source.height,
                                                             .format = rhi::Format::RGBA32Float,
                                                             .usage = rhi::TextureUsage::Sampled,
                                                             .debugName = "equirect_hdr"});
        if (!uploaded) {
            return uploaded.error();
        }
        equirectTexture = uploaded.value();
    }

    const Result<rhi::SamplerHandle> sampler = device.createSampler(
        {.minFilter = rhi::Filter::Linear,
         .magFilter = rhi::Filter::Linear,
         .addressU = source.kind == IblSource::Kind::EquirectHdr ? rhi::AddressMode::Repeat
                                                                 : rhi::AddressMode::ClampToEdge,
         .addressV = rhi::AddressMode::ClampToEdge,
         .debugName = "ibl_sampler"});
    if (!sampler) {
        device.destroyTexture(equirectTexture);
        return sampler.error();
    }
    const u32 samplerIndex = device.bindlessIndex(sampler.value());
    const u32 equirectIndex = equirectTexture.isValid() ? device.bindlessIndex(equirectTexture) : 0;
    if (samplerIndex == rhi::kInvalidBindlessIndex ||
        (equirectTexture.isValid() && equirectIndex == rhi::kInvalidBindlessIndex)) {
        device.destroySampler(sampler.value());
        device.destroyTexture(equirectTexture);
        return makeError(ErrorCode::OutOfRange, "IBL source has no bindless index");
    }

    const Result<rhi::ShaderHandle> shader = loadRenderShader(device, "ibl", "ibl_shader");
    if (!shader) {
        device.destroySampler(sampler.value());
        device.destroyTexture(equirectTexture);
        return shader.error();
    }
    const char* sourceEntry = source.kind == IblSource::Kind::EquirectHdr ? "fsEquirectToCube" : "fsSkyCube";
    const Result<rhi::PipelineHandle> sourcePipeline =
        makeFullscreenPipeline(device, shader.value(), sourceEntry, rhi::Format::RGBA16Float, "ibl_source");
    const Result<rhi::PipelineHandle> irradiancePipeline =
        sourcePipeline ? makeFullscreenPipeline(device, shader.value(), "fsIrradiance",
                                                rhi::Format::RGBA16Float, "ibl_irradiance")
                       : sourcePipeline;
    const Result<rhi::PipelineHandle> prefilterPipeline =
        irradiancePipeline ? makeFullscreenPipeline(device, shader.value(), "fsPrefilter",
                                                    rhi::Format::RGBA16Float, "ibl_prefilter")
                           : irradiancePipeline;
    if (!prefilterPipeline) {
        if (sourcePipeline)
            device.destroyPipeline(sourcePipeline.value());
        if (irradiancePipeline)
            device.destroyPipeline(irradiancePipeline.value());
        device.destroyShader(shader.value());
        device.destroySampler(sampler.value());
        device.destroyTexture(equirectTexture);
        return prefilterPipeline.error();
    }

    const Result<rhi::TextureHandle> environmentCube =
        device.createTexture({.width = kEnvCubeSize,
                              .height = kEnvCubeSize,
                              .mipLevels = rhi::fullMipLevels(kEnvCubeSize, kEnvCubeSize),
                              .arrayLayers = 6,
                              .cube = true,
                              .format = rhi::Format::RGBA16Float,
                              .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::Sampled |
                                       rhi::TextureUsage::CopySource | rhi::TextureUsage::CopyDest,
                              .debugName = "ibl_environment_cube"});
    const Result<rhi::TextureHandle> irradianceCube =
        environmentCube
            ? device.createTexture({.width = kIrradianceSize,
                                    .height = kIrradianceSize,
                                    .arrayLayers = 6,
                                    .cube = true,
                                    .format = rhi::Format::RGBA16Float,
                                    .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::Sampled,
                                    .debugName = "ibl_irradiance_cube"})
            : environmentCube;
    const Result<rhi::TextureHandle> prefilteredCube =
        irradianceCube
            ? device.createTexture({.width = kPrefilterSize,
                                    .height = kPrefilterSize,
                                    .mipLevels = kPrefilterMips,
                                    .arrayLayers = 6,
                                    .cube = true,
                                    .format = rhi::Format::RGBA16Float,
                                    .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::Sampled,
                                    .debugName = "ibl_prefiltered_cube"})
            : irradianceCube;
    if (!prefilteredCube) {
        if (environmentCube)
            device.destroyTexture(environmentCube.value());
        if (irradianceCube)
            device.destroyTexture(irradianceCube.value());
        device.destroyPipeline(sourcePipeline.value());
        device.destroyPipeline(irradiancePipeline.value());
        device.destroyPipeline(prefilterPipeline.value());
        device.destroyShader(shader.value());
        device.destroySampler(sampler.value());
        device.destroyTexture(equirectTexture);
        return prefilteredCube.error();
    }

    const u32 environmentIndex = device.bindlessIndex(environmentCube.value());
    const u32 irradianceIndex = device.bindlessIndex(irradianceCube.value());
    const u32 prefilteredIndex = device.bindlessIndex(prefilteredCube.value());
    if (environmentIndex == rhi::kInvalidBindlessIndex || irradianceIndex == rhi::kInvalidBindlessIndex ||
        prefilteredIndex == rhi::kInvalidBindlessIndex) {
        device.destroyTexture(environmentCube.value());
        device.destroyTexture(irradianceCube.value());
        device.destroyTexture(prefilteredCube.value());
        device.destroyPipeline(sourcePipeline.value());
        device.destroyPipeline(irradiancePipeline.value());
        device.destroyPipeline(prefilterPipeline.value());
        device.destroyShader(shader.value());
        device.destroySampler(sampler.value());
        device.destroyTexture(equirectTexture);
        return makeError(ErrorCode::OutOfRange, "IBL cube has no bindless index");
    }

    // 1) Environment cube: six faces from the procedural sky / uniform white / equirectangular HDR.
    IblPushConstants pc{};
    pc.sourceIndex = equirectIndex;
    pc.samplerIndex = samplerIndex;
    pc.mode = source.kind == IblSource::Kind::UniformWhite
                  ? 0u
                  : (source.kind == IblSource::Kind::ProceduralSky ? 1u : 2u);
    pc.intensity = source.intensity;
    Result<void> result = runStage(device, [&](rhi::CommandList& commands) {
        commands.transition(environmentCube.value(), rhi::ResourceState::RenderTarget);
        drawCubeFaces(commands, sourcePipeline.value(), environmentCube.value(), 0, pc);
        commands.transition(environmentCube.value(), rhi::ResourceState::CopyDest);
        commands.generateMips(environmentCube.value());  // leaves the whole cube in ShaderRead
    });

    // 2) Diffuse irradiance cube: cosine-weighted convolution of the environment cube.
    if (result) {
        IblPushConstants irradiancePc{};
        irradiancePc.sourceIndex = environmentIndex;
        irradiancePc.samplerIndex = samplerIndex;
        irradiancePc.sampleCount = kCosineSamples;
        result = runStage(device, [&](rhi::CommandList& commands) {
            commands.transition(irradianceCube.value(), rhi::ResourceState::RenderTarget);
            drawCubeFaces(commands, irradiancePipeline.value(), irradianceCube.value(), 0, irradiancePc);
            commands.transition(irradianceCube.value(), rhi::ResourceState::ShaderRead);
        });
    }

    // 3) Prefiltered specular cube: one GGX importance-sampled roughness per mip.
    if (result) {
        for (u32 mip = 0; result && mip < kPrefilterMips; ++mip) {
            IblPushConstants prefilterPc{};
            prefilterPc.sourceIndex = environmentIndex;
            prefilterPc.samplerIndex = samplerIndex;
            prefilterPc.roughness = static_cast<f32>(mip) / static_cast<f32>(kPrefilterMips - 1u);
            prefilterPc.sampleCount = kPrefilterSamples;
            result = runStage(device, [&](rhi::CommandList& commands) {
                commands.transition(prefilteredCube.value(), rhi::ResourceState::RenderTarget);
                drawCubeFaces(commands, prefilterPipeline.value(), prefilteredCube.value(), mip, prefilterPc);
                commands.transition(prefilteredCube.value(), rhi::ResourceState::ShaderRead);
            });
        }
    }

    device.destroyPipeline(sourcePipeline.value());
    device.destroyPipeline(irradiancePipeline.value());
    device.destroyPipeline(prefilterPipeline.value());
    device.destroyShader(shader.value());
    device.destroySampler(sampler.value());
    device.destroyTexture(equirectTexture);

    if (!result) {
        device.destroyTexture(environmentCube.value());
        device.destroyTexture(irradianceCube.value());
        device.destroyTexture(prefilteredCube.value());
        return result.error();
    }

    if (brdfLut.isValid()) {
        env.brdfLut = brdfLut;
        env.ownsBrdfLut = false;
        env.brdfLutIndex = device.bindlessIndex(brdfLut);
        if (env.brdfLutIndex == rhi::kInvalidBindlessIndex) {
            SPES_LOG_WARN("render", "BRDF LUT has no bindless index");
        }
    } else {
        const Result<rhi::TextureHandle> generated = buildBrdfLut(device, allocator);
        if (!generated) {
            device.destroyTexture(environmentCube.value());
            device.destroyTexture(irradianceCube.value());
            device.destroyTexture(prefilteredCube.value());
            return generated.error();
        }
        env.brdfLut = generated.value();
        env.ownsBrdfLut = true;
        env.brdfLutIndex = device.bindlessIndex(generated.value());
    }

    env.environmentCube = environmentCube.value();
    env.irradianceCube = irradianceCube.value();
    env.prefilteredCube = prefilteredCube.value();
    env.environmentIndex = environmentIndex;
    env.irradianceIndex = irradianceIndex;
    env.prefilteredIndex = prefilteredIndex;
    env.prefilteredMipCount = kPrefilterMips;
    return env;
}

void destroyIblEnvironment(rhi::Device& device, IblEnvironment& environment) {
    device.destroyTexture(environment.environmentCube);
    device.destroyTexture(environment.irradianceCube);
    device.destroyTexture(environment.prefilteredCube);
    if (environment.ownsBrdfLut) {
        device.destroyTexture(environment.brdfLut);
    }
    environment = IblEnvironment{};
}

}  // namespace spes::render
