#pragma once

#include <memory>
#include <span>

#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/math/mat.h"
#include "spes/math/vec.h"
#include "spes/render/ibl.h"
#include "spes/render/mesh.h"
#include "spes/render/pbr_types.h"
#include "spes/rhi/device.h"
#include "spes/rhi/types.h"

namespace spes::render {

// Fills a FrameConstants block from a camera view-projection matrix, light, IBL environment and
// tonemap settings. The inverse view-projection matrix is used by the skybox pass to reconstruct
// view rays. `lightDirection` points toward the light.
FrameConstants makeFrameConstants(const Mat4& viewProj, Vec3 cameraPosition, Vec3 lightDirection,
                                  Vec3 lightColor, f32 lightIntensity, const IblEnvironment& environment,
                                  u32 materialSamplerIndex, u32 skySamplerIndex,
                                  f32 environmentIntensity = 1.0f, f32 exposureEV = 0.0f,
                                  TonemapOperator tonemap = TonemapOperator::ACES);

struct PbrRendererDesc {
    rhi::Format hdrFormat = rhi::Format::RGBA16Float;
    rhi::Format depthFormat = rhi::Format::D32Float;
    rhi::Format backbufferFormat = rhi::Format::RGBA8Srgb;
    std::span<const MaterialData> materials;
    u32 samplerIndex = rhi::kInvalidBindlessIndex;     // repeat sampler for material textures
    u32 skySamplerIndex = rhi::kInvalidBindlessIndex;  // clamp sampler for environment maps
};

// Owns the PBR, skybox and tonemap pipelines plus the per-frame constants upload ring and the
// read-only materials storage buffer. Called from inside RenderGraph pass execute callbacks; the
// graph owns all resource transitions and textures (including the transient HDR color target).
//
// Draw order inside the `scene` pass: a fullscreen skybox triangle with depth test and write
// disabled, followed by opaque meshes with reverse-Z depth testing (1 = near, 0 = far). The
// `tonemap` pass then reads the HDR color and writes the swapchain backbuffer in linear space.
class PbrRenderer;

struct PbrRendererDeleter {
    void operator()(PbrRenderer* ptr) const;
};
using PbrRendererPtr = std::unique_ptr<PbrRenderer, PbrRendererDeleter>;

class PbrRenderer {
public:
    static Result<PbrRendererPtr> create(rhi::Device& device, const PbrRendererDesc& desc);
    ~PbrRenderer();

    PbrRenderer(const PbrRenderer&) = delete;
    PbrRenderer& operator=(const PbrRenderer&) = delete;

    // Uploads this frame's FrameConstants into the per-frame upload ring and records the slot's
    // bindless index for the draw calls below. Call once per frame before rendering.
    void beginFrame(const FrameConstants& frame);

    void beginScene(rhi::CommandList& commands, rhi::TextureHandle hdrColor, rhi::TextureHandle depth,
                    rhi::LoadOp depthLoadOp = rhi::LoadOp::Clear);
    void drawSkybox(rhi::CommandList& commands, rhi::TextureHandle environmentCube);
    void drawMesh(rhi::CommandList& commands, const Mesh& mesh, u32 materialIndex, const Mat4& model,
                  u32 flags = 0);
    void endScene(rhi::CommandList& commands);

    void drawTonemap(rhi::CommandList& commands, rhi::TextureHandle hdrColor, rhi::TextureHandle backbuffer);

    u32 frameBufferIndex() const { return m_frameBufferIndex; }
    u32 materialBufferIndex() const { return m_materialBufferIndex; }

    PbrRenderer(rhi::Device& device, const PbrRendererDesc& desc);

private:
    rhi::Device& m_device;
    PbrRendererDesc m_desc;
    rhi::ShaderHandle m_pbrShader;
    rhi::ShaderHandle m_skyShader;
    rhi::ShaderHandle m_tonemapShader;
    rhi::PipelineHandle m_pbrPipeline;
    rhi::PipelineHandle m_skyPipeline;
    rhi::PipelineHandle m_tonemapPipeline;
    rhi::BufferHandle m_materialBuffer;
    u32 m_materialBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_frameBufferIndex = rhi::kInvalidBindlessIndex;
    FrameUploadRing m_frameRing;
    FrameConstants m_lastFrame{};
};

}  // namespace spes::render
