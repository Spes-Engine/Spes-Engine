#pragma once

#include <memory>
#include <vector>

#include "spes/core/result.h"
#include "spes/core/types.h"
#include "spes/rhi/device.h"
#include "spes/rhi/types.h"

struct ImDrawData;

namespace spes::editor {

struct PendingDraw;
struct FrameUpload;

// Draws Dear ImGui's ImDrawData through our own RHI pipeline (no ImGui Vulkan backend).
// One font texture lives in the bindless 2D texture array; draw commands' TextureId carries the
// bindless index of the texture to sample (font atlas or the viewport render target).
class ImguiRenderer;
struct ImguiRendererDeleter {
    void operator()(ImguiRenderer* ptr) const;
};
using ImguiRendererPtr = std::unique_ptr<ImguiRenderer, ImguiRendererDeleter>;

class ImguiRenderer {
public:
    static Result<ImguiRendererPtr> create(rhi::Device& device, rhi::Format backbufferFormat);
    ~ImguiRenderer();

    // Uploads the built font atlas once and sets io.Fonts->SetTexID() to a sentinel that identifies
    // font draw calls (the actual bindless index is resolved during prepare()).
    Result<void> uploadFonts();
    // Uploads per-frame vertex/index data and records draw commands into `commands` (already inside
    // a render pass targeting `backbuffer`).
    Result<void> prepare(ImDrawData* drawData, rhi::CommandList& commands);
    void draw(rhi::CommandList& commands);

    ImguiRenderer(rhi::Device& device, rhi::Format backbufferFormat);

private:
    bool ensureBuffers(usize vertexBytes, usize indexBytes);

    rhi::Device& m_device;
    rhi::Format m_backbufferFormat;
    rhi::ShaderHandle m_shader;
    rhi::PipelineHandle m_pipeline;
    rhi::SamplerHandle m_sampler;
    rhi::TextureHandle m_fontTexture;
    u32 m_fontIndex = rhi::kInvalidBindlessIndex;
    u32 m_samplerIndex = rhi::kInvalidBindlessIndex;
    std::vector<FrameUpload> m_frames;
    std::vector<PendingDraw> m_pending;
};

}  // namespace spes::editor
