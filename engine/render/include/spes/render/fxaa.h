#pragma once

#include <memory>

#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/rhi/device.h"
#include "spes/rhi/types.h"

namespace spes::render {

// FXAA 3.11-style single-pass anti-aliasing on the tonemapped LDR image. Quality in [0, 1]
// scales the edge threshold and search span (higher = smoother edges, more risk of softening detail).
struct FxaaSettings {
    f32 quality = 1.0f;
    bool enabled = true;
};

struct FxaaPushConstants {
    u32 ldrIndex;
    u32 samplerIndex;
    u32 enabled;  // 0 = plain copy of the LDR target, 1 = FXAA
    u32 pad0;
    f32 texelX;
    f32 texelY;
    f32 quality;
    u32 pad1;
};
static_assert(sizeof(FxaaPushConstants) == 32, "unexpected FxaaPushConstants size");

class Fxaa;
struct FxaaDeleter {
    void operator()(Fxaa* ptr) const;
};
using FxaaPtr = std::unique_ptr<Fxaa, FxaaDeleter>;

class Fxaa {
public:
    static Result<FxaaPtr> create(rhi::Device& device, rhi::Format backbufferFormat = rhi::Format::RGBA8Srgb);
    ~Fxaa();

    Fxaa(const Fxaa&) = delete;
    Fxaa& operator=(const Fxaa&) = delete;

    void draw(rhi::CommandList& commands, rhi::TextureHandle ldr, rhi::TextureHandle backbuffer, u32 width,
              u32 height, const FxaaSettings& settings = {});

    Fxaa(rhi::Device& device, rhi::Format backbufferFormat);

private:
    rhi::Device& m_device;
    rhi::Format m_backbufferFormat;
    rhi::ShaderHandle m_shader;
    rhi::SamplerHandle m_sampler;
    rhi::PipelineHandle m_pipeline;
};

}  // namespace spes::render
