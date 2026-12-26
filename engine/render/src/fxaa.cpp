#include "spes/render/fxaa.h"

#include <algorithm>

#include "spes/core/memory.h"
#include "spes/render/render_shaders.h"

namespace spes::render {

void FxaaDeleter::operator()(Fxaa* ptr) const {
    destroy(defaultAllocator(), ptr);
}

Result<FxaaPtr> Fxaa::create(rhi::Device& device, rhi::Format backbufferFormat) {
    FxaaPtr fxaa(spes::create<Fxaa>(defaultAllocator(), device, backbufferFormat), FxaaDeleter{});
    if (!fxaa) {
        return makeError(ErrorCode::OutOfMemory, "could not allocate the FXAA pass");
    }
    Result<rhi::ShaderHandle> shader = loadRenderShader(device, "fxaa", "fxaa_shader");
    if (!shader) {
        return shader.error();
    }
    fxaa->m_shader = shader.value();

    Result<rhi::SamplerHandle> sampler = device.createSampler({.addressU = rhi::AddressMode::ClampToEdge,
                                                               .addressV = rhi::AddressMode::ClampToEdge,
                                                               .debugName = "fxaa_clamp"});
    if (!sampler) {
        return sampler.error();
    }
    fxaa->m_sampler = sampler.value();

    rhi::GraphicsPipelineDesc desc;
    desc.vertexShader = fxaa->m_shader;
    desc.vertexEntry = "vsFullscreen";
    desc.fragmentShader = fxaa->m_shader;
    desc.fragmentEntry = "fsFxaa";
    desc.cullMode = rhi::CullMode::None;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.colorFormats[0] = backbufferFormat;
    desc.colorFormatCount = 1;
    desc.pushConstantBytes = sizeof(FxaaPushConstants);
    desc.debugName = "fxaa";
    Result<rhi::PipelineHandle> pipeline = device.createGraphicsPipeline(desc);
    if (!pipeline) {
        return pipeline.error();
    }
    fxaa->m_pipeline = pipeline.value();
    return fxaa;
}

Fxaa::Fxaa(rhi::Device& device, rhi::Format backbufferFormat)
    : m_device(device), m_backbufferFormat(backbufferFormat) {}

Fxaa::~Fxaa() {
    if (m_pipeline.isValid())
        m_device.destroyPipeline(m_pipeline);
    if (m_sampler.isValid())
        m_device.destroySampler(m_sampler);
    if (m_shader.isValid())
        m_device.destroyShader(m_shader);
}

void Fxaa::draw(rhi::CommandList& commands, rhi::TextureHandle ldr, rhi::TextureHandle backbuffer, u32 width,
                u32 height, const FxaaSettings& settings) {
    const FxaaPushConstants pc{.ldrIndex = m_device.bindlessIndex(ldr),
                               .samplerIndex = m_device.bindlessIndex(m_sampler),
                               .enabled = settings.enabled ? 1u : 0u,
                               .pad0 = 0,
                               .texelX = 1.0f / static_cast<f32>(std::max(1u, width)),
                               .texelY = 1.0f / static_cast<f32>(std::max(1u, height)),
                               .quality = std::clamp(settings.quality, 0.0f, 1.0f),
                               .pad1 = 0};
    commands.bindPipeline(m_pipeline);
    commands.setPushConstants(&pc, sizeof(pc));
    rhi::RenderPassDesc pass;
    pass.colorAttachmentCount = 1;
    pass.colorAttachments[0].texture = backbuffer;
    pass.colorAttachments[0].loadOp = rhi::LoadOp::Clear;
    commands.beginRendering(pass);
    commands.draw(3, 1, 0, 0);
    commands.endRendering();
}

}  // namespace spes::render
