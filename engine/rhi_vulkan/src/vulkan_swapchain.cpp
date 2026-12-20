#include <algorithm>

#include "vulkan_internal.h"

namespace spes::rhi::vulkan {

namespace {

Format fromVkFormat(VkFormat format) {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_SRGB:
        return Format::BGRA8Srgb;
    case VK_FORMAT_B8G8R8A8_UNORM:
        return Format::BGRA8Unorm;
    case VK_FORMAT_R8G8B8A8_SRGB:
        return Format::RGBA8Srgb;
    case VK_FORMAT_R8G8B8A8_UNORM:
        return Format::RGBA8Unorm;
    default:
        return Format::Undefined;
    }
}

// Prefers an sRGB 8-bit format (the hardware converts linear shader output on write).
bool chooseSurfaceFormat(const std::pmr::vector<VkSurfaceFormatKHR>& formats, VkSurfaceFormatKHR& chosen) {
    const VkFormat preference[] = {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_UNORM,
                                   VK_FORMAT_R8G8B8A8_UNORM};
    for (const VkFormat wanted : preference) {
        for (const VkSurfaceFormatKHR& candidate : formats) {
            if (candidate.format == wanted && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                chosen = candidate;
                return true;
            }
        }
    }
    return false;
}

VkPresentModeKHR choosePresentMode(const std::pmr::vector<VkPresentModeKHR>& modes, bool vsync) {
    if (!vsync) {
        for (const VkPresentModeKHR mode : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}) {
            if (std::find(modes.begin(), modes.end(), mode) != modes.end()) {
                return mode;
            }
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR;  // always available, and vsynced
}

}  // namespace

// ---- Swapchain creation ----------------------------------------------------------------------------

Result<void> VulkanDevice::buildSwapchain(SwapchainRecord& record, u32 width, u32 height) {
    VkSurfaceCapabilitiesKHR capabilities{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physicalDevice, record.surface, &capabilities) !=
        VK_SUCCESS) {
        return makeError(ErrorCode::Unsupported, "could not query the window surface");
    }

    VkExtent2D extent = capabilities.currentExtent;
    if (extent.width == 0xFFFFFFFFu) {  // the surface lets the swapchain decide
        extent.width =
            std::clamp(width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
        extent.height =
            std::clamp(height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) {
        return makeError(ErrorCode::OutOfRange, "the window surface has zero size (minimized?)");
    }
    if ((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0) {
        return makeError(ErrorCode::Unsupported, "the surface does not support rendering into it");
    }

    u32 formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, record.surface, &formatCount, nullptr);
    std::pmr::vector<VkSurfaceFormatKHR> formats(formatCount, &m_resource);
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, record.surface, &formatCount, formats.data());
    VkSurfaceFormatKHR surfaceFormat{};
    if (!chooseSurfaceFormat(formats, surfaceFormat)) {
        return makeError(ErrorCode::Unsupported, "the surface offers no supported 8-bit sRGB-capable format");
    }

    u32 modeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, record.surface, &modeCount, nullptr);
    std::pmr::vector<VkPresentModeKHR> presentModes(modeCount, &m_resource);
    vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, record.surface, &modeCount,
                                              presentModes.data());

    u32 imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount) {
        imageCount = capabilities.maxImageCount;
    }
    imageCount = std::min(imageCount, kMaxSwapchainImages);

    const bool canCopyFrom = (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;

    VkSwapchainCreateInfoKHR createInfo =
        makeInfo<VkSwapchainCreateInfoKHR>(VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR);
    createInfo.surface = record.surface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = surfaceFormat.format;
    createInfo.imageColorSpace = surfaceFormat.colorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (canCopyFrom) {
        createInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform = capabilities.currentTransform;
    createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode = choosePresentMode(presentModes, record.vsync);
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = record.swapchain;

    VkSwapchainKHR created = VK_NULL_HANDLE;
    if (vkCreateSwapchainKHR(m_device, &createInfo, nullptr, &created) != VK_SUCCESS) {
        return makeError(ErrorCode::Unsupported, "vkCreateSwapchainKHR failed");
    }

    // The old swapchain (if any) is retired now that its replacement exists. The caller guarantees the
    // GPU is idle, so its images, views, and semaphores can be destroyed immediately.
    if (record.swapchain != VK_NULL_HANDLE) {
        destroySwapchainImages(record);
        vkDestroySwapchainKHR(m_device, record.swapchain, nullptr);
    }
    record.swapchain = created;
    record.vkFormat = surfaceFormat.format;
    record.format = fromVkFormat(surfaceFormat.format);
    record.width = extent.width;
    record.height = extent.height;

    u32 actualCount = 0;
    vkGetSwapchainImagesKHR(m_device, created, &actualCount, nullptr);
    if (actualCount == 0 || actualCount > kMaxSwapchainImages) {
        return makeError(ErrorCode::Unsupported, "the swapchain has an unsupported number of images");
    }
    VkImage images[kMaxSwapchainImages]{};
    vkGetSwapchainImagesKHR(m_device, created, &actualCount, images);

    for (u32 i = 0; i < actualCount; ++i) {
        VkImageViewCreateInfo viewInfo =
            makeInfo<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
        viewInfo.image = images[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = surfaceFormat.format;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        TextureRecord texture;
        texture.image = images[i];
        texture.width = extent.width;
        texture.height = extent.height;
        texture.format = record.format;
        texture.usage =
            TextureUsage::RenderTarget | (canCopyFrom ? TextureUsage::CopySource : TextureUsage::None);
        texture.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        texture.owned = false;
        if (vkCreateImageView(m_device, &viewInfo, nullptr, &texture.view) != VK_SUCCESS) {
            return makeError(ErrorCode::OutOfMemory, "vkCreateImageView failed for a backbuffer");
        }
        record.images[i] = m_textures.add(texture);

        VkSemaphoreCreateInfo semaphoreInfo =
            makeInfo<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
        if (vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &record.renderFinished[i]) != VK_SUCCESS) {
            record.imageCount = i + 1;
            return makeError(ErrorCode::OutOfMemory, "vkCreateSemaphore failed");
        }
        record.imageCount = i + 1;
    }
    return {};
}

void VulkanDevice::destroySwapchainImages(SwapchainRecord& record) {
    for (u32 i = 0; i < record.imageCount; ++i) {
        if (const TextureRecord* texture = m_textures.get(record.images[i]); texture != nullptr) {
            if (texture->view != VK_NULL_HANDLE) {
                vkDestroyImageView(m_device, texture->view, nullptr);
            }
            m_textures.remove(record.images[i]);
        }
        if (record.renderFinished[i] != VK_NULL_HANDLE) {
            vkDestroySemaphore(m_device, record.renderFinished[i], nullptr);
        }
        record.images[i] = TextureHandle{};
        record.renderFinished[i] = VK_NULL_HANDLE;
    }
    record.imageCount = 0;
}

void VulkanDevice::destroySwapchainRecord(SwapchainRecord& record) {
    destroySwapchainImages(record);
    if (record.swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(m_device, record.swapchain, nullptr);
        record.swapchain = VK_NULL_HANDLE;
    }
    if (record.surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(m_instance, record.surface, nullptr);
        record.surface = VK_NULL_HANDLE;
    }
}

Result<SwapchainHandle> VulkanDevice::createSwapchain(const SwapchainDesc& desc) {
    if (!m_swapchainSupported) {
        return makeError(ErrorCode::Unsupported,
                         "this device cannot present to windows (missing surface or swapchain extensions)");
    }
    if (desc.width == 0 || desc.height == 0) {
        return makeError(ErrorCode::InvalidArgument, "swapchain size must be greater than zero");
    }

    Result<VkSurfaceKHR> surface = createPlatformSurface(m_instance, desc.window);
    if (!surface) {
        return surface.error();
    }

    VkBool32 canPresent = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(m_physicalDevice, m_queueFamily, surface.value(), &canPresent);
    if (canPresent == VK_FALSE) {
        vkDestroySurfaceKHR(m_instance, surface.value(), nullptr);
        return makeError(ErrorCode::Unsupported, "the GPU's graphics queue cannot present to this window");
    }

    SwapchainRecord record;
    record.surface = surface.value();
    record.vsync = desc.vsync;
    if (Result<void> built = buildSwapchain(record, desc.width, desc.height); !built) {
        destroySwapchainRecord(record);
        return built.error();
    }
    return m_swapchains.add(record);
}

void VulkanDevice::destroySwapchain(SwapchainHandle swapchain) {
    SwapchainRecord* record = m_swapchains.get(swapchain);
    if (record == nullptr) {
        return;
    }
    if (m_openFrame.open && m_openFrame.swapchain == swapchain) {
        SPES_LOG_ERROR(kLogCategory,
                       "destroySwapchain() called between beginFrame() and endFrame(); ignored");
        return;
    }
    waitIdle();
    destroySwapchainRecord(*record);
    m_swapchains.remove(swapchain);
}

Result<void> VulkanDevice::resizeSwapchain(SwapchainHandle swapchain, u32 width, u32 height) {
    SwapchainRecord* record = m_swapchains.get(swapchain);
    if (record == nullptr) {
        return makeError(ErrorCode::InvalidArgument, "invalid or destroyed swapchain handle");
    }
    if (m_openFrame.open) {
        return makeError(ErrorCode::InvalidArgument,
                         "resizeSwapchain() cannot be called while a frame is open");
    }
    if (width == 0 || height == 0) {
        return makeError(ErrorCode::OutOfRange,
                         "swapchain size must be greater than zero (window minimized?)");
    }
    waitIdle();
    return buildSwapchain(*record, width, height);
}

SwapchainInfo VulkanDevice::swapchainInfo(SwapchainHandle swapchain) const {
    SwapchainInfo info;
    if (const SwapchainRecord* record = m_swapchains.get(swapchain); record != nullptr) {
        info.width = record->width;
        info.height = record->height;
        info.format = record->format;
        info.imageCount = record->imageCount;
    }
    return info;
}

// ---- Frame loop ------------------------------------------------------------------------------------

Result<TextureHandle> VulkanDevice::beginFrame(SwapchainHandle swapchain) {
    if (m_openFrame.open) {
        return makeError(ErrorCode::InvalidArgument, "a frame is already open; call endFrame() first");
    }
    SwapchainRecord* record = m_swapchains.get(swapchain);
    if (record == nullptr) {
        return makeError(ErrorCode::InvalidArgument, "invalid or destroyed swapchain handle");
    }

    // Wait until the GPU finished the frame this slot last submitted. That also frees whatever was
    // waiting on it: deferred deletions, and the command list used by that frame.
    FrameSlot& slot = m_frames[m_frameIndex];
    if (vkWaitForFences(m_device, 1, &slot.fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
        return makeError(ErrorCode::Unknown, "waiting for the GPU failed (device lost?)");
    }
    m_completedSerial = std::max(m_completedSerial, slot.serial);
    flushDeletions();

    u32 imageIndex = 0;
    const VkResult acquired = vkAcquireNextImageKHR(m_device, record->swapchain, UINT64_MAX,
                                                    slot.imageAvailable, VK_NULL_HANDLE, &imageIndex);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        return makeError(ErrorCode::OutOfDate, "the swapchain no longer matches its window; resize it");
    }
    if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) {
        return makeError(ErrorCode::Unknown, "vkAcquireNextImageKHR failed");
    }
    // Only now is the fence reset, so a failed acquire leaves the slot usable.
    vkResetFences(m_device, 1, &slot.fence);

    const TextureHandle backbuffer = record->images[imageIndex];
    if (TextureRecord* texture = m_textures.get(backbuffer); texture != nullptr) {
        texture->state = ResourceState::Undefined;  // previous contents are not preserved
    }
    m_openFrame = OpenFrame{true, swapchain, imageIndex, backbuffer};
    return backbuffer;
}

Result<void> VulkanDevice::endFrame(SwapchainHandle swapchain, CommandList& commands) {
    if (!m_openFrame.open || !(m_openFrame.swapchain == swapchain)) {
        return makeError(ErrorCode::InvalidArgument, "endFrame() needs a matching beginFrame()");
    }
    SwapchainRecord* record = m_swapchains.get(swapchain);
    if (record == nullptr) {
        return makeError(ErrorCode::InvalidArgument, "invalid or destroyed swapchain handle");
    }

    auto& list = static_cast<VulkanCommandList&>(commands);
    Result<void> outcome;
    VulkanCommandList* toSubmit = &list;
    std::unique_ptr<VulkanCommandList> fallback;

    if (!list.isRecording()) {
        outcome =
            makeError(ErrorCode::InvalidArgument,
                      "endFrame() needs a command list that is still recording (do not call end() yourself)");
    } else {
        list.transition(m_openFrame.backbuffer, ResourceState::Present);
        if (Result<void> ended = list.end(); !ended) {
            outcome = ended.error();
        }
    }

    if (!outcome) {
        // The caller's list cannot run. The acquired image must still be handed back to the swapchain
        // (its semaphore is already pending), so present a frame that only performs the transition.
        fallback = allocateCommandList();
        if (fallback == nullptr) {
            return makeError(ErrorCode::OutOfMemory,
                             "vkAllocateCommandBuffers failed; the frame is still open");
        }
        fallback->begin();
        fallback->transition(m_openFrame.backbuffer, ResourceState::Present);
        fallback->end();
        toSubmit = fallback.get();
    }

    FrameSlot& slot = m_frames[m_frameIndex];
    const u32 imageIndex = m_openFrame.imageIndex;

    VkSemaphoreSubmitInfo waitInfo = makeInfo<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    waitInfo.semaphore = slot.imageAvailable;
    waitInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphoreSubmitInfo signalInfo =
        makeInfo<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
    signalInfo.semaphore = record->renderFinished[imageIndex];
    signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo commandInfo =
        makeInfo<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
    commandInfo.commandBuffer = toSubmit->commandBuffer();

    VkSubmitInfo2 submitInfo = makeInfo<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    submitInfo.waitSemaphoreInfoCount = 1;
    submitInfo.pWaitSemaphoreInfos = &waitInfo;
    submitInfo.commandBufferInfoCount = 1;
    submitInfo.pCommandBufferInfos = &commandInfo;
    submitInfo.signalSemaphoreInfoCount = 1;
    submitInfo.pSignalSemaphoreInfos = &signalInfo;

    if (vkQueueSubmit2(m_queue, 1, &submitInfo, slot.fence) != VK_SUCCESS) {
        m_openFrame.open = false;
        return makeError(ErrorCode::Unknown, "vkQueueSubmit2 failed");
    }
    ++m_frameSerial;
    slot.serial = m_frameSerial;

    VkPresentInfoKHR presentInfo = makeInfo<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &record->renderFinished[imageIndex];
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &record->swapchain;
    presentInfo.pImageIndices = &imageIndex;
    const VkResult presented = vkQueuePresentKHR(m_queue, &presentInfo);

    m_openFrame.open = false;
    m_frameIndex = (m_frameIndex + 1) % kFramesInFlight;

    // A fallback list was recorded into a buffer the GPU may still be reading; it is released once the
    // frame completes, so it must not be freed here. Hand it to the deletion machinery by keeping it alive
    // until the device is idle (it is a rare error path).
    if (fallback != nullptr) {
        waitIdle();
    }

    if (presented == VK_ERROR_OUT_OF_DATE_KHR && outcome) {
        return makeError(ErrorCode::OutOfDate, "the swapchain became outdated while presenting; resize it");
    }
    if (presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR && presented != VK_ERROR_OUT_OF_DATE_KHR) {
        return makeError(ErrorCode::Unknown, "vkQueuePresentKHR failed");
    }
    return outcome;
}

}  // namespace spes::rhi::vulkan
