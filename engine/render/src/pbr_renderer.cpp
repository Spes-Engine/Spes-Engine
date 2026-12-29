#include "spes/render/pbr_renderer.h"

#include <cstring>
#include <memory>
#include <vector>

#include "spes/core/assert.h"
#include "spes/render/render_shaders.h"
#include "spes/render/upload.h"
#include "spes/render/vertex.h"

namespace spes::render {

FrameConstants makeFrameConstants(const Mat4& viewProj, Vec3 cameraPosition, Vec3 lightDirection,
                                  Vec3 lightColor, f32 lightIntensity, const IblEnvironment& environment,
                                  u32 materialSamplerIndex, u32 skySamplerIndex, f32 environmentIntensity,
                                  f32 exposureEV, TonemapOperator tonemap, const ShadowSettings& shadows,
                                  f32 cameraNear, u32 shadowArrayIndex, u32 shadowSamplerIndex,
                                  bool shadowsEnabled, bool shadowDebug) {
    const Mat4 invViewProj = inverse(viewProj);
    FrameConstants frame{};
    for (u32 i = 0; i < 4; ++i) {
        frame.viewProjCols[i] = viewProj.cols[i];
        frame.invViewProjCols[i] = invViewProj.cols[i];
    }
    frame.cameraPosition = Vec4(cameraPosition, environmentIntensity);
    frame.lightDirection = Vec4(normalize(lightDirection), lightIntensity);
    frame.lightColor = Vec4(lightColor, 1.0f);  // w = shadowFactor, computed in pbr.slang
    frame.renderParams =
        Vec4(exposureEV, static_cast<f32>(tonemap), static_cast<f32>(environment.prefilteredMipCount), 0.0f);
    frame.irradianceIndex = environment.irradianceIndex;
    frame.prefilteredIndex = environment.prefilteredIndex;
    frame.brdfLutIndex = environment.brdfLutIndex;
    frame.samplerIndex = materialSamplerIndex;
    frame.skySamplerIndex = skySamplerIndex;
    fillShadowConstants(frame, invViewProj, lightDirection, shadows, cameraNear, shadowArrayIndex,
                        shadowSamplerIndex, shadowsEnabled, shadowDebug);
    return frame;
}

void PbrRendererDeleter::operator()(PbrRenderer* ptr) const {
    destroy(defaultAllocator(), ptr);
}

Result<PbrRendererPtr> PbrRenderer::create(rhi::Device& device, const PbrRendererDesc& desc) {
    if (desc.options.meshletPath == MeshletPath::ForceMesh && !device.info().meshShadersSupported) {
        return makeError(ErrorCode::Unsupported,
                         "ForceMesh meshlet path requested on a device without VK_EXT_mesh_shader");
    }
    PbrRendererPtr renderer(spes::create<PbrRenderer>(defaultAllocator(), device, desc),
                            PbrRendererDeleter{});
    if (!renderer) {
        return makeError(ErrorCode::OutOfMemory, "could not allocate the PBR renderer");
    }

    Result<rhi::ShaderHandle> pbrShader = loadRenderShader(device, "pbr", "pbr_shader");
    if (!pbrShader)
        return pbrShader.error();
    Result<rhi::ShaderHandle> skyShader = loadRenderShader(device, "skybox", "skybox_shader");
    if (!skyShader) {
        device.destroyShader(pbrShader.value());
        return skyShader.error();
    }
    Result<rhi::ShaderHandle> tonemapShader = loadRenderShader(device, "tonemap", "tonemap_shader");
    if (!tonemapShader) {
        device.destroyShader(pbrShader.value());
        device.destroyShader(skyShader.value());
        return tonemapShader.error();
    }
    Result<rhi::ShaderHandle> shadowShader = loadRenderShader(device, "shadows", "shadows_shader");
    if (!shadowShader) {
        device.destroyShader(pbrShader.value());
        device.destroyShader(skyShader.value());
        device.destroyShader(tonemapShader.value());
        return shadowShader.error();
    }
    Result<rhi::ShaderHandle> cullShader = loadRenderShader(device, "cull", "cull_shader");
    if (!cullShader) {
        device.destroyShader(pbrShader.value());
        device.destroyShader(skyShader.value());
        device.destroyShader(tonemapShader.value());
        device.destroyShader(shadowShader.value());
        return cullShader.error();
    }
    renderer->m_pbrShader = pbrShader.value();
    renderer->m_skyShader = skyShader.value();
    renderer->m_tonemapShader = tonemapShader.value();
    renderer->m_shadowShader = shadowShader.value();
    renderer->m_cullShader = cullShader.value();

    rhi::GraphicsPipelineDesc pbrDesc;
    pbrDesc.vertexShader = renderer->m_pbrShader;
    pbrDesc.vertexEntry = "vsMain";
    pbrDesc.fragmentShader = renderer->m_pbrShader;
    pbrDesc.fragmentEntry = "fsMain";
    setupVertexLayout(pbrDesc);
    pbrDesc.cullMode = rhi::CullMode::Back;
    pbrDesc.depthTest = true;
    pbrDesc.depthWrite = true;
    pbrDesc.depthCompare = rhi::CompareOp::GreaterEqual;  // reverse-Z
    pbrDesc.colorFormats[0] = desc.hdrFormat;
    pbrDesc.colorFormatCount = 1;
    pbrDesc.depthFormat = desc.depthFormat;
    pbrDesc.pushConstantBytes = sizeof(PbrPushConstants);
    pbrDesc.debugName = "pbr_opaque";

    rhi::GraphicsPipelineDesc skyDesc;
    skyDesc.vertexShader = renderer->m_skyShader;
    skyDesc.vertexEntry = "vsFullscreen";
    skyDesc.fragmentShader = renderer->m_skyShader;
    skyDesc.fragmentEntry = "fsSkybox";
    skyDesc.cullMode = rhi::CullMode::None;
    skyDesc.depthTest = false;  // drawn first, without depth test or write
    skyDesc.depthWrite = false;
    skyDesc.colorFormats[0] = desc.hdrFormat;
    skyDesc.colorFormatCount = 1;
    skyDesc.depthFormat = desc.depthFormat;  // matches the scene pass's depth attachment
    skyDesc.pushConstantBytes = sizeof(SkyboxPushConstants);
    skyDesc.debugName = "skybox";

    rhi::GraphicsPipelineDesc tonemapDesc;
    tonemapDesc.vertexShader = renderer->m_tonemapShader;
    tonemapDesc.vertexEntry = "vsFullscreen";
    tonemapDesc.fragmentShader = renderer->m_tonemapShader;
    tonemapDesc.fragmentEntry = "fsTonemap";
    tonemapDesc.cullMode = rhi::CullMode::None;
    tonemapDesc.colorFormats[0] = desc.backbufferFormat;
    tonemapDesc.colorFormatCount = 1;
    tonemapDesc.pushConstantBytes = sizeof(TonemapPushConstants);
    tonemapDesc.debugName = "tonemap";

    rhi::GraphicsPipelineDesc shadowDesc;
    shadowDesc.vertexShader = renderer->m_shadowShader;
    // Slang names a lone entry point "main" in SPIR-V (shadows.slang has no fragment entry).
    shadowDesc.vertexEntry = "main";
    setupVertexLayout(shadowDesc);
    shadowDesc.cullMode = rhi::CullMode::Back;  // back faces culled to reduce self-shadowing
    shadowDesc.depthTest = true;
    shadowDesc.depthWrite = true;
    shadowDesc.depthCompare = rhi::CompareOp::GreaterEqual;  // reverse-Z
    shadowDesc.depthFormat = desc.depthFormat;               // D32Float texture array
    shadowDesc.pushConstantBytes = sizeof(ShadowPushConstants);
    shadowDesc.debugName = "shadow_cascade";

    Result<rhi::PipelineHandle> pbrPipeline = device.createGraphicsPipeline(pbrDesc);
    if (!pbrPipeline)
        return pbrPipeline.error();
    Result<rhi::PipelineHandle> skyPipeline = device.createGraphicsPipeline(skyDesc);
    if (!skyPipeline) {
        device.destroyPipeline(pbrPipeline.value());
        return skyPipeline.error();
    }
    Result<rhi::PipelineHandle> tonemapPipeline = device.createGraphicsPipeline(tonemapDesc);
    if (!tonemapPipeline) {
        device.destroyPipeline(pbrPipeline.value());
        device.destroyPipeline(skyPipeline.value());
        return tonemapPipeline.error();
    }
    Result<rhi::PipelineHandle> shadowPipeline = device.createGraphicsPipeline(shadowDesc);
    if (!shadowPipeline) {
        device.destroyPipeline(pbrPipeline.value());
        device.destroyPipeline(skyPipeline.value());
        device.destroyPipeline(tonemapPipeline.value());
        return shadowPipeline.error();
    }
    const Result<rhi::PipelineHandle> cullPipeline = device.createComputePipeline(
        {.computeShader = renderer->m_cullShader,
         .entry = "main",  // Slang names a lone compute entry point "main" in SPIR-V
         .pushConstantBytes = sizeof(CullPushConstants),
         .debugName = "gpu_frustum_cull"});
    if (!cullPipeline) {
        device.destroyPipeline(pbrPipeline.value());
        device.destroyPipeline(skyPipeline.value());
        device.destroyPipeline(tonemapPipeline.value());
        device.destroyPipeline(shadowPipeline.value());
        return cullPipeline.error();
    }
    renderer->m_pbrPipeline = pbrPipeline.value();
    renderer->m_skyPipeline = skyPipeline.value();
    renderer->m_tonemapPipeline = tonemapPipeline.value();
    renderer->m_shadowPipeline = shadowPipeline.value();
    renderer->m_cullPipeline = cullPipeline.value();
    renderer->m_options = desc.options;

    // Meshlet culling compute pipeline is needed by both the fallback and mesh-shader paths. New
    // handles are assigned to renderer members immediately so the destructor releases them if a
    // later creation step fails.
    const Result<rhi::ShaderHandle> meshletCullShader =
        loadRenderShader(device, "cull_meshlets", "meshlet_cull_shader");
    if (!meshletCullShader) {
        return meshletCullShader.error();
    }
    renderer->m_meshletCullShader = meshletCullShader.value();
    const Result<rhi::PipelineHandle> meshletCullPipeline =
        device.createComputePipeline({.computeShader = renderer->m_meshletCullShader,
                                      .entry = "main",
                                      .pushConstantBytes = sizeof(MeshletCullPushConstants),
                                      .debugName = "meshlet_cull"});
    if (!meshletCullPipeline) {
        return meshletCullPipeline.error();
    }
    renderer->m_meshletCullPipeline = meshletCullPipeline.value();

    if (device.info().meshShadersSupported) {
        const Result<rhi::ShaderHandle> taskShader =
            loadRenderShader(device, "meshlet_task", "meshlet_task_shader");
        if (!taskShader) {
            return taskShader.error();
        }
        renderer->m_meshletTaskShader = taskShader.value();
        const Result<rhi::ShaderHandle> meshShader =
            loadRenderShader(device, "meshlet_mesh", "meshlet_mesh_shader");
        if (!meshShader) {
            return meshShader.error();
        }
        renderer->m_meshletMeshShader = meshShader.value();

        rhi::MeshPipelineDesc meshletDesc;
        meshletDesc.taskShader = renderer->m_meshletTaskShader;
        meshletDesc.taskEntry = "main";  // lone Slang entry point -> SPIR-V "main"
        meshletDesc.meshShader = renderer->m_meshletMeshShader;
        meshletDesc.meshEntry = "main";
        meshletDesc.fragmentShader = renderer->m_pbrShader;
        meshletDesc.fragmentEntry = "fsMain";
        meshletDesc.cullMode = rhi::CullMode::Back;
        meshletDesc.frontFace = rhi::FrontFace::CounterClockwise;
        meshletDesc.depthTest = true;
        meshletDesc.depthWrite = true;
        meshletDesc.depthCompare = rhi::CompareOp::GreaterEqual;
        meshletDesc.colorFormats[0] = desc.hdrFormat;
        meshletDesc.colorFormatCount = 1;
        meshletDesc.depthFormat = desc.depthFormat;
        meshletDesc.pushConstantBytes = sizeof(MeshletPushConstants);
        meshletDesc.debugName = "meshlet_pbr";
        const Result<rhi::PipelineHandle> meshletPipeline = device.createMeshPipeline(meshletDesc);
        if (!meshletPipeline) {
            return meshletPipeline.error();
        }
        renderer->m_meshletPipeline = meshletPipeline.value();
    }

    if (!desc.materials.empty()) {
        const usize sizeBytes = desc.materials.size() * sizeof(MaterialData);
        Result<rhi::BufferHandle> materials = uploadBuffer(device, desc.materials.data(), sizeBytes,
                                                           rhi::BufferUsage::Storage, "pbr_materials");
        if (!materials) {
            return materials.error();
        }
        renderer->m_materialBuffer = materials.value();
        renderer->m_materialBufferIndex = device.bindlessIndex(materials.value());
        if (renderer->m_materialBufferIndex == rhi::kInvalidBindlessIndex) {
            return makeError(ErrorCode::OutOfRange, "materials buffer has no bindless index");
        }
    }
    return renderer;
}

PbrRenderer::PbrRenderer(rhi::Device& device, const PbrRendererDesc& desc)
    : m_device(device), m_desc(desc), m_options(desc.options), m_frameRing(device) {}

PbrRenderer::~PbrRenderer() {
    if (m_materialBuffer.isValid())
        m_device.destroyBuffer(m_materialBuffer);
    if (m_meshletPipeline.isValid())
        m_device.destroyPipeline(m_meshletPipeline);
    if (m_meshletCullPipeline.isValid())
        m_device.destroyPipeline(m_meshletCullPipeline);
    if (m_meshletMeshShader.isValid())
        m_device.destroyShader(m_meshletMeshShader);
    if (m_meshletTaskShader.isValid())
        m_device.destroyShader(m_meshletTaskShader);
    if (m_meshletCullShader.isValid())
        m_device.destroyShader(m_meshletCullShader);
    if (m_cullPipeline.isValid())
        m_device.destroyPipeline(m_cullPipeline);
    if (m_shadowPipeline.isValid())
        m_device.destroyPipeline(m_shadowPipeline);
    if (m_tonemapPipeline.isValid())
        m_device.destroyPipeline(m_tonemapPipeline);
    if (m_skyPipeline.isValid())
        m_device.destroyPipeline(m_skyPipeline);
    if (m_pbrPipeline.isValid())
        m_device.destroyPipeline(m_pbrPipeline);
    if (m_cullShader.isValid())
        m_device.destroyShader(m_cullShader);
    if (m_shadowShader.isValid())
        m_device.destroyShader(m_shadowShader);
    if (m_tonemapShader.isValid())
        m_device.destroyShader(m_tonemapShader);
    if (m_skyShader.isValid())
        m_device.destroyShader(m_skyShader);
    if (m_pbrShader.isValid())
        m_device.destroyShader(m_pbrShader);
}

void PbrRenderer::beginFrame(const FrameConstants& frame) {
    m_lastFrame = frame;
    m_frameRing.beginFrame();
    const Result<std::pair<u32, usize>> written = m_frameRing.write(&frame, sizeof(frame));
    SPES_ASSERT(written && written.value().second == 0,
                "FrameConstants must be the first write in a frame upload ring slot");
    m_frameBufferIndex = written ? written.value().first : rhi::kInvalidBindlessIndex;
}

void PbrRenderer::beginShadowCascade(rhi::CommandList& commands, rhi::TextureHandle shadowArray,
                                     u32 arrayLayer, const Mat4& lightViewProj) {
    m_shadowPush = {};
    for (u32 i = 0; i < 4; ++i) {
        m_shadowPush.cascadeCols[i] = lightViewProj.cols[i];
    }
    rhi::RenderPassDesc pass;
    pass.depthAttachment.texture = shadowArray;
    pass.depthAttachment.loadOp = rhi::LoadOp::Clear;
    pass.depthAttachment.clearDepth = kShadowClearDepth;  // reverse-Z: far = 0
    pass.depthAttachment.arrayLayer = arrayLayer;
    commands.beginRendering(pass);
    commands.bindPipeline(m_shadowPipeline);
}

void PbrRenderer::drawShadowMesh(rhi::CommandList& commands, const Mesh& mesh, const Mat4& model) {
    ShadowPushConstants pc = m_shadowPush;
    for (u32 i = 0; i < 4; ++i) {
        pc.modelCols[i] = model.cols[i];
    }
    commands.bindVertexBuffer(0, mesh.vertexBuffer, 0);
    commands.bindIndexBuffer(mesh.indexBuffer, rhi::IndexType::Uint32, 0);
    commands.setPushConstants(&pc, sizeof(pc));
    commands.drawIndexed(mesh.indexCount, 1, 0, 0, 0);
}

void PbrRenderer::endShadowCascade(rhi::CommandList& commands) {
    commands.endRendering();
}

void PbrRenderer::beginScene(rhi::CommandList& commands, rhi::TextureHandle hdrColor,
                             rhi::TextureHandle depth, rhi::LoadOp depthLoadOp) {
    rhi::RenderPassDesc pass;
    pass.colorAttachmentCount = 1;
    pass.colorAttachments[0].texture = hdrColor;
    pass.colorAttachments[0].loadOp = rhi::LoadOp::Clear;
    pass.depthAttachment.texture = depth;
    pass.depthAttachment.loadOp = depthLoadOp;
    pass.depthAttachment.clearDepth = 0.0f;  // reverse-Z: far = 0
    commands.beginRendering(pass);
}

void PbrRenderer::drawSkybox(rhi::CommandList& commands, rhi::TextureHandle environmentCube) {
    SkyboxPushConstants pc{.frameBufferIndex = m_frameBufferIndex,
                           .envCubeIndex = m_device.bindlessIndex(environmentCube),
                           .samplerIndex = m_desc.skySamplerIndex,
                           .pad = 0};
    commands.bindPipeline(m_skyPipeline);
    commands.setPushConstants(&pc, sizeof(pc));
    commands.draw(3, 1, 0, 0);
}

void PbrRenderer::drawMesh(rhi::CommandList& commands, const Mesh& mesh, u32 materialIndex, const Mat4& model,
                           u32 flags) {
    PbrPushConstants pc{};
    for (u32 i = 0; i < 4; ++i) {
        pc.modelCols[i] = model.cols[i];
    }
    pc.frameBufferIndex = m_frameBufferIndex;
    pc.materialBufferIndex = m_materialBufferIndex;
    pc.materialIndex = materialIndex;
    pc.flags = flags;

    commands.bindPipeline(m_pbrPipeline);
    commands.bindVertexBuffer(0, mesh.vertexBuffer, 0);
    commands.bindIndexBuffer(mesh.indexBuffer, rhi::IndexType::Uint32, 0);
    commands.setPushConstants(&pc, sizeof(pc));
    commands.drawIndexed(mesh.indexCount, 1, 0, 0, 0);
}

void PbrRenderer::clearCullBuffers(rhi::CommandList& commands, rhi::BufferHandle countBuffer,
                                   rhi::BufferHandle commandBuffer) {
    commands.clearBuffer(countBuffer, 0);
    commands.clearBuffer(commandBuffer, 0);
}

void PbrRenderer::cullInstances(rhi::CommandList& commands, const GpuInstances& instances,
                                const FrustumPlanes& frustum) {
    if (instances.instanceCount() == 0) {
        return;
    }
    CullPushConstants pc{};
    pc.instanceCount = instances.instanceCount();
    pc.instanceBufferIndex = instances.instanceBufferIndex();
    pc.meshBufferIndex = instances.meshBufferIndex();
    pc.commandBufferIndex = instances.commandBufferIndex();
    pc.countBufferIndex = instances.countBufferIndex();
    pc.frustum = frustum;
    commands.bindComputePipeline(m_cullPipeline);
    commands.setPushConstants(&pc, sizeof(pc));
    const u32 groups = (pc.instanceCount + kCullWorkgroupSize - 1u) / kCullWorkgroupSize;
    commands.dispatch(groups, 1, 1);
}

void PbrRenderer::drawInstancesIndirect(rhi::CommandList& commands, const GpuInstances& instances) {
    if (instances.instanceCount() == 0) {
        return;
    }
    PbrPushConstants pc{};
    pc.frameBufferIndex = m_frameBufferIndex;
    pc.materialBufferIndex = m_materialBufferIndex;
    pc.flags = 4u;  // instanced: read transform, material and flags from the GPU instance buffer
    pc.instanceBufferIndex = instances.instanceBufferIndex();

    const Mesh& merged = instances.mergedMesh();
    commands.bindPipeline(m_pbrPipeline);
    commands.bindVertexBuffer(0, merged.vertexBuffer, 0);
    commands.bindIndexBuffer(merged.indexBuffer, rhi::IndexType::Uint32, 0);
    commands.setPushConstants(&pc, sizeof(pc));

    constexpr u32 kStride = sizeof(rhi::DrawIndexedIndirectCommand);
    if (gpuCullingCountDriven()) {
        commands.drawIndexedIndirectCount(instances.commandBuffer(), 0, instances.countBuffer(), 0,
                                          instances.instanceCount(), kStride);
    } else {
        // Zeroed command slots are no-op draws (indexCount = instanceCount = 0).
        for (u32 i = 0; i < instances.instanceCount(); ++i) {
            commands.drawIndexedIndirect(instances.commandBuffer(), static_cast<usize>(i) * kStride, 1,
                                         kStride);
        }
    }
}

void PbrRenderer::endScene(rhi::CommandList& commands) {
    commands.endRendering();
}

Result<void> PbrRenderer::setMeshletPath(MeshletPath path) {
    if (path == MeshletPath::ForceMesh && !m_device.info().meshShadersSupported) {
        return makeError(ErrorCode::Unsupported,
                         "ForceMesh meshlet path requested on a device without VK_EXT_mesh_shader");
    }
    m_options.meshletPath = path;
    return {};
}

void PbrRenderer::clearMeshletCullBuffers(rhi::CommandList& commands, const GpuInstances& instances) {
    if (instances.meshletCountBuffer().isValid()) {
        commands.clearBuffer(instances.meshletCountBuffer(), 0);
    }
    if (instances.meshletCommandBuffer().isValid()) {
        commands.clearBuffer(instances.meshletCommandBuffer(), 0);
    }
}

void PbrRenderer::cullMeshlets(rhi::CommandList& commands, const GpuInstances& instances, Vec3 cameraPosition,
                               const FrustumPlanes& frustum) {
    if (instances.meshletCandidateCount() == 0) {
        return;
    }
    MeshletCullPushConstants pc{};
    pc.candidateBufferIndex = instances.meshletCandidateBufferIndex();
    pc.commandBufferIndex = instances.meshletCommandBufferIndex();
    pc.countBufferIndex = instances.meshletCountBufferIndex();
    pc.visibleBufferIndex = instances.meshletVisibleBufferIndex();
    pc.cameraPosition = cameraPosition;
    pc.candidateCount = instances.meshletCandidateCount();
    pc.frustum = frustum;
    commands.bindComputePipeline(m_meshletCullPipeline);
    commands.setPushConstants(&pc, sizeof(pc));
    const u32 groups = (pc.candidateCount + kMeshletCullWorkgroupSize - 1u) / kMeshletCullWorkgroupSize;
    commands.dispatch(groups, 1, 1);
}

void PbrRenderer::drawMeshletsIndirect(rhi::CommandList& commands, const GpuInstances& instances) {
    if (instances.meshletCandidateCount() == 0) {
        return;
    }
    PbrPushConstants pc{};
    pc.frameBufferIndex = m_frameBufferIndex;
    pc.materialBufferIndex = m_materialBufferIndex;
    pc.flags = 4u;  // instanced: read transform, material and flags from the GPU instance buffer
    pc.instanceBufferIndex = instances.instanceBufferIndex();

    const Mesh& merged = instances.mergedMesh();
    commands.bindPipeline(m_pbrPipeline);
    commands.bindVertexBuffer(0, merged.vertexBuffer, 0);
    commands.bindIndexBuffer(instances.meshletFlatIndexBuffer(), rhi::IndexType::Uint32, 0);
    commands.setPushConstants(&pc, sizeof(pc));

    constexpr u32 kStride = sizeof(rhi::DrawIndexedIndirectCommand);
    if (gpuCullingCountDriven()) {
        commands.drawIndexedIndirectCount(instances.meshletCommandBuffer(), 0, instances.meshletCountBuffer(),
                                          0, instances.meshletCandidateCount(), kStride);
    } else {
        // Slots past visibleCount were cleared to zero by clearMeshletCullBuffers(), so drawing
        // every capacity slot issues only zero-index no-op commands beyond the visible count.
        for (u32 i = 0; i < instances.meshletCandidateCount(); ++i) {
            commands.drawIndexedIndirect(instances.meshletCommandBuffer(), static_cast<usize>(i) * kStride, 1,
                                         kStride);
        }
    }
}

void PbrRenderer::drawMeshlets(rhi::CommandList& commands, const GpuInstances& instances) {
    if (instances.meshletCandidateCount() == 0 || !m_meshletPipeline.isValid() ||
        activeMeshletPath() != MeshletPath::ForceMesh) {
        return;
    }
    MeshletPushConstants pc{};
    pc.candidateCount = instances.meshletCandidateCount();
    pc.candidateBufferIndex = instances.meshletCandidateBufferIndex();
    pc.visibleBufferIndex = instances.meshletVisibleBufferIndex();
    pc.countBufferIndex = instances.meshletCountBufferIndex();
    pc.meshletBufferIndex = instances.meshletTableBufferIndex();
    pc.meshletVertIndexBufferIndex = instances.meshletVertexIndexBufferIndex();
    pc.meshletTriWordBufferIndex = instances.meshletPackedTriangleBufferIndex();
    pc.meshletSourceVertexBufferIndex = instances.meshletSourceVertexBufferIndex();
    pc.frameBufferIndex = m_frameBufferIndex;
    pc.materialBufferIndex = m_materialBufferIndex;
    pc.materialIndex = 0;
    pc.flags = 4u;
    pc.instanceBufferIndex = instances.instanceBufferIndex();

    commands.bindPipeline(m_meshletPipeline);
    commands.setPushConstants(&pc, sizeof(pc));
    const u32 groups = (instances.meshletCandidateCount() + kMeshletTaskThreads - 1u) / kMeshletTaskThreads;
    commands.drawMeshTasks(groups, 1, 1);
}

void PbrRenderer::drawTonemap(rhi::CommandList& commands, rhi::TextureHandle hdrColor,
                              rhi::TextureHandle backbuffer) {
    TonemapPushConstants pc{.hdrTextureIndex = m_device.bindlessIndex(hdrColor),
                            .samplerIndex = m_desc.skySamplerIndex,
                            .exposureEV = m_lastFrame.renderParams.x,
                            .tonemapOperator = static_cast<u32>(m_lastFrame.renderParams.y)};
    commands.bindPipeline(m_tonemapPipeline);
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
