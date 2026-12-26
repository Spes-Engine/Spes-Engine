#pragma once

#include <array>
#include <memory>

#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/render/pbr_types.h"
#include "spes/render/render_graph.h"
#include "spes/rhi/device.h"
#include "spes/rhi/types.h"

namespace spes::render {

struct BloomSettings {
    f32 threshold = 1.0f;    // linear luminance where the soft knee is centered
    f32 thresholdEV = 0.0f;  // extra EV offset; effective threshold = threshold * 2^thresholdEV
    f32 softKnee = 0.5f;     // width of the soft knee in linear luminance (0 = hard cutoff)
    f32 intensity = 0.35f;   // added to HDR before tonemapping; 0 disables bloom
    u32 levels = 5;          // number of down/up levels (3..5)
};

// Soft-knee threshold weight in [0, 1] applied to a linear luminance value.
// Zero for luminance <= threshold - knee, 1 in the limit of high luminance.
f32 bloomThresholdWeight(f32 luminance, f32 threshold, f32 knee);

// Shared by all bloom passes and the composite pass (one push constant block per SPIR-V module).
// For upsample, sourceIndex = lower level and upperIndex = finer level; for composite,
// sourceIndex = HDR color and upperIndex = bloom texture.
struct BloomPushConstants {
    u32 sourceIndex;
    u32 upperIndex;
    u32 samplerIndex;
    f32 threshold;
    f32 knee;
    f32 intensity;
    f32 texelX;  // 1 / source width
    f32 texelY;  // 1 / source height
    f32 exposureEV;
    u32 tonemapOperator;  // 0 = ACES, 1 = Reinhard (composite only)
    u32 pad[2] = {0, 0};
};
static_assert(sizeof(BloomPushConstants) == 48, "unexpected BloomPushConstants size");

// Transient textures for one frame's bloom chain. down[0] is half resolution; each subsequent level
// halves again. up[0] (aliased by result) is half resolution and feeds the composite pass.
struct BloomTargets {
    static constexpr u32 kMaxLevels = 5;
    std::array<GraphTexture, kMaxLevels> down;
    std::array<GraphTexture, kMaxLevels - 1> up;
    GraphTexture result;
    u32 levelCount = 0;
    u32 width = 0;
    u32 height = 0;
};

class Bloom;
struct BloomDeleter {
    void operator()(Bloom* ptr) const;
};
using BloomPtr = std::unique_ptr<Bloom, BloomDeleter>;

// Fragment-pass bloom (no compute shaders): soft-knee threshold, 13-tap downsample chain and
// 3x3 tent upsample chain on RGBA16Float render-graph transients, plus the HDR composite/tonemap
// pass that writes a linear LDR RGBA8 target.
class Bloom {
public:
    static Result<BloomPtr> create(rhi::Device& device, rhi::Format format = rhi::Format::RGBA16Float,
                                   rhi::Format ldrFormat = rhi::Format::RGBA8Unorm);
    ~Bloom();

    Bloom(const Bloom&) = delete;
    Bloom& operator=(const Bloom&) = delete;

    BloomTargets createTargets(RenderGraph& graph, u32 width, u32 height, u32 levels = 5);
    void setupPass(PassBuilder& pass, const BloomTargets& targets, GraphTexture hdr) const;
    void execute(PassContext& context, GraphTexture hdr, const BloomTargets& targets,
                 const BloomSettings& settings);
    void drawComposite(rhi::CommandList& commands, rhi::TextureHandle hdr, rhi::TextureHandle bloomTex,
                       rhi::TextureHandle ldr, const BloomSettings& settings, f32 exposureEV,
                       TonemapOperator tonemap);

    Bloom(rhi::Device& device, rhi::Format format);

private:
    void drawFullscreen(rhi::CommandList& commands, rhi::PipelineHandle pipeline, rhi::TextureHandle target,
                        const BloomPushConstants& pc);

    rhi::Device& m_device;
    rhi::Format m_format;
    rhi::ShaderHandle m_shader;
    rhi::SamplerHandle m_sampler;
    rhi::PipelineHandle m_prefilterPipeline;
    rhi::PipelineHandle m_downsamplePipeline;
    rhi::PipelineHandle m_upsamplePipeline;
    rhi::PipelineHandle m_compositePipeline;
};

}  // namespace spes::render
