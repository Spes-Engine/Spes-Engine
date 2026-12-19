#pragma once

#include <span>

#include "spes/core/result.h"
#include "spes/rhi/command_list.h"
#include "spes/rhi/types.h"

namespace spes::rhi {

// Device is the single entry point to a graphics backend. It owns every resource and handle
// created through it. Destruction of the Device destroys all live resources it owns (a valid
// shutdown path); callers may still destroy resources explicitly earlier.
//
// Threading (v1): all Device and CommandList methods must be called from the same thread,
// except where a backend documents otherwise. Command lists are independent objects but not
// internally synchronized.
class Device {
public:
    virtual ~Device() = default;

    Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    Device(Device&&) = delete;
    Device& operator=(Device&&) = delete;

    // --- Resources ------------------------------------------------------------------------------

    virtual Result<BufferHandle> createBuffer(const BufferDesc& desc) = 0;
    virtual void destroyBuffer(BufferHandle handle) = 0;
    virtual Result<void> writeBuffer(BufferHandle handle, u64 offset, std::span<const std::byte> data) = 0;

    // Create a 2D texture. Only single-sample, single-layer, mip-1 textures are required in v1.
    virtual Result<TextureHandle> createTexture(const TextureDesc& desc) = 0;
    virtual void destroyTexture(TextureHandle handle) = 0;

    virtual Result<SamplerHandle> createSampler(const SamplerDesc& desc) = 0;
    virtual void destroySampler(SamplerHandle handle) = 0;

    // --- Pipelines / descriptors -----------------------------------------------------------------

    virtual Result<PipelineHandle> createGraphicsPipeline(const GraphicsPipelineDesc& desc) = 0;
    virtual void destroyPipeline(PipelineHandle handle) = 0;

    // Layout of set 0 for a graphics pipeline. Invalid when the pipeline has no descriptor bindings.
    virtual DescriptorSetLayoutHandle descriptorLayout(PipelineHandle pipeline) const = 0;

    // Allocate a descriptor set for the given layout. The set stays valid until destroyDescriptorSet()
    // or device destruction.
    virtual Result<DescriptorSetHandle> createDescriptorSet(DescriptorSetLayoutHandle layout) = 0;
    virtual void destroyDescriptorSet(DescriptorSetHandle handle) = 0;

    // Write a uniform/storage buffer binding. The whole buffer is bound (offset 0, full range).
    virtual void writeDescriptorBuffer(DescriptorSetHandle set, u32 binding, BufferHandle buffer) = 0;

    // Write a combined image+sampler binding. The texture must have Sampled usage.
    virtual void writeDescriptorTexture(DescriptorSetHandle set, u32 binding, TextureHandle texture,
                                        SamplerHandle sampler) = 0;

    // --- Swapchain ------------------------------------------------------------------------------

    // Create a swapchain presenting to nativeWindow. On Vulkan nativeWindow is the SDL_Window* from
    // platform Window::sdlHandle(). width/height of 0 mean "use the window's drawable size".
    virtual Result<SwapchainHandle> createSwapchain(const SwapchainDesc& desc) = 0;
    virtual void destroySwapchain(SwapchainHandle handle) = 0;

    // Recreate swapchain images for a new size (pass the window's current drawable size; 0,0 is
    // valid for a minimized window and yields OutOfDate on acquire). Safe to call between frames.
    virtual Result<void> resizeSwapchain(SwapchainHandle handle, u32 width, u32 height) = 0;

    virtual Format swapchainFormat(SwapchainHandle handle) const = 0;
    virtual Extent2D swapchainExtent(SwapchainHandle handle) const = 0;

    // Acquire the next image to render into. Returns OutOfDate when the swapchain must be resized
    // (window minimized/resized) -- recreate via resizeSwapchain() and retry. The image is ready
    // for color-attachment use when the submitted command list that writes it executes (the
    // backend handles the acquire/present synchronization).
    virtual Result<TextureHandle> acquireNextImage(SwapchainHandle handle) = 0;

    // Present the most recently acquired image. Returns OutOfDate/Suboptimal when the swapchain
    // should be recreated; Suboptimal still presented the image.
    virtual Result<void> present(SwapchainHandle handle) = 0;

    // --- Commands / submission ------------------------------------------------------------------

    virtual Result<CommandListHandle> createCommandList() = 0;
    virtual void destroyCommandList(CommandListHandle handle) = 0;
    virtual CommandList* commandList(CommandListHandle handle) = 0;
    virtual const CommandList* commandList(CommandListHandle handle) const = 0;

    // Submit a recorded command list for execution. Submission is ordered; work submitted earlier
    // is visible to later submissions. The list becomes consumed until begin() is called on it again.
    virtual Result<void> submit(CommandListHandle handle) = 0;

    // Wait for all submitted GPU work to complete. Required before destroying resources that may
    // still be referenced by in-flight work.
    virtual Result<void> waitIdle() = 0;
};

}  // namespace spes::rhi
