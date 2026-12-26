#include "spes/render/bloom.h"

#include <algorithm>
#include <cmath>

#include "spes/core/assert.h"
#include "spes/core/memory.h"
#include "spes/render/render_shaders.h"

namespace spes::render {

f32 bloomThresholdWeight(f32 luminance, f32 threshold, f32 knee) {
    if (luminance <= 0.0f) {
        return 0.0f;
    }
    if (knee <= 0.0f) {
        return luminance > threshold ? 1.0f : 0.0f;
    }
    if (luminance >= threshold + knee) {
        return 1.0f;
    }
    const f32 soft = std::clamp(luminance - threshold + knee, 0.0f, 2.0f * knee);
    const f32 kneeWeight = soft * soft / (4.0f * knee);
    return std::min(std::max(kneeWeight, luminance - threshold) / luminance, 1.0f);
}

void BloomDeleter::operator()(Bloom* ptr) const {
    destroy(defaultAllocator(), ptr);
}

Result<BloomPtr> Bloom::create(rhi::Device& device, rhi::Format format, rhi::Format ldrFormat) {
    BloomPtr bloom(spes::create<Bloom>(defaultAllocator(), device, format), BloomDeleter{});
    if (!bloom) {
        return makeError(ErrorCode::OutOfMemory, "could not allocate the bloom pass");
    }
    Result<rhi::ShaderHandle> shader = loadRenderShader(device, "bloom", "bloom_shader");
    if (!shader) {
        return shader.error();
    }
    bloom->m_shader = shader.value();

    Result<rhi::SamplerHandle> sampler = device.createSampler({.addressU = rhi::AddressMode::ClampToEdge,
                                                               .addressV = rhi::AddressMode::ClampToEdge,
                                                               .debugName = "bloom_clamp"});
    if (!sampler) {
        return sampler.error();
    }
    bloom->m_sampler = sampler.value();

    auto makePipeline = [&](const char* entry, rhi::Format colorFormat, const char* name) {
        rhi::GraphicsPipelineDesc desc;
        desc.vertexShader = bloom->m_shader;
        desc.vertexEntry = "vsFullscreen";
        desc.fragmentShader = bloom->m_shader;
        desc.fragmentEntry = entry;
        desc.cullMode = rhi::CullMode::None;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.colorFormats[0] = colorFormat;
        desc.colorFormatCount = 1;
        desc.pushConstantBytes = sizeof(BloomPushConstants);
        desc.debugName = name;
        return device.createGraphicsPipeline(desc);
    };
    Result<rhi::PipelineHandle> prefilter = makePipeline("fsPrefilter", format, "bloom_prefilter");
    if (!prefilter)
        return prefilter.error();
    Result<rhi::PipelineHandle> downsample = makePipeline("fsDownsample", format, "bloom_downsample");
    if (!downsample)
        return downsample.error();
    Result<rhi::PipelineHandle> upsample = makePipeline("fsUpsample", format, "bloom_upsample");
    if (!upsample)
        return upsample.error();
    Result<rhi::PipelineHandle> composite = makePipeline("fsComposite", ldrFormat, "bloom_composite");
    if (!composite)
        return composite.error();
    bloom->m_prefilterPipeline = prefilter.value();
    bloom->m_downsamplePipeline = downsample.value();
    bloom->m_upsamplePipeline = upsample.value();
    bloom->m_compositePipeline = composite.value();
    return bloom;
}

Bloom::Bloom(rhi::Device& device, rhi::Format format) : m_device(device), m_format(format) {}

Bloom::~Bloom() {
    if (m_compositePipeline.isValid())
        m_device.destroyPipeline(m_compositePipeline);
    if (m_upsamplePipeline.isValid())
        m_device.destroyPipeline(m_upsamplePipeline);
    if (m_downsamplePipeline.isValid())
        m_device.destroyPipeline(m_downsamplePipeline);
    if (m_prefilterPipeline.isValid())
        m_device.destroyPipeline(m_prefilterPipeline);
    if (m_sampler.isValid())
        m_device.destroySampler(m_sampler);
    if (m_shader.isValid())
        m_device.destroyShader(m_shader);
}

BloomTargets Bloom::createTargets(RenderGraph& graph, u32 width, u32 height, u32 levels) {
    BloomTargets targets;
    targets.levelCount = std::clamp(levels, 3u, BloomTargets::kMaxLevels);
    targets.width = std::max(1u, width / 2u);
    targets.height = std::max(1u, height / 2u);
    for (u32 i = 0; i < targets.levelCount; ++i) {
        const rhi::TextureDesc desc{.width = std::max(1u, width >> (i + 1u)),
                                    .height = std::max(1u, height >> (i + 1u)),
                                    .format = m_format,
                                    .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::Sampled};
        targets.down[i] = graph.createTexture("bloom_down", desc);
    }
    for (u32 i = 0; i + 1u < targets.levelCount; ++i) {
        const rhi::TextureDesc desc{.width = std::max(1u, width >> (i + 1u)),
                                    .height = std::max(1u, height >> (i + 1u)),
                                    .format = m_format,
                                    .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::Sampled};
        targets.up[i] = graph.createTexture("bloom_up", desc);
    }
    targets.result = targets.up[0];
    return targets;
}

void Bloom::setupPass(PassBuilder& pass, const BloomTargets& targets, GraphTexture hdr) const {
    pass.read(hdr, rhi::ResourceState::ShaderRead);
    for (u32 i = 0; i < targets.levelCount; ++i) {
        pass.readWrite(targets.down[i], rhi::ResourceState::RenderTarget);
    }
    for (u32 i = 0; i + 1u < targets.levelCount; ++i) {
        pass.readWrite(targets.up[i], rhi::ResourceState::RenderTarget);
    }
}

void Bloom::drawFullscreen(rhi::CommandList& commands, rhi::PipelineHandle pipeline,
                           rhi::TextureHandle target, const BloomPushConstants& pc) {
    commands.bindPipeline(pipeline);
    commands.setPushConstants(&pc, sizeof(pc));
    rhi::RenderPassDesc pass;
    pass.colorAttachmentCount = 1;
    pass.colorAttachments[0].texture = target;
    pass.colorAttachments[0].loadOp = rhi::LoadOp::Clear;
    commands.beginRendering(pass);
    commands.draw(3, 1, 0, 0);
    commands.endRendering();
}

void Bloom::execute(PassContext& context, GraphTexture hdr, const BloomTargets& targets,
                    const BloomSettings& settings) {
    rhi::CommandList& commands = context.commands;
    const u32 samplerIndex = m_device.bindlessIndex(m_sampler);
    const f32 threshold = settings.threshold * std::pow(2.0f, settings.thresholdEV);
    const f32 knee = std::max(settings.softKnee, 0.0f);

    // Prefilter: threshold in linear HDR and downsample to half resolution.
    commands.transition(context.texture(hdr), rhi::ResourceState::ShaderRead);
    BloomPushConstants pc{.sourceIndex = m_device.bindlessIndex(context.texture(hdr)),
                          .upperIndex = rhi::kInvalidBindlessIndex,
                          .samplerIndex = samplerIndex,
                          .threshold = threshold,
                          .knee = knee,
                          .intensity = 0.0f,
                          .texelX = 1.0f / static_cast<f32>(std::max(1u, targets.width * 2u)),
                          .texelY = 1.0f / static_cast<f32>(std::max(1u, targets.height * 2u)),
                          .exposureEV = 0.0f,
                          .tonemapOperator = 0u};
    drawFullscreen(commands, m_prefilterPipeline, context.texture(targets.down[0]), pc);
    commands.transition(context.texture(targets.down[0]), rhi::ResourceState::ShaderRead);

    // Dual-filter downsample chain.
    for (u32 i = 1; i < targets.levelCount; ++i) {
        const u32 srcWidth = std::max(1u, targets.width >> (i - 1u));
        const u32 srcHeight = std::max(1u, targets.height >> (i - 1u));
        pc.sourceIndex = m_device.bindlessIndex(context.texture(targets.down[i - 1]));
        pc.texelX = 1.0f / static_cast<f32>(srcWidth);
        pc.texelY = 1.0f / static_cast<f32>(srcHeight);
        drawFullscreen(commands, m_downsamplePipeline, context.texture(targets.down[i]), pc);
        commands.transition(context.texture(targets.down[i]), rhi::ResourceState::ShaderRead);
    }

    // Tent upsample chain: combine each level with the already upsampled finer level.
    for (u32 i = targets.levelCount - 1u; i > 0; --i) {
        const u32 dst = i - 1u;
        const u32 srcWidth = std::max(1u, targets.width >> dst);
        const u32 srcHeight = std::max(1u, targets.height >> dst);
        rhi::TextureHandle upper =
            i == targets.levelCount - 1u ? context.texture(targets.down[i]) : context.texture(targets.up[i]);
        pc.sourceIndex = m_device.bindlessIndex(context.texture(targets.down[dst]));
        pc.upperIndex = m_device.bindlessIndex(upper);
        pc.texelX = 1.0f / static_cast<f32>(srcWidth);
        pc.texelY = 1.0f / static_cast<f32>(srcHeight);
        drawFullscreen(commands, m_upsamplePipeline, context.texture(targets.up[dst]), pc);
        if (dst != 0) {
            commands.transition(context.texture(targets.up[dst]), rhi::ResourceState::ShaderRead);
        }
    }
    // Restore the RenderTarget state declared by setupPass so graph and RHI state stay in sync.
    for (u32 i = 0; i < targets.levelCount; ++i) {
        commands.transition(context.texture(targets.down[i]), rhi::ResourceState::RenderTarget);
    }
    for (u32 i = 1; i + 1u < targets.levelCount; ++i) {
        commands.transition(context.texture(targets.up[i]), rhi::ResourceState::RenderTarget);
    }
    // up[0] (the bloom result) already is in RenderTarget; composite transitions it to ShaderRead.
}

void Bloom::drawComposite(rhi::CommandList& commands, rhi::TextureHandle hdr, rhi::TextureHandle bloomTex,
                          rhi::TextureHandle ldr, const BloomSettings& settings, f32 exposureEV,
                          TonemapOperator tonemap) {
    const BloomPushConstants pc{.sourceIndex = m_device.bindlessIndex(hdr),
                                .upperIndex = m_device.bindlessIndex(bloomTex),
                                .samplerIndex = m_device.bindlessIndex(m_sampler),
                                .threshold = 0.0f,
                                .knee = 0.0f,
                                .intensity = std::max(settings.intensity, 0.0f),
                                .texelX = 0.0f,
                                .texelY = 0.0f,
                                .exposureEV = exposureEV,
                                .tonemapOperator = static_cast<u32>(tonemap)};
    commands.bindPipeline(m_compositePipeline);
    commands.setPushConstants(&pc, sizeof(pc));
    rhi::RenderPassDesc pass;
    pass.colorAttachmentCount = 1;
    pass.colorAttachments[0].texture = ldr;
    pass.colorAttachments[0].loadOp = rhi::LoadOp::Clear;
    commands.beginRendering(pass);
    commands.draw(3, 1, 0, 0);
    commands.endRendering();
}

}  // namespace spes::render
