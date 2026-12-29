#pragma once

#include <volk.h>

#include <atomic>
#include <memory>
#include <memory_resource>
#include <vector>

#include <vk_mem_alloc.h>

#include "spes/core/log.h"
#include "spes/core/memory.h"
#include "spes/core/memory_resource.h"
#include "spes/rhi/device.h"
#include "spes/rhi/handle_pool.h"
#include "spes/rhi_vulkan/vulkan_device.h"
#include "vulkan_surface.h"

namespace spes::rhi::vulkan {

// The public factory lives in spes::rhi_vulkan; keep the descriptor name available inside the
// backend implementation namespace.
using rhi_vulkan::VulkanDeviceDesc;

inline constexpr const char* kLogCategory = "rhi.vulkan";

class VulkanCommandList;

// Vulkan structures start with an sType tag. This creates a zero-initialized one with the tag set,
// which keeps strict "missing initializer" warnings quiet (unlike brace-initializing only sType).
template <typename Structure> Structure makeInfo(VkStructureType type) {
    Structure info{};
    info.sType = type;
    return info;
}

// ---- Native resource records -----------------------------------------------------------------------

struct BufferRecord {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    usize size = 0;
    BufferUsage usage = BufferUsage::None;
    MemoryType memory = MemoryType::GpuOnly;
    void* mapped = nullptr;
    u32 bindlessIndex = kInvalidBindlessIndex;
    ResourceState state = ResourceState::Undefined;
};

struct TextureRecord {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    u32 width = 0;
    u32 height = 0;
    u32 mipLevels = 1;
    u32 arrayLayers = 1;
    u32 bindlessIndex = kInvalidBindlessIndex;       // 2D sampled binding
    u32 arrayBindlessIndex = kInvalidBindlessIndex;  // 2D-array sampled binding
    u32 cubeBindlessIndex = kInvalidBindlessIndex;   // cube sampled binding
    Format format = Format::Undefined;
    TextureUsage usage = TextureUsage::None;
    VkImageAspectFlags aspect = 0;
    ResourceState state = ResourceState::Undefined;
    bool cube = false;
    bool owned = true;  // false for swapchain images, which the swapchain owns
};

struct SamplerRecord {
    VkSampler sampler = VK_NULL_HANDLE;
    u32 bindlessIndex = kInvalidBindlessIndex;
};

struct ShaderRecord {
    VkShaderModule module = VK_NULL_HANDLE;
};

enum class PipelineKind : u8 { Graphics, Compute, Mesh };

struct PipelineRecord {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    u32 pushConstantBytes = 0;
    PipelineKind kind = PipelineKind::Graphics;
    VkShaderStageFlags pushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
};

inline constexpr u32 kFramesInFlight = 2;
inline constexpr u32 kMaxSwapchainImages = 8;
inline constexpr u32 kBindlessTextureCount = 2048;
inline constexpr u32 kBindlessCubeCount = 256;
inline constexpr u32 kBindlessArrayCount = 64;
inline constexpr u32 kBindlessSamplerCount = 64;
inline constexpr u32 kBindlessBufferCount = 128;

struct SwapchainRecord {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat vkFormat = VK_FORMAT_UNDEFINED;
    Format format = Format::Undefined;
    u32 width = 0;
    u32 height = 0;
    bool vsync = true;
    u32 imageCount = 0;
    TextureHandle images[kMaxSwapchainImages];
    // One per image: presenting waits on the semaphore its image's rendering signals.
    VkSemaphore renderFinished[kMaxSwapchainImages] = {};
};

// Synchronization for one of the frames the CPU may have in flight.
struct FrameSlot {
    VkFence fence = VK_NULL_HANDLE;  // signaled when the GPU finished this slot's last frame
    VkSemaphore imageAvailable = VK_NULL_HANDLE;
    u64 serial = 0;  // serial of the frame last submitted from this slot
};

struct OpenFrame {
    bool open = false;
    SwapchainHandle swapchain;
    u32 imageIndex = 0;
    TextureHandle backbuffer;
};

// Native objects whose destruction waits until the GPU can no longer be using them.
struct PendingDeletion {
    explicit PendingDeletion(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : extraViews(resource) {}

    u64 serial = 0;
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation bufferAllocation = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    std::pmr::vector<VkImageView> extraViews;  // cached per-subresource views of the texture
    VmaAllocation imageAllocation = nullptr;
    VkShaderModule shader = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
};

// On-demand image views for a single mip level / array layer (or a whole cube map).
struct SubresourceView {
    TextureHandle texture;
    u32 mipLevel = 0;
    u32 arrayLayer = 0;
    VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;
    VkImageView view = VK_NULL_HANDLE;
};

// ---- Translation helpers (vulkan_device.cpp) -------------------------------------------------------

VkFormat toVkFormat(Format format);

// Pipeline stage, access and (for images) layout that correspond to a resource state.
struct StateInfo {
    VkPipelineStageFlags2 stages = 0;
    VkAccessFlags2 access = 0;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};
StateInfo stateInfo(ResourceState state);

// ---- Device ----------------------------------------------------------------------------------------

class VulkanDevice final : public Device {
public:
    static Result<std::unique_ptr<VulkanDevice>> create(const VulkanDeviceDesc& desc);
    ~VulkanDevice() override;

    const DeviceInfo& info() const override { return m_info; }

    Result<BufferHandle> createBuffer(const BufferDesc& desc) override;
    void destroyBuffer(BufferHandle buffer) override;
    void* mapBuffer(BufferHandle buffer) override;
    void flushBuffer(BufferHandle buffer) override;
    void invalidateBuffer(BufferHandle buffer) override;

    Result<TextureHandle> createTexture(const TextureDesc& desc) override;
    void destroyTexture(TextureHandle texture) override;

    Result<SamplerHandle> createSampler(const SamplerDesc& desc) override;
    void destroySampler(SamplerHandle sampler) override;
    u32 bindlessIndex(TextureHandle texture) const override;
    u32 bindlessIndex(SamplerHandle sampler) const override;
    u32 bindlessIndex(BufferHandle buffer) const override;
    // Returns a cached view for one mip/layer of a texture (or a whole cube map for CUBE view types).
    VkImageView getImageView(TextureHandle handle, u32 mipLevel, u32 arrayLayer, VkImageViewType viewType);

    Result<ShaderHandle> createShader(const ShaderDesc& desc) override;
    void destroyShader(ShaderHandle shader) override;

    Result<PipelineHandle> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override;
    Result<PipelineHandle> createComputePipeline(const ComputePipelineDesc& desc) override;
    Result<PipelineHandle> createMeshPipeline(const MeshPipelineDesc& desc) override;
    void destroyPipeline(PipelineHandle pipeline) override;

    // Upper bound on drawMeshTasks group counts per axis (from VkPhysicalDeviceMeshShaderPropertiesEXT).
    u32 maxTaskWorkGroupCount(u32 axis) const { return m_maxTaskWorkGroupCount[axis]; }

    Result<std::unique_ptr<CommandList>> createCommandList() override;
    Result<void> submit(CommandList& commands) override;
    void waitIdle() override;

    Result<SwapchainHandle> createSwapchain(const SwapchainDesc& desc) override;
    void destroySwapchain(SwapchainHandle swapchain) override;
    Result<void> resizeSwapchain(SwapchainHandle swapchain, u32 width, u32 height) override;
    SwapchainInfo swapchainInfo(SwapchainHandle swapchain) const override;
    u32 framesInFlight() const override { return kFramesInFlight; }
    Result<TextureHandle> beginFrame(SwapchainHandle swapchain) override;
    u32 frameSlot() const override { return m_frameIndex; }
    Result<void> endFrame(SwapchainHandle swapchain, CommandList& commands) override;

    u32 diagnosticErrorCount() const override { return m_diagnosticErrors.load(); }

    // Used by VulkanCommandList.
    VkDevice device() const { return m_device; }
    VkPhysicalDevice physicalDevice() const { return m_physicalDevice; }
    VkCommandPool commandPool() const { return m_commandPool; }
    VkDescriptorSetLayout bindlessLayout() const { return m_bindlessLayout; }
    VkDescriptorSet bindlessSet() const { return m_bindlessSet; }
    BufferRecord* findBuffer(BufferHandle handle) { return m_buffers.get(handle); }
    TextureRecord* findTexture(TextureHandle handle) { return m_textures.get(handle); }
    PipelineRecord* findPipeline(PipelineHandle handle) { return m_pipelines.get(handle); }
    std::pmr::memory_resource* resource() { return &m_resource; }

private:
    VulkanDevice();
    Result<void> initialize(const VulkanDeviceDesc& desc);
    Result<void> initializeBindless();
    u32 acquireBindlessSlot(std::pmr::vector<u32>& freeSlots, u32& highWater, u32 capacity);
    void releaseBindlessSlot(std::pmr::vector<u32>& freeSlots, std::pmr::vector<std::pair<u32, u64>>& pending,
                             u32 slot);
    void setDebugName(VkObjectType type, u64 handle, const char* name);
    void destroyBufferRecord(BufferRecord& record);
    void destroyTextureRecord(TextureRecord& record);

    // Deferred destruction: native objects used by frames still in flight are kept until those frames
    // finish. Without frames in flight they are destroyed immediately.
    void retire(PendingDeletion deletion);
    void destroyNow(const PendingDeletion& deletion);
    void flushDeletions();

    Result<void> buildSwapchain(SwapchainRecord& record, u32 width, u32 height);
    void destroySwapchainImages(SwapchainRecord& record);
    void destroySwapchainRecord(SwapchainRecord& record);
    std::unique_ptr<VulkanCommandList> allocateCommandList();

    // Declared first so it outlives the pools that allocate from it.
    AllocatorResource m_resource;

    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_messenger = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    u32 m_queueFamily = 0;
    VmaAllocator m_allocator = nullptr;
    VkCommandPool m_commandPool = VK_NULL_HANDLE;
    VkFence m_submitFence = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_bindlessLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_bindlessPool = VK_NULL_HANDLE;
    VkDescriptorSet m_bindlessSet = VK_NULL_HANDLE;
    bool m_debugUtils = false;
    bool m_surfaceSupported = false;    // VK_KHR_surface and a platform surface extension are enabled
    bool m_swapchainSupported = false;  // VK_KHR_swapchain is enabled on the device
    u32 m_maxTaskWorkGroupCount[3] = {0, 0, 0};

    DeviceInfo m_info;
    std::atomic<u32> m_diagnosticErrors{0};

    HandlePool<BufferRecord, BufferHandle> m_buffers;
    HandlePool<TextureRecord, TextureHandle> m_textures;
    HandlePool<SamplerRecord, SamplerHandle> m_samplers;
    HandlePool<ShaderRecord, ShaderHandle> m_shaders;
    HandlePool<PipelineRecord, PipelineHandle> m_pipelines;
    HandlePool<SwapchainRecord, SwapchainHandle> m_swapchains;

    u32 m_bindlessAllocations = 0;       // high-water mark for 2D textures
    u32 m_bindlessArrayAllocations = 0;  // high-water mark for 2D-array textures
    u32 m_bindlessCubeAllocations = 0;   // high-water mark for cube textures
    u32 m_bindlessSamplerAllocations = 0;
    u32 m_bindlessBufferAllocations = 0;
    std::pmr::vector<u32> m_freeTextureSlots;
    std::pmr::vector<u32> m_freeArraySlots;
    std::pmr::vector<u32> m_freeCubeSlots;
    std::pmr::vector<u32> m_freeSamplerSlots;
    std::pmr::vector<u32> m_freeBufferSlots;
    std::pmr::vector<SubresourceView> m_subviews;  // cached per-subresource image views
    // Bindless slots are returned only once the frames that might read them have finished.
    std::pmr::vector<std::pair<u32, u64>> m_pendingTextureSlots;
    std::pmr::vector<std::pair<u32, u64>> m_pendingArraySlots;
    std::pmr::vector<std::pair<u32, u64>> m_pendingCubeSlots;
    std::pmr::vector<std::pair<u32, u64>> m_pendingSamplerSlots;
    std::pmr::vector<std::pair<u32, u64>> m_pendingBufferSlots;

    FrameSlot m_frames[kFramesInFlight];
    u32 m_frameIndex = 0;
    OpenFrame m_openFrame;
    u64 m_frameSerial = 0;      // number of frames submitted so far
    u64 m_completedSerial = 0;  // frames up to this serial are known to be finished on the GPU
    std::pmr::vector<PendingDeletion> m_deletions;
};

// ---- Command list ----------------------------------------------------------------------------------

class VulkanCommandList final : public CommandList {
public:
    VulkanCommandList(VulkanDevice& device, VkCommandBuffer commandBuffer)
        : m_device(device), m_commandBuffer(commandBuffer), m_undo(device.resource()) {}
    ~VulkanCommandList() override;

    void begin() override;
    Result<void> end() override;

    void transition(BufferHandle buffer, ResourceState newState) override;
    void transition(TextureHandle texture, ResourceState newState) override;

    void copyBuffer(BufferHandle source, BufferHandle destination, usize sizeBytes, usize sourceOffset,
                    usize destinationOffset) override;
    void copyBufferToTexture(BufferHandle source, TextureHandle destination, u32 mipLevel = 0,
                             usize bufferOffset = 0, u32 arrayLayer = 0) override;
    void copyTextureToBuffer(TextureHandle source, BufferHandle destination) override;
    void generateMips(TextureHandle texture) override;
    void clearBuffer(BufferHandle buffer, u32 value) override;

    void beginRendering(const RenderPassDesc& pass) override;
    void endRendering() override;

    void setViewport(f32 x, f32 y, f32 width, f32 height, f32 minDepth, f32 maxDepth) override;
    void setScissor(i32 x, i32 y, u32 width, u32 height) override;

    void bindPipeline(PipelineHandle pipeline) override;
    void bindComputePipeline(PipelineHandle pipeline) override;
    void bindVertexBuffer(u32 slot, BufferHandle buffer, usize offsetBytes) override;
    void bindIndexBuffer(BufferHandle buffer, IndexType indexType, usize offsetBytes) override;
    void setPushConstants(const void* data, u32 sizeBytes) override;

    void draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance) override;
    void drawIndexed(u32 indexCount, u32 instanceCount, u32 firstIndex, i32 vertexOffset,
                     u32 firstInstance) override;
    void drawIndexedIndirect(BufferHandle args, usize offset, u32 drawCount, u32 stride) override;
    void drawIndexedIndirectCount(BufferHandle args, usize offset, BufferHandle countBuffer,
                                  usize countOffset, u32 maxDrawCount, u32 stride) override;
    void drawMeshTasks(u32 groupsX, u32 groupsY, u32 groupsZ) override;
    void dispatch(u32 groupsX, u32 groupsY, u32 groupsZ) override;
    void dispatchIndirect(BufferHandle args, usize offset) override;

    VkCommandBuffer commandBuffer() const { return m_commandBuffer; }
    bool isRecording() const { return m_recording; }
    bool isRecordingFinished() const { return m_ended; }
    u32 errorCount() const { return m_errorCount; }

private:
    // Logs a recording mistake and counts it; end() will then report failure.
    void fail(const char* message);

    // Remembers a resource's state before a transition, so a list that ends up discarded because of
    // errors can restore the states it changed (they track what the GPU has really seen).
    struct StateUndo {
        bool isTexture = false;
        u32 index = 0;
        u32 generation = 0;
        ResourceState previous = ResourceState::Undefined;
    };
    void rollBackStates();

    VulkanDevice& m_device;
    VkCommandBuffer m_commandBuffer;
    bool m_hasPipeline = false;
    PipelineKind m_pipelineKind = PipelineKind::Graphics;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    u32 m_pushConstantBytes = 0;
    VkShaderStageFlags m_pushStages = 0;
    bool m_recording = false;
    bool m_ended = false;
    bool m_inRendering = false;
    u32 m_errorCount = 0;
    std::pmr::vector<StateUndo> m_undo;
};

}  // namespace spes::rhi::vulkan
