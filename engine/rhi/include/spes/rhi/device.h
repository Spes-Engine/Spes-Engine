#pragma once

#include <memory>

#include "spes/core/result.h"
#include "spes/core/types.h"
#include "spes/rhi/types.h"

namespace spes::rhi {

enum class DeviceType : u8 { Other, IntegratedGpu, DiscreteGpu, VirtualGpu, Cpu };

struct DeviceInfo {
    char name[256] = {};
    DeviceType type = DeviceType::Other;
    u32 vendorId = 0;
    u32 apiMajor = 0;
    u32 apiMinor = 0;
    u32 apiPatch = 0;
    bool drawIndirectCount = false;     // drawIndexedIndirectCount() is available (Vulkan 1.2 core feature)
    bool meshShadersSupported = false;  // VK_EXT_mesh_shader with taskShader and meshShader features
};

// Records GPU commands. Obtain one from Device::createCommandList(), then:
//
//     commands->begin();
//     ... record ...
//     if (Result<void> result = commands->end(); !result) { ... }
//     device.submit(*commands);
//
// Recording mistakes (an invalid handle, a resource in the wrong state, ...) are logged, the offending
// command is skipped, and end() then returns an error. A command list must be destroyed before the
// device that created it. Not thread-safe; use one command list per thread.
class CommandList {
public:
    virtual ~CommandList() = default;

    virtual void begin() = 0;
    virtual Result<void> end() = 0;

    // Moves a resource into `newState`, emitting whatever barrier is needed. The previous state is
    // tracked automatically, so command lists must be submitted in the order they were recorded.
    virtual void transition(BufferHandle buffer, ResourceState newState) = 0;
    virtual void transition(TextureHandle texture, ResourceState newState) = 0;

    // Copies. Buffers must be in CopySource / CopyDest, textures likewise.
    virtual void copyBuffer(BufferHandle source, BufferHandle destination, usize sizeBytes,
                            usize sourceOffset, usize destinationOffset) = 0;
    // Whole texture mip level, tightly packed rows, no padding. `bufferOffset` allows copying several
    // mip levels from a single staging buffer; it must be 4-byte aligned.
    virtual void copyBufferToTexture(BufferHandle source, TextureHandle destination, u32 mipLevel = 0,
                                     usize bufferOffset = 0, u32 arrayLayer = 0) = 0;
    virtual void copyTextureToBuffer(TextureHandle source, BufferHandle destination) = 0;

    // Blits mip 0 down the full chain of a texture with mipLevels > 1. Must be called outside a render
    // pass with the texture in CopySource or CopyDest; leaves the whole texture in ShaderRead (mip-level
    // layouts are managed internally). Fails if the format cannot be linearly blitted.
    virtual void generateMips(TextureHandle texture) = 0;

    // Fills a buffer with the 32-bit `value` (for example zeroing a visible-count counter). The buffer
    // must be in CopyDest and created with BufferUsage::CopyDest. Recorded outside a render pass.
    virtual void clearBuffer(BufferHandle buffer, u32 value) = 0;

    // Attachments must be in the RenderTarget (color) or DepthWrite (depth) state. Beginning a pass
    // sets the viewport and scissor to cover the attachments.
    virtual void beginRendering(const RenderPassDesc& pass) = 0;
    virtual void endRendering() = 0;

    virtual void setViewport(f32 x, f32 y, f32 width, f32 height, f32 minDepth, f32 maxDepth) = 0;
    virtual void setScissor(i32 x, i32 y, u32 width, u32 height) = 0;

    virtual void bindPipeline(PipelineHandle pipeline) = 0;
    virtual void bindComputePipeline(PipelineHandle pipeline) = 0;
    virtual void bindVertexBuffer(u32 slot, BufferHandle buffer, usize offsetBytes) = 0;
    virtual void bindIndexBuffer(BufferHandle buffer, IndexType indexType, usize offsetBytes) = 0;
    // Updates the bound pipeline's push constants (at offset 0). `sizeBytes` must be a multiple of 4
    // and no larger than the pipeline's pushConstantBytes; works for graphics and compute pipelines.
    virtual void setPushConstants(const void* data, u32 sizeBytes) = 0;

    virtual void draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance) = 0;
    virtual void drawIndexed(u32 indexCount, u32 instanceCount, u32 firstIndex, i32 vertexOffset,
                             u32 firstInstance) = 0;

    // Indirect draws read their arguments from a buffer in ResourceState::IndirectArgument (stride is
    // usually sizeof(DrawIndexedIndirectCommand) = 20). The count-driven variant uses the first u32 of
    // `countBuffer` at `countOffset` and draws at most `maxDrawCount` commands.
    virtual void drawIndexedIndirect(BufferHandle args, usize offset, u32 drawCount, u32 stride) = 0;
    virtual void drawIndexedIndirectCount(BufferHandle args, usize offset, BufferHandle countBuffer,
                                          usize countOffset, u32 maxDrawCount, u32 stride) = 0;

    // Mesh-shader draw: launches groupsX * groupsY * groupsZ task workgroups (when the pipeline has a
    // task shader) or mesh workgroups (when it does not). Needs an active render pass and a mesh
    // pipeline bound with bindPipeline(). Not supported when !DeviceInfo::meshShadersSupported.
    virtual void drawMeshTasks(u32 groupsX, u32 groupsY = 1, u32 groupsZ = 1) = 0;

    // Compute dispatch. The bound pipeline must be a compute pipeline and no render pass may be active.
    virtual void dispatch(u32 groupsX, u32 groupsY = 1, u32 groupsZ = 1) = 0;
    virtual void dispatchIndirect(BufferHandle args, usize offset) = 0;
};

// The graphics device: creates resources and submits work. Resource creation functions return an
// error instead of throwing; destroy functions ignore invalid or stale handles.
//
// submit() runs a command list and waits for it to finish, which suits offscreen work, tools, and
// tests. Interactive rendering uses the asynchronous frame loop (beginFrame / endFrame) below.
class Device {
public:
    virtual ~Device() = default;

    virtual const DeviceInfo& info() const = 0;

    virtual Result<BufferHandle> createBuffer(const BufferDesc& desc) = 0;
    virtual void destroyBuffer(BufferHandle buffer) = 0;
    // Persistently mapped pointer for Upload and Readback buffers; nullptr otherwise.
    virtual void* mapBuffer(BufferHandle buffer) = 0;
    // Call after CPU writes to an Upload buffer (before submit) and before CPU reads of a Readback
    // buffer (after the GPU finished). Harmless on memory that is coherent.
    virtual void flushBuffer(BufferHandle buffer) = 0;
    virtual void invalidateBuffer(BufferHandle buffer) = 0;

    virtual Result<TextureHandle> createTexture(const TextureDesc& desc) = 0;
    virtual void destroyTexture(TextureHandle texture) = 0;

    // Samplers, sampled textures and storage buffers occupy slots in a global bindless descriptor set
    // (set 0: binding 0 = 2D texture array, 1 = sampler array, 2 = cube texture array,
    // 3 = frame data storage buffer array, 4 = material data storage buffer array,
    // 5 = 2D-array texture array, 6 = GPU instance storage buffer array,
    // 7 = indirect command storage buffer array, 8 = visible counter storage buffer array,
    // 9 = mesh metadata storage buffer array),
    // available to every graphics and compute pipeline. bindlessIndex() returns the slot in the array
    // matching the resource kind: cube textures use binding 2, 2D-array textures
    // (arrayLayers > 1) binding 5, all other sampled textures binding 0, and buffers with
    // BufferUsage::Storage share one slot across bindings 3, 4, 6, 7, 8 and 9. Slots are only reused
    // once in-flight frames can no longer read them.
    virtual Result<SamplerHandle> createSampler(const SamplerDesc& desc) = 0;
    virtual void destroySampler(SamplerHandle sampler) = 0;
    virtual u32 bindlessIndex(TextureHandle texture) const = 0;
    virtual u32 bindlessIndex(SamplerHandle sampler) const = 0;
    virtual u32 bindlessIndex(BufferHandle buffer) const = 0;

    virtual Result<ShaderHandle> createShader(const ShaderDesc& desc) = 0;
    virtual void destroyShader(ShaderHandle shader) = 0;

    virtual Result<PipelineHandle> createGraphicsPipeline(const GraphicsPipelineDesc& desc) = 0;
    virtual Result<PipelineHandle> createComputePipeline(const ComputePipelineDesc& desc) = 0;
    // Returns ErrorCode::Unsupported when info().meshShadersSupported is false.
    virtual Result<PipelineHandle> createMeshPipeline(const MeshPipelineDesc& desc) = 0;
    virtual void destroyPipeline(PipelineHandle pipeline) = 0;

    virtual Result<std::unique_ptr<CommandList>> createCommandList() = 0;
    // Submits the recorded commands and waits for them to finish.
    virtual Result<void> submit(CommandList& commands) = 0;
    virtual void waitIdle() = 0;

    // ---- Presentation -----------------------------------------------------------------------------
    //
    // Frame loop:
    //
    //     Result<TextureHandle> backbuffer = device.beginFrame(swapchain);
    //     if (!backbuffer) { /* OutOfDate: resizeSwapchain(), then skip this frame */ }
    //     CommandList& commands = *lists[device.frameSlot()];
    //     commands.begin();
    //     commands.transition(backbuffer.value(), ResourceState::RenderTarget);
    //     ... render into the backbuffer ...
    //     Result<void> presented = device.endFrame(swapchain, commands);   // do not call end() yourself
    //
    // The CPU may run ahead of the GPU by framesInFlight() frames. beginFrame() waits when it would run
    // further ahead, and guarantees that the command list you used framesInFlight() frames ago (index
    // frameSlot()) is finished and may be recorded again. endFrame() moves the backbuffer to the Present
    // state, ends and submits the list, and presents. Destroying resources is safe at any time: the
    // backend delays freeing them until the GPU is done with them.

    // Creates a swapchain for a window. Fails with Unsupported if the device cannot present.
    virtual Result<SwapchainHandle> createSwapchain(const SwapchainDesc& desc) = 0;
    // Waits for the GPU to go idle, then destroys the swapchain.
    virtual void destroySwapchain(SwapchainHandle swapchain) = 0;
    // Recreates the swapchain for a new drawable size (pixels). The format may not change, but the
    // backbuffer handles do. Fails (OutOfRange) for a zero size, for example while minimized. Must not
    // be called between beginFrame() and endFrame().
    virtual Result<void> resizeSwapchain(SwapchainHandle swapchain, u32 width, u32 height) = 0;
    virtual SwapchainInfo swapchainInfo(SwapchainHandle swapchain) const = 0;

    virtual u32 framesInFlight() const = 0;

    // Starts a frame and returns this frame's backbuffer (a texture in the Undefined state, usable as
    // a RenderTarget, and as a CopySource when the surface allows it). Only one frame can be open at a
    // time. Returns ErrorCode::OutOfDate when the swapchain no longer matches its window; resize it and
    // try again next frame.
    virtual Result<TextureHandle> beginFrame(SwapchainHandle swapchain) = 0;
    // Index (0 to framesInFlight() - 1) of the open frame, for choosing a per-frame command list.
    virtual u32 frameSlot() const = 0;
    // Finishes the frame: `commands` must still be recording (begun, not ended). If it contains
    // recording errors the frame is still presented (cleared to whatever it was) and the error is
    // returned. Also returns OutOfDate if the swapchain became outdated while presenting.
    virtual Result<void> endFrame(SwapchainHandle swapchain, CommandList& commands) = 0;

    // Number of errors reported by the graphics API's validation tooling (0 when it is disabled).
    virtual u32 diagnosticErrorCount() const = 0;
};

}  // namespace spes::rhi
