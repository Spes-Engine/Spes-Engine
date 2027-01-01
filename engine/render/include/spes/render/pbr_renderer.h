#pragma once

#include <memory>
#include <span>

#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/math/mat.h"
#include "spes/math/vec.h"
#include "spes/render/frustum_culling.h"
#include "spes/render/gpu_instances.h"
#include "spes/render/ibl.h"
#include "spes/render/mesh.h"
#include "spes/render/pbr_types.h"
#include "spes/render/shadows.h"
#include "spes/rhi/device.h"
#include "spes/rhi/types.h"

namespace spes::render {

// Fills a FrameConstants block from a camera view-projection matrix, light, IBL environment,
// tonemap settings and cascade shadow parameters. The inverse view-projection matrix is used by the
// skybox pass to reconstruct view rays and by the shadow cascade fitter. `lightDirection` points
// toward the light.
FrameConstants makeFrameConstants(const Mat4& viewProj, Vec3 cameraPosition, Vec3 lightDirection,
                                  Vec3 lightColor, f32 lightIntensity, const IblEnvironment& environment,
                                  u32 materialSamplerIndex, u32 skySamplerIndex,
                                  f32 environmentIntensity = 1.0f, f32 exposureEV = 0.0f,
                                  TonemapOperator tonemap = TonemapOperator::ACES,
                                  const ShadowSettings& shadows = {}, f32 cameraNear = 0.1f,
                                  u32 shadowArrayIndex = rhi::kInvalidBindlessIndex,
                                  u32 shadowSamplerIndex = rhi::kInvalidBindlessIndex,
                                  bool shadowsEnabled = true, bool shadowDebug = false);

// Runtime switches for the scene pass. GPU culling is the default path; the CPU-driven draw path
// remains available for comparison and for devices without indirect count draws.
struct PbrRendererOptions {
    bool gpuCulling = true;
    bool forceFallbackIndirect = false;  // use drawIndexedIndirect loops even when count draws exist
    MeshletPath meshletPath = MeshletPath::Auto;
};

struct PbrRendererDesc {
    rhi::Format hdrFormat = rhi::Format::RGBA16Float;
    rhi::Format depthFormat = rhi::Format::D32Float;
    rhi::Format backbufferFormat = rhi::Format::RGBA8Srgb;
    std::span<const MaterialData> materials;
    u32 samplerIndex = rhi::kInvalidBindlessIndex;     // repeat sampler for material textures
    u32 skySamplerIndex = rhi::kInvalidBindlessIndex;  // clamp sampler for environment maps
    PbrRendererOptions options{};
};

// Owns the PBR, skybox, shadow and tonemap pipelines plus the per-frame constants upload ring and
// the read-only materials storage buffer. Called from inside RenderGraph pass execute callbacks; the
// graph owns all resource transitions and textures (including the transient HDR color target).
//
// Shadow cascades are drawn into one D32Float texture array (one layer per cascade) with a
// depth-only pipeline, reverse-Z clear 0 and compare GreaterEqual. Draw order inside the `scene`
// pass: a fullscreen skybox triangle with depth test and write disabled, followed by opaque meshes
// with reverse-Z depth testing (1 = near, 0 = far) and cascade PCF shadowing of the direct light.
// The tonemap/composite pass then reads the HDR color (plus optional bloom) and writes a linear LDR
// target; FXAA writes the sRGB swapchain backbuffer.
class PbrRenderer;

struct PbrRendererDeleter {
    void operator()(PbrRenderer* ptr) const;
};
using PbrRendererPtr = std::unique_ptr<PbrRenderer, PbrRendererDeleter>;

// Lavapipe (Mesa's CPU Vulkan driver) advertises VK_EXT_mesh_shader, but its task/mesh payload
// lowering does not deliver the per-workgroup payload indices, so the mesh-shader path renders
// nothing there. Use the fallback indirect path by default on CPU devices; explicit ForceMesh
// requests still go through the mesh pipeline.
inline bool autoMeshletPathUsable(const rhi::DeviceInfo& info) {
    return info.meshShadersSupported && info.type != rhi::DeviceType::Cpu;
}

class PbrRenderer {
public:
    using Options = PbrRendererOptions;

    static Result<PbrRendererPtr> create(rhi::Device& device, const PbrRendererDesc& desc);
    ~PbrRenderer();

    PbrRenderer(const PbrRenderer&) = delete;
    PbrRenderer& operator=(const PbrRenderer&) = delete;

    bool gpuCulling() const { return m_options.gpuCulling; }
    void setGpuCulling(bool enabled) { m_options.gpuCulling = enabled; }
    bool gpuCullingCountDriven() const {
        return m_device.info().drawIndirectCount && !m_options.forceFallbackIndirect;
    }

    // Uploads this frame's FrameConstants into the per-frame upload ring and records the slot's
    // bindless index for the draw calls below. Call once per frame before rendering.
    void beginFrame(const FrameConstants& frame);

    // Depth-only cascade pass: writes one layer of the shadow array and records the light matrix
    // for the drawShadowMesh() calls that follow. Back-face culling plus slope-scaled normal-offset
    // bias in pbr.slang suppress shadow acne on closed meshes.
    void beginShadowCascade(rhi::CommandList& commands, rhi::TextureHandle shadowArray, u32 arrayLayer,
                            const Mat4& lightViewProj);
    void drawShadowMesh(rhi::CommandList& commands, const Mesh& mesh, const Mat4& model);
    void endShadowCascade(rhi::CommandList& commands);

    void beginScene(rhi::CommandList& commands, rhi::TextureHandle hdrColor, rhi::TextureHandle depth,
                    rhi::LoadOp depthLoadOp = rhi::LoadOp::Clear);
    void drawSkybox(rhi::CommandList& commands, rhi::TextureHandle environmentCube);
    void drawMesh(rhi::CommandList& commands, const Mesh& mesh, u32 materialIndex, const Mat4& model,
                  u32 flags = 0);
    void endScene(rhi::CommandList& commands);

    void drawTonemap(rhi::CommandList& commands, rhi::TextureHandle hdrColor, rhi::TextureHandle backbuffer);

    // GPU frustum culling passes (recorded outside a render pass; see docs/render-graph.md):
    //  1. clearCullBuffers(): zeroes the visible count and command buffers (both in CopyDest).
    //  2. cullInstances(): dispatches cull.slang with count and commands in ShaderWrite and the
    //     instance / mesh-info buffers in ShaderRead.
    //  3. Inside the scene pass, drawInstancesIndirect() reads the results as IndirectArgument.
    void clearCullBuffers(rhi::CommandList& commands, rhi::BufferHandle countBuffer,
                          rhi::BufferHandle commandBuffer);
    void cullInstances(rhi::CommandList& commands, const GpuInstances& instances,
                       const FrustumPlanes& frustum);
    void drawInstancesIndirect(rhi::CommandList& commands, const GpuInstances& instances);

    // Meshlet rendering. Both paths share cull_meshlets.slang (compute frustum + cone culling of
    // instance-meshlet candidates into compacted 20-byte commands, visible candidate indices and a
    // visible count):
    //  - ForceFallback: drawMeshletsIndirect() draws the compacted commands through pbr.slang's
    //    vsMain/fsMain and the meshlet flat index buffer (inside the scene pass).
    //  - ForceMesh: drawMeshlets() runs meshlet_task.slang -> meshlet_mesh.slang (one mesh workgroup
    //    per visible meshlet) with pbr.slang's fsMain as the fragment stage (inside the scene pass).
    // Auto resolves to ForceMesh when autoMeshletPathUsable() is true, ForceFallback otherwise.
    // Creating with ForceMesh or switching to ForceMesh without device support fails with
    // ErrorCode::Unsupported.
    MeshletPath meshletPath() const { return m_options.meshletPath; }
    MeshletPath activeMeshletPath() const {
        if (m_options.meshletPath == MeshletPath::Auto) {
            return autoMeshletPathUsable(m_device.info()) ? MeshletPath::ForceMesh
                                                          : MeshletPath::ForceFallback;
        }
        return m_options.meshletPath;
    }
    Result<void> setMeshletPath(MeshletPath path);

    // clearMeshletCullBuffers() must run before cullMeshlets() with the meshlet count and command
    // buffers in CopyDest. cullMeshlets() requires the candidate buffer in ShaderRead and the count,
    // command and visible-index buffers in ShaderWrite. drawMeshletsIndirect() needs count/command
    // buffers in IndirectArgument; drawMeshlets() needs count, visible-index and candidate buffers
    // (and the static meshlet/instance/frame/material buffers) in ShaderRead.
    void clearMeshletCullBuffers(rhi::CommandList& commands, const GpuInstances& instances);
    void cullMeshlets(rhi::CommandList& commands, const GpuInstances& instances, Vec3 cameraPosition,
                      const FrustumPlanes& frustum);
    void drawMeshletsIndirect(rhi::CommandList& commands, const GpuInstances& instances);
    void drawMeshlets(rhi::CommandList& commands, const GpuInstances& instances);

    u32 frameBufferIndex() const { return m_frameBufferIndex; }
    u32 materialBufferIndex() const { return m_materialBufferIndex; }

    PbrRenderer(rhi::Device& device, const PbrRendererDesc& desc);

private:
    rhi::Device& m_device;
    PbrRendererDesc m_desc;
    PbrRendererOptions m_options{};
    rhi::ShaderHandle m_pbrShader;
    rhi::ShaderHandle m_skyShader;
    rhi::ShaderHandle m_tonemapShader;
    rhi::ShaderHandle m_shadowShader;
    rhi::ShaderHandle m_cullShader;
    rhi::ShaderHandle m_meshletCullShader;
    rhi::ShaderHandle m_meshletTaskShader;
    rhi::ShaderHandle m_meshletMeshShader;
    rhi::PipelineHandle m_pbrPipeline;
    rhi::PipelineHandle m_skyPipeline;
    rhi::PipelineHandle m_tonemapPipeline;
    rhi::PipelineHandle m_shadowPipeline;
    rhi::PipelineHandle m_cullPipeline;
    rhi::PipelineHandle m_meshletCullPipeline;
    rhi::PipelineHandle m_meshletPipeline;
    rhi::BufferHandle m_materialBuffer;
    u32 m_materialBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_frameBufferIndex = rhi::kInvalidBindlessIndex;
    FrameUploadRing m_frameRing;
    FrameConstants m_lastFrame{};
    ShadowPushConstants m_shadowPush{};
};

}  // namespace spes::render
