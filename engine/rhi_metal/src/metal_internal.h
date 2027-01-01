#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "spes/core/result.h"
#include "spes/core/types.h"
#include "spes/rhi/device.h"
#include "spes/rhi/handle_pool.h"
#include "spes/rhi/types.h"
#include "spes/rhi_metal/metal_device.h"

using namespace spes;

// Must match the capacities in engine/render/shaders/spes_bindless.slang (SPES_METAL_*).
inline constexpr u32 kMetalTextures = 64;
inline constexpr u32 kMetalSamplers = 16;
inline constexpr u32 kMetalCubes = 16;
inline constexpr u32 kMetalArrayTextures = 16;
inline constexpr u32 kMetalBuffers = 32;

namespace spes::rhi_metal {

// All void* members hold a +1 retained Objective-C object. Use retainObjC/releaseObjC in the .mm
// files; no Objective-C types are allowed in headers.
struct MetalBuffer {
    void* object = nullptr;  // id<MTLBuffer>
    rhi::BufferDesc desc{};
    rhi::ResourceState state = rhi::ResourceState::Undefined;
    u32 bindlessSlot = rhi::kInvalidBindlessIndex;
    u64 serial = 0;
};

struct MetalTexture {
    void* object = nullptr;  // id<MTLTexture>
    rhi::TextureDesc desc{};
    rhi::ResourceState state = rhi::ResourceState::Undefined;
    u32 bindlessSlot = rhi::kInvalidBindlessIndex;
    u64 serial = 0;
    bool owned = true;  // false for swapchain backbuffers
};

struct MetalSampler {
    void* object = nullptr;  // id<MTLSamplerState>
    u32 bindlessSlot = rhi::kInvalidBindlessIndex;
    u64 serial = 0;
};

struct MetalShader {
    void* object = nullptr;  // id<MTLLibrary>
    u32 computeThreadGroupSize = 0;
    u64 serial = 0;
};

enum class PipelineKind : u8 { Graphics, Compute, Mesh };

struct MetalPipeline {
    void* object = nullptr;      // id<MTLRenderPipelineState> / id<MTLComputePipelineState>
    void* depthState = nullptr;  // id<MTLDepthStencilState> for graphics/mesh pipelines
    PipelineKind kind = PipelineKind::Graphics;
    u32 pushConstantBytes = 0;
    u32 threadGroupSize = 64;  // compute workgroup X size from [numthreads]
    u32 topology = 0;          // MTLPrimitiveType for graphics pipelines
    u32 cullMode = 0;          // MTLCullMode; encoder state in Metal (not pipeline state)
    u32 winding = 0;           // MTLWinding; encoder state in Metal (not pipeline state)
    bool hasTaskStage = false;
    u64 serial = 0;
};

struct MetalSwapchain {
    void* layer = nullptr;  // CAMetalLayer*
    u32 width = 0;
    u32 height = 0;
    rhi::Format format = rhi::Format::Undefined;
    u32 imageCount = 0;
    bool vsync = true;
};

struct PendingDeletion {
    u64 serial = 0;
    void* object = nullptr;
};

struct PendingSlot {
    u64 serial = 0;
    u32 slot = 0;
};

class SlotPool {
public:
    explicit SlotPool(u32 capacity) : m_capacity(capacity) {}

    u32 allocate() {
        if (!m_free.empty()) {
            const u32 slot = m_free.back();
            m_free.pop_back();
            ++m_live;
            return slot;
        }
        if (m_highWater >= m_capacity) {
            return rhi::kInvalidBindlessIndex;
        }
        ++m_live;
        return m_highWater++;
    }

    void release(u32 slot) {
        if (slot < m_highWater) {
            m_free.push_back(slot);
            --m_live;
        }
    }

    u32 liveCount() const { return m_live; }

private:
    std::vector<u32> m_free;
    u32 m_highWater = 0;
    u32 m_live = 0;
    u32 m_capacity = 0;
};

// Shared RHI validation rules, identical to the Vulkan backend's contract.
bool isBufferState(rhi::ResourceState state);
bool isTextureState(rhi::ResourceState state);
bool bufferUsageAllows(rhi::BufferUsage usage, rhi::ResourceState state);
bool textureUsageAllows(rhi::TextureUsage usage, rhi::ResourceState state);

class MetalCommandList;

class MetalDevice final : public rhi::Device {
public:
    explicit MetalDevice(const MetalDeviceDesc& desc);
    ~MetalDevice() override;

    bool initialize();

    const rhi::DeviceInfo& info() const override { return m_info; }

    Result<rhi::BufferHandle> createBuffer(const rhi::BufferDesc& desc) override;
    void destroyBuffer(rhi::BufferHandle buffer) override;
    void* mapBuffer(rhi::BufferHandle buffer) override;
    void flushBuffer(rhi::BufferHandle buffer) override;
    void invalidateBuffer(rhi::BufferHandle buffer) override;

    Result<rhi::TextureHandle> createTexture(const rhi::TextureDesc& desc) override;
    void destroyTexture(rhi::TextureHandle texture) override;

    Result<rhi::SamplerHandle> createSampler(const rhi::SamplerDesc& desc) override;
    void destroySampler(rhi::SamplerHandle sampler) override;
    u32 bindlessIndex(rhi::TextureHandle texture) const override;
    u32 bindlessIndex(rhi::SamplerHandle sampler) const override;
    u32 bindlessIndex(rhi::BufferHandle buffer) const override;

    Result<rhi::ShaderHandle> createShader(const rhi::ShaderDesc& desc) override;
    void destroyShader(rhi::ShaderHandle shader) override;

    Result<rhi::PipelineHandle> createGraphicsPipeline(const rhi::GraphicsPipelineDesc& desc) override;
    Result<rhi::PipelineHandle> createComputePipeline(const rhi::ComputePipelineDesc& desc) override;
    Result<rhi::PipelineHandle> createMeshPipeline(const rhi::MeshPipelineDesc& desc) override;
    void destroyPipeline(rhi::PipelineHandle pipeline) override;

    Result<std::unique_ptr<rhi::CommandList>> createCommandList() override;
    Result<void> submit(rhi::CommandList& commands) override;
    void waitIdle() override;

    Result<rhi::SwapchainHandle> createSwapchain(const rhi::SwapchainDesc& desc) override;
    void destroySwapchain(rhi::SwapchainHandle swapchain) override;
    Result<void> resizeSwapchain(rhi::SwapchainHandle swapchain, u32 width, u32 height) override;
    rhi::SwapchainInfo swapchainInfo(rhi::SwapchainHandle swapchain) const override;
    u32 framesInFlight() const override { return 2; }

    Result<rhi::TextureHandle> beginFrame(rhi::SwapchainHandle swapchain) override;
    u32 frameSlot() const override;
    Result<void> endFrame(rhi::SwapchainHandle swapchain, rhi::CommandList& commands) override;
    u32 diagnosticErrorCount() const override { return m_diagnosticErrors.load(); }

    // ---- Internal API used by MetalCommandList -----------------------------------------------------
    MetalBuffer* getBuffer(rhi::BufferHandle handle) { return m_buffers.get(handle); }
    MetalTexture* getTexture(rhi::TextureHandle handle) { return m_textures.get(handle); }
    MetalSampler* getSampler(rhi::SamplerHandle handle) { return m_samplers.get(handle); }
    MetalShader* getShader(rhi::ShaderHandle handle) { return m_shaders.get(handle); }
    MetalPipeline* getPipeline(rhi::PipelineHandle handle) { return m_pipelines.get(handle); }
    MetalSwapchain* getSwapchain(rhi::SwapchainHandle handle) { return m_swapchains.get(handle); }

    void* deviceHandle() const { return m_device; }
    void* queueHandle() const { return m_queue; }
    void* indirectPrepPipeline() const { return m_indirectPrepPipeline; }
    void* readbackPipeline(rhi::Format format) const;
    void* scratchIndirectBuffer(u32 bytes);
    u64 frameSerial() const { return m_serial; }
    u32 activeFrameSlot() const { return m_frameIndex; }
    void recordDiagnosticError() { ++m_diagnosticErrors; }
    bool validationEnabled() const { return m_desc.enableValidation; }

    // Ensures the argument buffer for `slot` reflects the current bindless tables and returns the
    // id<MTLBuffer> (as void*). Also refreshes m_boundResources for useResource calls.
    void* argumentBuffer(u32 slot);
    // Non-owning Objective-C resource pointers referenced by the active argument buffer.
    const std::vector<void*>& boundResources() const { return m_boundResources; }
    // 0 and 1 belong to the two in-flight presentation frames; 2 is for offscreen submits.
    u32 argumentBufferSlot() const { return m_frameOpen ? m_openFrameIndex : 2; }

    // Commits a command buffer. `drawable` is non-null for a presentation frame.
    Result<void> commitCommands(MetalCommandList& list, void* drawable);
    void retireBackbuffer(rhi::TextureHandle handle, void* texture);

private:
    void shutdown();
    void flushDeletions();
    void retire(void* object, u64 serial);
    void retireSlot(SlotPool& pool, std::vector<PendingSlot>& pending, u32 slot);
    void releaseSlot(SlotPool& pool, std::vector<PendingSlot>& pending, u32 slot);
    void markBindlessDirty();
    void encodeArgumentBuffer(u32 slot);
    void waitForFrameSlot(u32 slot);
    void signalFrameSlot(u32 slot, u64 serial);
    void configureSwapchainLayer(MetalSwapchain& swapchain);
    void buildReadbackPipelines();

    MetalDeviceDesc m_desc;
    rhi::DeviceInfo m_info{};

    void* m_device = nullptr;                // id<MTLDevice>
    void* m_queue = nullptr;                 // id<MTLCommandQueue>
    void* m_argEncoder = nullptr;            // id<MTLArgumentEncoder>
    void* m_indirectPrepPipeline = nullptr;  // id<MTLComputePipelineState>
    void* m_readbackPipelines[16] = {};      // id<MTLComputePipelineState>, indexed by rhi::Format
    void* m_argBuffers[3] = {};              // id<MTLBuffer>, two frame slots + one offscreen slot
    void* m_scratchBuffer = nullptr;         // id<MTLBuffer> for compacted indirect draws
    u32 m_scratchCapacity = 0;

    std::vector<void*> m_boundResources;  // non-owning, refreshed when the argument buffer is encoded
    bool m_argDirty[3] = {true, true, true};

    rhi::HandlePool<MetalBuffer, rhi::BufferHandle> m_buffers;
    rhi::HandlePool<MetalTexture, rhi::TextureHandle> m_textures;
    rhi::HandlePool<MetalSampler, rhi::SamplerHandle> m_samplers;
    rhi::HandlePool<MetalShader, rhi::ShaderHandle> m_shaders;
    rhi::HandlePool<MetalPipeline, rhi::PipelineHandle> m_pipelines;
    rhi::HandlePool<MetalSwapchain, rhi::SwapchainHandle> m_swapchains;

    SlotPool m_textureSlots{kMetalTextures};
    SlotPool m_samplerSlots{kMetalSamplers};
    SlotPool m_cubeSlots{kMetalCubes};
    SlotPool m_arraySlots{kMetalArrayTextures};
    SlotPool m_bufferSlots{kMetalBuffers};

    std::vector<PendingDeletion> m_pendingDeletions;
    std::vector<PendingSlot> m_pendingTextureSlots;
    std::vector<PendingSlot> m_pendingSamplerSlots;
    std::vector<PendingSlot> m_pendingCubeSlots;
    std::vector<PendingSlot> m_pendingArraySlots;
    std::vector<PendingSlot> m_pendingBufferSlots;

    void* m_frameCondition = nullptr;  // NSCondition*
    bool m_frameBusy[2] = {false, false};
    static constexpr u64 kNoWork = ~u64(0);
    u64 m_frameCompletionSerial[2] = {kNoWork, kNoWork};
    u64 m_offscreenCompletedSerial = kNoWork;
    u32 m_frameIndex = 0;
    u64 m_serial = 0;  // monotonically increasing commit serial
    std::atomic<u64> m_completedSerial{0};
    bool m_frameOpen = false;
    u32 m_openFrameIndex = 0;
    rhi::SwapchainHandle m_openSwapchain{};
    rhi::TextureHandle m_openBackbuffer{};
    void* m_openDrawable = nullptr;  // id<CAMetalDrawable>

    std::atomic<u32> m_diagnosticErrors{0};
};

// C++-only declaration of the Metal command list; implemented in metal_commands.mm.
class MetalCommandList final : public rhi::CommandList {
public:
    explicit MetalCommandList(MetalDevice& device);
    ~MetalCommandList() override;

    void begin() override;
    Result<void> end() override;

    void transition(rhi::BufferHandle buffer, rhi::ResourceState newState) override;
    void transition(rhi::TextureHandle texture, rhi::ResourceState newState) override;

    void copyBuffer(rhi::BufferHandle source, rhi::BufferHandle destination, usize sizeBytes,
                    usize sourceOffset, usize destinationOffset) override;
    void copyBufferToTexture(rhi::BufferHandle source, rhi::TextureHandle destination, u32 mipLevel,
                             usize bufferOffset, u32 arrayLayer) override;
    void copyTextureToBuffer(rhi::TextureHandle source, rhi::BufferHandle destination) override;
    void generateMips(rhi::TextureHandle texture) override;
    void clearBuffer(rhi::BufferHandle buffer, u32 value) override;

    void beginRendering(const rhi::RenderPassDesc& pass) override;
    void endRendering() override;
    void setViewport(f32 x, f32 y, f32 width, f32 height, f32 minDepth, f32 maxDepth) override;
    void setScissor(i32 x, i32 y, u32 width, u32 height) override;

    void bindPipeline(rhi::PipelineHandle pipeline) override;
    void bindComputePipeline(rhi::PipelineHandle pipeline) override;
    void bindVertexBuffer(u32 slot, rhi::BufferHandle buffer, usize offsetBytes) override;
    void bindIndexBuffer(rhi::BufferHandle buffer, rhi::IndexType indexType, usize offsetBytes) override;
    void setPushConstants(const void* data, u32 sizeBytes) override;

    void draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance) override;
    void drawIndexed(u32 indexCount, u32 instanceCount, u32 firstIndex, i32 vertexOffset,
                     u32 firstInstance) override;
    void drawIndexedIndirect(rhi::BufferHandle args, usize offset, u32 drawCount, u32 stride) override;
    void drawIndexedIndirectCount(rhi::BufferHandle args, usize offset, rhi::BufferHandle countBuffer,
                                  usize countOffset, u32 maxDrawCount, u32 stride) override;
    void drawMeshTasks(u32 groupsX, u32 groupsY, u32 groupsZ) override;
    void dispatch(u32 groupsX, u32 groupsY, u32 groupsZ) override;
    void dispatchIndirect(rhi::BufferHandle args, usize offset) override;

    // Called by MetalDevice::submit() / endFrame().
    void* nativeCommandBuffer() const { return m_commandBuffer; }
    bool hasRecordingErrors() const { return m_errorCount > 0; }
    void finishRecording();

private:
    struct StateUndo {
        bool isTexture = false;
        u32 index = 0;
        u32 generation = 0;
        rhi::ResourceState previous = rhi::ResourceState::Undefined;
    };

    void fail(const char* message);
    void rollBackStates();
    void releaseEncoder();
    void restartRenderEncoder();
    void applyBindings(void* encoder, bool isCompute);
    void ensureBindlessResidency(void* encoder, bool isCompute);
    void beginBlitEncoder();
    void endBlitEncoder();
    void beginComputeEncoder();
    void endComputeEncoder();

    MetalDevice& m_device;
    void* m_commandBuffer = nullptr;   // id<MTLCommandBuffer>
    void* m_renderEncoder = nullptr;   // id<MTLRenderCommandEncoder>
    void* m_computeEncoder = nullptr;  // id<MTLComputeCommandEncoder>
    void* m_blitEncoder = nullptr;     // id<MTLBlitCommandEncoder>
    void* m_renderPass = nullptr;      // MTLRenderPassDescriptor*
    f32 m_viewport[6] = {};            // x,y,w,h,minDepth,maxDepth
    i32 m_scissor[4] = {};             // x,y,w,h

    void* m_vertexBuffers[rhi::kMaxVertexBindings] = {};
    usize m_vertexOffsets[rhi::kMaxVertexBindings] = {};
    void* m_indexBuffer = nullptr;
    rhi::IndexType m_indexType = rhi::IndexType::Uint32;
    usize m_indexOffset = 0;
    bool m_hasIndexBuffer = false;

    MetalPipeline* m_boundPipeline = nullptr;
    u32 m_pushBytes = 0;
    u8 m_pushData[rhi::kMaxPushConstantBytes] = {};
    bool m_recording = false;
    bool m_inRendering = false;
    u32 m_errorCount = 0;
    std::vector<StateUndo> m_undo;
};

}  // namespace spes::rhi_metal
