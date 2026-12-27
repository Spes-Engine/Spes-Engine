#include "spes/editor/imgui_renderer.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "imgui.h"

#include "spes/core/assert.h"
#include "spes/core/memory.h"
#include "spes/core/memory_resource.h"
#include "spes/platform/filesystem.h"
#include "spes/render/upload.h"

namespace spes::editor {

struct PendingDraw {
    u32 indexCount = 0;
    u32 firstIndex = 0;
    i32 vertexOffset = 0;
    u32 textureIndex = 0;
    f32 clipX = 0.0f;
    f32 clipY = 0.0f;
    f32 clipW = 0.0f;
    f32 clipH = 0.0f;
};

struct FrameUpload {
    rhi::BufferHandle vertexBuffer;
    rhi::BufferHandle indexBuffer;
    usize vertexCapacity = 0;
    usize indexCapacity = 0;
};

namespace {

#ifndef SPES_EDITOR_SHADER_DIR
#define SPES_EDITOR_SHADER_DIR ""
#endif

struct ImguiPushConstants {
    u32 textureIndex;
    u32 samplerIndex;
    f32 displaySizeX;
    f32 displaySizeY;
};
static_assert(sizeof(ImguiPushConstants) == 16, "unexpected ImguiPushConstants size");

Result<std::vector<u32>> readEditorSpirv(const char* stem) {
    const std::string path = std::string(SPES_EDITOR_SHADER_DIR) + "/" + stem + ".spv";
    AllocatorResource resource(defaultAllocator());
    std::pmr::vector<u8> bytes(&resource);
    Result<void> read = readFileBytes(path, bytes);
    if (!read) {
        return read.error();
    }
    if (bytes.empty() || bytes.size() % sizeof(u32) != 0) {
        return makeError(ErrorCode::InvalidData, "compiled editor shader has an invalid size");
    }
    std::vector<u32> code(bytes.size() / sizeof(u32));
    std::memcpy(code.data(), bytes.data(), bytes.size());
    return code;
}

Result<rhi::BufferHandle> createUploadBuffer(rhi::Device& device, usize capacity, rhi::BufferUsage usage,
                                             const char* debugName) {
    return device.createBuffer(
        {.size = capacity, .usage = usage, .memory = rhi::MemoryType::Upload, .debugName = debugName});
}

}  // namespace

void ImguiRendererDeleter::operator()(ImguiRenderer* ptr) const {
    destroy(defaultAllocator(), ptr);
}

ImguiRenderer::ImguiRenderer(rhi::Device& device, rhi::Format backbufferFormat)
    : m_device(device), m_backbufferFormat(backbufferFormat) {}

ImguiRenderer::~ImguiRenderer() {
    for (FrameUpload& frame : m_frames) {
        if (frame.vertexBuffer.isValid()) {
            m_device.destroyBuffer(frame.vertexBuffer);
        }
        if (frame.indexBuffer.isValid()) {
            m_device.destroyBuffer(frame.indexBuffer);
        }
    }
    if (m_fontTexture.isValid()) {
        m_device.destroyTexture(m_fontTexture);
    }
    if (m_sampler.isValid()) {
        m_device.destroySampler(m_sampler);
    }
    if (m_pipeline.isValid()) {
        m_device.destroyPipeline(m_pipeline);
    }
    if (m_shader.isValid()) {
        m_device.destroyShader(m_shader);
    }
}

Result<ImguiRendererPtr> ImguiRenderer::create(rhi::Device& device, rhi::Format backbufferFormat) {
    ImguiRendererPtr renderer(spes::create<ImguiRenderer>(defaultAllocator(), device, backbufferFormat),
                              ImguiRendererDeleter{});
    if (!renderer) {
        return makeError(ErrorCode::OutOfMemory, "could not allocate the ImGui renderer");
    }
    Result<std::vector<u32>> spirv = readEditorSpirv("imgui");
    if (!spirv) {
        return spirv.error();
    }
    Result<rhi::ShaderHandle> shader =
        device.createShader({.code = spirv.value().data(),
                             .codeSizeBytes = spirv.value().size() * sizeof(u32),
                             .debugName = "imgui_shader"});
    if (!shader) {
        return shader.error();
    }
    renderer->m_shader = shader.value();

    Result<rhi::SamplerHandle> sampler = device.createSampler({.minFilter = rhi::Filter::Linear,
                                                               .magFilter = rhi::Filter::Linear,
                                                               .addressU = rhi::AddressMode::ClampToEdge,
                                                               .addressV = rhi::AddressMode::ClampToEdge,
                                                               .debugName = "imgui_clamp"});
    if (!sampler) {
        return sampler.error();
    }
    renderer->m_sampler = sampler.value();
    renderer->m_samplerIndex = device.bindlessIndex(sampler.value());
    if (renderer->m_samplerIndex == rhi::kInvalidBindlessIndex) {
        return makeError(ErrorCode::OutOfRange, "ImGui sampler has no bindless index");
    }

    rhi::GraphicsPipelineDesc desc;
    desc.vertexShader = shader.value();
    desc.vertexEntry = "vsMain";
    desc.fragmentShader = shader.value();
    desc.fragmentEntry = "fsMain";
    desc.vertexBindings[0] = {.stride = sizeof(ImDrawVert)};
    desc.vertexBindingCount = 1;
    desc.vertexAttributes[0] = {
        .location = 0, .binding = 0, .format = rhi::Format::RG32Float, .offset = offsetof(ImDrawVert, pos)};
    desc.vertexAttributes[1] = {
        .location = 1, .binding = 0, .format = rhi::Format::RG32Float, .offset = offsetof(ImDrawVert, uv)};
    desc.vertexAttributes[2] = {
        .location = 2, .binding = 0, .format = rhi::Format::RGBA8Unorm, .offset = offsetof(ImDrawVert, col)};
    desc.vertexAttributeCount = 3;
    desc.topology = rhi::PrimitiveTopology::TriangleList;
    desc.cullMode = rhi::CullMode::None;
    desc.frontFace = rhi::FrontFace::CounterClockwise;
    desc.blendEnable = true;
    desc.colorFormats[0] = backbufferFormat;
    desc.colorFormatCount = 1;
    desc.pushConstantBytes = sizeof(ImguiPushConstants);
    desc.debugName = "imgui_overlay";
    Result<rhi::PipelineHandle> pipeline = device.createGraphicsPipeline(desc);
    if (!pipeline) {
        return pipeline.error();
    }
    renderer->m_pipeline = pipeline.value();
    renderer->m_frames.resize(std::max(1u, device.framesInFlight()));
    return renderer;
}

Result<void> ImguiRenderer::uploadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    if (pixels == nullptr || width <= 0 || height <= 0) {
        return makeError(ErrorCode::InvalidData, "ImGui font atlas is empty");
    }
    if (m_fontTexture.isValid()) {
        m_device.destroyTexture(m_fontTexture);
        m_fontTexture = {};
    }
    Result<rhi::TextureHandle> texture =
        render::uploadTexture(m_device, pixels, static_cast<usize>(width) * static_cast<usize>(height) * 4u,
                              {.width = static_cast<u32>(width),
                               .height = static_cast<u32>(height),
                               .format = rhi::Format::RGBA8Srgb,
                               .usage = rhi::TextureUsage::Sampled,
                               .debugName = "imgui_font_atlas"},
                              false);
    if (!texture) {
        return texture.error();
    }
    m_fontTexture = texture.value();
    m_fontIndex = m_device.bindlessIndex(m_fontTexture);
    if (m_fontIndex == rhi::kInvalidBindlessIndex) {
        return makeError(ErrorCode::OutOfRange, "ImGui font texture has no bindless index");
    }
    // Use a sentinel ImTextureID that cannot collide with a bindless index used by the viewport image.
    io.Fonts->SetTexID(static_cast<ImTextureID>(0xFFFFFFFFFFFFFFFFull));
    return {};
}

bool ImguiRenderer::ensureBuffers(usize vertexBytes, usize indexBytes) {
    const u32 slot = m_device.frameSlot();
    if (slot >= m_frames.size()) {
        m_frames.resize(static_cast<usize>(slot) + 1u);
    }
    FrameUpload& frame = m_frames[slot];
    if (frame.vertexCapacity >= vertexBytes && frame.indexCapacity >= indexBytes &&
        frame.vertexBuffer.isValid() && frame.indexBuffer.isValid()) {
        return true;
    }
    if (frame.vertexBuffer.isValid()) {
        m_device.destroyBuffer(frame.vertexBuffer);
    }
    if (frame.indexBuffer.isValid()) {
        m_device.destroyBuffer(frame.indexBuffer);
    }
    const usize newVertexCapacity = std::max(vertexBytes, static_cast<usize>(64u * 1024u));
    const usize newIndexCapacity = std::max(indexBytes, static_cast<usize>(16u * 1024u));
    Result<rhi::BufferHandle> vertex =
        createUploadBuffer(m_device, newVertexCapacity, rhi::BufferUsage::Vertex, "imgui_vertices");
    Result<rhi::BufferHandle> index =
        createUploadBuffer(m_device, newIndexCapacity, rhi::BufferUsage::Index, "imgui_indices");
    if (!vertex || !index) {
        if (vertex) {
            m_device.destroyBuffer(vertex.value());
        }
        if (index) {
            m_device.destroyBuffer(index.value());
        }
        frame.vertexBuffer = {};
        frame.indexBuffer = {};
        frame.vertexCapacity = 0;
        frame.indexCapacity = 0;
        return false;
    }
    frame.vertexBuffer = vertex.value();
    frame.indexBuffer = index.value();
    frame.vertexCapacity = newVertexCapacity;
    frame.indexCapacity = newIndexCapacity;
    return true;
}

Result<void> ImguiRenderer::prepare(ImDrawData* drawData, rhi::CommandList& commands) {
    if (drawData == nullptr) {
        return {};
    }
    m_pending.clear();
    if (drawData->TotalVtxCount == 0 || drawData->TotalIdxCount == 0) {
        return {};
    }
    ImGuiIO& io = ImGui::GetIO();
    const usize vertexBytes = static_cast<usize>(drawData->TotalVtxCount) * sizeof(ImDrawVert);
    const usize indexBytes = static_cast<usize>(drawData->TotalIdxCount) * sizeof(ImDrawIdx);
    if (!ensureBuffers(vertexBytes, indexBytes)) {
        return makeError(ErrorCode::OutOfMemory, "could not allocate ImGui upload buffers");
    }
    FrameUpload& frame = m_frames[m_device.frameSlot()];
    auto* vertexDst = static_cast<ImDrawVert*>(m_device.mapBuffer(frame.vertexBuffer));
    auto* indexDst = static_cast<ImDrawIdx*>(m_device.mapBuffer(frame.indexBuffer));
    if (vertexDst == nullptr || indexDst == nullptr) {
        return makeError(ErrorCode::OutOfMemory, "could not map ImGui upload buffers");
    }
    usize vertexOffset = 0;
    usize indexOffset = 0;
    m_pending.reserve(static_cast<usize>(drawData->CmdListsCount) * 4u);
    for (int listIndex = 0; listIndex < drawData->CmdListsCount; ++listIndex) {
        const ImDrawList* list = drawData->CmdLists[listIndex];
        if (list->VtxBuffer.empty() || list->IdxBuffer.empty()) {
            continue;
        }
        std::memcpy(vertexDst + vertexOffset, list->VtxBuffer.Data,
                    static_cast<usize>(list->VtxBuffer.size()) * sizeof(ImDrawVert));
        std::memcpy(indexDst + indexOffset, list->IdxBuffer.Data,
                    static_cast<usize>(list->IdxBuffer.size()) * sizeof(ImDrawIdx));
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            if (cmd.ElemCount == 0 || cmd.UserCallback != nullptr) {
                continue;
            }
            const ImTextureID texId = cmd.GetTexID();
            const auto textureIndex =
                texId == io.Fonts->TexRef.GetTexID() ? m_fontIndex : static_cast<u32>(texId);
            m_pending.push_back(PendingDraw{
                .indexCount = cmd.ElemCount,
                .firstIndex = static_cast<u32>(indexOffset) + cmd.IdxOffset,
                .vertexOffset = static_cast<i32>(vertexOffset),
                .textureIndex = textureIndex,
                .clipX = cmd.ClipRect.x,
                .clipY = cmd.ClipRect.y,
                .clipW = cmd.ClipRect.z - cmd.ClipRect.x,
                .clipH = cmd.ClipRect.w - cmd.ClipRect.y,
            });
        }
        vertexOffset += static_cast<usize>(list->VtxBuffer.size());
        indexOffset += static_cast<usize>(list->IdxBuffer.size());
    }
    m_device.flushBuffer(frame.vertexBuffer);
    m_device.flushBuffer(frame.indexBuffer);
    commands.transition(frame.vertexBuffer, rhi::ResourceState::VertexBuffer);
    commands.transition(frame.indexBuffer, rhi::ResourceState::IndexBuffer);
    return {};
}

void ImguiRenderer::draw(rhi::CommandList& commands) {
    const u32 slot = m_device.frameSlot();
    if (m_pending.empty() || slot >= m_frames.size()) {
        return;
    }
    const FrameUpload& frame = m_frames[slot];
    const f32 width = ImGui::GetIO().DisplaySize.x;
    const f32 height = ImGui::GetIO().DisplaySize.y;
    commands.setViewport(0.0f, 0.0f, width, height, 0.0f, 1.0f);
    commands.bindPipeline(m_pipeline);
    commands.bindVertexBuffer(0, frame.vertexBuffer, 0);
    commands.bindIndexBuffer(frame.indexBuffer, rhi::IndexType::Uint16, 0);
    const ImguiPushConstants push{.textureIndex = m_fontIndex,
                                  .samplerIndex = m_samplerIndex,
                                  .displaySizeX = width,
                                  .displaySizeY = height};
    for (const PendingDraw& pending : m_pending) {
        if (pending.clipW <= 0.0f || pending.clipH <= 0.0f) {
            continue;
        }
        commands.setScissor(static_cast<i32>(std::max(0.0f, pending.clipX)),
                            static_cast<i32>(std::max(0.0f, pending.clipY)), static_cast<u32>(pending.clipW),
                            static_cast<u32>(pending.clipH));
        ImguiPushConstants cmdPush = push;
        cmdPush.textureIndex = pending.textureIndex;
        commands.setPushConstants(&cmdPush, sizeof(cmdPush));
        commands.drawIndexed(pending.indexCount, 1, pending.firstIndex, pending.vertexOffset, 0);
    }
}

}  // namespace spes::editor
