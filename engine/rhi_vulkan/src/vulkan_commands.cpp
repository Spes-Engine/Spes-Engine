#include <algorithm>

#include "vulkan_internal.h"

namespace spes::rhi::vulkan {

namespace {

bool isBufferState(ResourceState state) {
    switch (state) {
    case ResourceState::CopySource:
    case ResourceState::CopyDest:
    case ResourceState::VertexBuffer:
    case ResourceState::IndexBuffer:
    case ResourceState::ConstantBuffer:
    case ResourceState::ShaderRead:
    case ResourceState::ShaderWrite:
    case ResourceState::IndirectArgument:
        return true;
    default:
        return false;
    }
}

bool isTextureState(ResourceState state) {
    switch (state) {
    case ResourceState::CopySource:
    case ResourceState::CopyDest:
    case ResourceState::ShaderRead:
    case ResourceState::ShaderWrite:
    case ResourceState::RenderTarget:
    case ResourceState::DepthWrite:
    case ResourceState::DepthRead:
    case ResourceState::Present:
        return true;
    default:
        return false;
    }
}

bool bufferUsageAllows(BufferUsage usage, ResourceState state) {
    switch (state) {
    case ResourceState::CopySource:
        return hasFlag(usage, BufferUsage::CopySource);
    case ResourceState::CopyDest:
        return hasFlag(usage, BufferUsage::CopyDest);
    case ResourceState::VertexBuffer:
        return hasFlag(usage, BufferUsage::Vertex);
    case ResourceState::IndexBuffer:
        return hasFlag(usage, BufferUsage::Index);
    case ResourceState::ConstantBuffer:
        return hasFlag(usage, BufferUsage::Uniform);
    case ResourceState::ShaderRead:
        return hasFlag(usage, BufferUsage::Storage) || hasFlag(usage, BufferUsage::Uniform);
    case ResourceState::ShaderWrite:
        return hasFlag(usage, BufferUsage::Storage);
    case ResourceState::IndirectArgument:
        return hasFlag(usage, BufferUsage::Indirect);
    default:
        return false;
    }
}

bool textureUsageAllows(TextureUsage usage, ResourceState state) {
    switch (state) {
    case ResourceState::CopySource:
        return hasFlag(usage, TextureUsage::CopySource);
    case ResourceState::CopyDest:
        return hasFlag(usage, TextureUsage::CopyDest);
    case ResourceState::ShaderRead:
        return hasFlag(usage, TextureUsage::Sampled) || hasFlag(usage, TextureUsage::Storage);
    case ResourceState::ShaderWrite:
        return hasFlag(usage, TextureUsage::Storage);
    case ResourceState::RenderTarget:
    case ResourceState::Present:
        return hasFlag(usage, TextureUsage::RenderTarget);
    case ResourceState::DepthWrite:
    case ResourceState::DepthRead:
        return hasFlag(usage, TextureUsage::DepthStencil);
    default:
        return false;
    }
}

VkAttachmentLoadOp toVkLoadOp(LoadOp op) {
    switch (op) {
    case LoadOp::Load:
        return VK_ATTACHMENT_LOAD_OP_LOAD;
    case LoadOp::Clear:
        return VK_ATTACHMENT_LOAD_OP_CLEAR;
    case LoadOp::DontCare:
        return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
    return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
}

VkAttachmentStoreOp toVkStoreOp(StoreOp op) {
    return op == StoreOp::Store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
}

// Writes after writes need a barrier even when the state does not change.
bool isWriteState(ResourceState state) {
    return state == ResourceState::ShaderWrite;
}

}  // namespace

VulkanCommandList::~VulkanCommandList() {
    vkFreeCommandBuffers(m_device.device(), m_device.commandPool(), 1, &m_commandBuffer);
}

void VulkanCommandList::fail(const char* message) {
    ++m_errorCount;
    SPES_LOG_ERROR(kLogCategory, "command list: %s", message);
}

void VulkanCommandList::begin() {
    vkResetCommandBuffer(m_commandBuffer, 0);
    VkCommandBufferBeginInfo beginInfo =
        makeInfo<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(m_commandBuffer, &beginInfo);

    // Make host writes to mapped Upload buffers (frame constants, materials, texture uploads)
    // available and visible to every command recorded in this list.
    VkMemoryBarrier2 hostBarrier = makeInfo<VkMemoryBarrier2>(VK_STRUCTURE_TYPE_MEMORY_BARRIER_2);
    hostBarrier.srcStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    hostBarrier.srcAccessMask = VK_ACCESS_2_HOST_WRITE_BIT;
    hostBarrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    hostBarrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT;
    VkDependencyInfo hostDependency = makeInfo<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    hostDependency.memoryBarrierCount = 1;
    hostDependency.pMemoryBarriers = &hostBarrier;
    vkCmdPipelineBarrier2(m_commandBuffer, &hostDependency);

    m_undo.clear();
    m_hasPipeline = false;
    m_pipelineKind = PipelineKind::Graphics;
    m_pushStages = 0;
    m_recording = true;
    m_ended = false;
    m_inRendering = false;
    m_errorCount = 0;
}

Result<void> VulkanCommandList::end() {
    if (!m_recording) {
        return makeError(ErrorCode::InvalidArgument, "end() called without a matching begin()");
    }
    if (m_inRendering) {
        fail("endRendering() was not called before end()");
        vkCmdEndRendering(m_commandBuffer);
        m_inRendering = false;
    }
    vkEndCommandBuffer(m_commandBuffer);
    m_recording = false;
    m_ended = true;
    if (m_errorCount > 0) {
        rollBackStates();  // this list will not run, so resources keep the states they had before it
        return makeError(ErrorCode::InvalidArgument, "the command list had recording errors (see the log)");
    }
    m_undo.clear();
    return {};
}

void VulkanCommandList::rollBackStates() {
    for (usize i = m_undo.size(); i > 0; --i) {
        const StateUndo& undo = m_undo[i - 1];
        if (undo.isTexture) {
            if (TextureRecord* record = m_device.findTexture(TextureHandle{undo.index, undo.generation})) {
                record->state = undo.previous;
            }
        } else if (BufferRecord* record = m_device.findBuffer(BufferHandle{undo.index, undo.generation})) {
            record->state = undo.previous;
        }
    }
    m_undo.clear();
}

// ---- Barriers --------------------------------------------------------------------------------------

void VulkanCommandList::transition(BufferHandle buffer, ResourceState newState) {
    if (!m_recording || m_inRendering) {
        fail("transition() must be called while recording, outside a render pass");
        return;
    }
    BufferRecord* record = m_device.findBuffer(buffer);
    if (record == nullptr) {
        fail("transition(): invalid or destroyed buffer handle");
        return;
    }
    if (!isBufferState(newState) || !bufferUsageAllows(record->usage, newState)) {
        fail("transition(): the state is not valid for this buffer (wrong kind of state or missing usage "
             "flag)");
        return;
    }
    if (record->state == newState && !isWriteState(newState)) {
        return;
    }

    const StateInfo before = stateInfo(record->state);
    const StateInfo after = stateInfo(newState);
    VkBufferMemoryBarrier2 barrier =
        makeInfo<VkBufferMemoryBarrier2>(VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2);
    barrier.srcStageMask = before.stages;
    barrier.srcAccessMask = before.access;
    barrier.dstStageMask = after.stages;
    barrier.dstAccessMask = after.access;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = record->buffer;
    barrier.offset = 0;
    barrier.size = VK_WHOLE_SIZE;

    VkDependencyInfo dependency = makeInfo<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(m_commandBuffer, &dependency);
    m_undo.push_back({false, buffer.index, buffer.generation, record->state});
    record->state = newState;
}

void VulkanCommandList::transition(TextureHandle texture, ResourceState newState) {
    if (!m_recording || m_inRendering) {
        fail("transition() must be called while recording, outside a render pass");
        return;
    }
    TextureRecord* record = m_device.findTexture(texture);
    if (record == nullptr) {
        fail("transition(): invalid or destroyed texture handle");
        return;
    }
    if (!isTextureState(newState) || !textureUsageAllows(record->usage, newState)) {
        fail("transition(): the state is not valid for this texture (wrong kind of state or missing usage "
             "flag)");
        return;
    }
    if (record->state == newState && !isWriteState(newState)) {
        return;
    }

    const StateInfo before = stateInfo(record->state);
    const StateInfo after = stateInfo(newState);
    VkImageMemoryBarrier2 barrier = makeInfo<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    barrier.srcStageMask = before.stages;
    barrier.srcAccessMask = before.access;
    barrier.dstStageMask = after.stages;
    barrier.dstAccessMask = after.access;
    barrier.oldLayout = before.layout;
    barrier.newLayout = after.layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = record->image;
    barrier.subresourceRange = {record->aspect, 0, record->mipLevels, 0, record->arrayLayers};

    VkDependencyInfo dependency = makeInfo<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(m_commandBuffer, &dependency);
    m_undo.push_back({true, texture.index, texture.generation, record->state});
    record->state = newState;
}

// ---- Copies ----------------------------------------------------------------------------------------

void VulkanCommandList::copyBuffer(BufferHandle source, BufferHandle destination, usize sizeBytes,
                                   usize sourceOffset, usize destinationOffset) {
    if (!m_recording || m_inRendering) {
        fail("copyBuffer() must be called while recording, outside a render pass");
        return;
    }
    const BufferRecord* src = m_device.findBuffer(source);
    const BufferRecord* dst = m_device.findBuffer(destination);
    if (src == nullptr || dst == nullptr) {
        fail("copyBuffer(): invalid or destroyed buffer handle");
        return;
    }
    if (src->state != ResourceState::CopySource || dst->state != ResourceState::CopyDest) {
        fail("copyBuffer(): the source must be in CopySource and the destination in CopyDest");
        return;
    }
    if (sizeBytes == 0 || sourceOffset > src->size || sizeBytes > src->size - sourceOffset ||
        destinationOffset > dst->size || sizeBytes > dst->size - destinationOffset) {
        fail("copyBuffer(): the copy range is empty or outside a buffer");
        return;
    }
    VkBufferCopy region{sourceOffset, destinationOffset, sizeBytes};
    vkCmdCopyBuffer(m_commandBuffer, src->buffer, dst->buffer, 1, &region);
}

void VulkanCommandList::copyBufferToTexture(BufferHandle source, TextureHandle destination, u32 mipLevel,
                                            usize bufferOffset, u32 arrayLayer) {
    if (!m_recording || m_inRendering) {
        fail("copyBufferToTexture() must be called while recording, outside a render pass");
        return;
    }
    const BufferRecord* src = m_device.findBuffer(source);
    const TextureRecord* dst = m_device.findTexture(destination);
    if (src == nullptr || dst == nullptr) {
        fail("copyBufferToTexture(): invalid or destroyed handle");
        return;
    }
    if (src->state != ResourceState::CopySource || dst->state != ResourceState::CopyDest) {
        fail("copyBufferToTexture(): the buffer must be in CopySource and the texture in CopyDest");
        return;
    }
    if (mipLevel >= dst->mipLevels || arrayLayer >= dst->arrayLayers || (bufferOffset % 4) != 0) {
        fail("copyBufferToTexture(): invalid mip level, array layer or unaligned buffer offset");
        return;
    }
    const u32 width = std::max(1u, dst->width >> mipLevel);
    const u32 height = std::max(1u, dst->height >> mipLevel);
    const usize bytes = static_cast<usize>(width) * height * formatSizeBytes(dst->format);
    if (bufferOffset > src->size || bytes > src->size - bufferOffset) {
        fail("copyBufferToTexture(): the buffer is smaller than the texture mip");
        return;
    }
    VkBufferImageCopy region{};
    region.bufferOffset = bufferOffset;
    region.imageSubresource = {dst->aspect, mipLevel, arrayLayer, 1};
    region.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(m_commandBuffer, src->buffer, dst->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                           &region);
}

void VulkanCommandList::copyTextureToBuffer(TextureHandle source, BufferHandle destination) {
    if (!m_recording || m_inRendering) {
        fail("copyTextureToBuffer() must be called while recording, outside a render pass");
        return;
    }
    const TextureRecord* src = m_device.findTexture(source);
    const BufferRecord* dst = m_device.findBuffer(destination);
    if (src == nullptr || dst == nullptr) {
        fail("copyTextureToBuffer(): invalid or destroyed handle");
        return;
    }
    if (src->state != ResourceState::CopySource || dst->state != ResourceState::CopyDest) {
        fail("copyTextureToBuffer(): the texture must be in CopySource and the buffer in CopyDest");
        return;
    }
    if (dst->size < static_cast<usize>(src->width) * src->height * formatSizeBytes(src->format)) {
        fail("copyTextureToBuffer(): the buffer is smaller than the texture");
        return;
    }
    VkBufferImageCopy region{};
    region.imageSubresource = {src->aspect, 0, 0, 1};
    region.imageExtent = {src->width, src->height, 1};
    vkCmdCopyImageToBuffer(m_commandBuffer, src->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->buffer, 1,
                           &region);
}

void VulkanCommandList::generateMips(TextureHandle texture) {
    if (!m_recording || m_inRendering) {
        fail("generateMips() must be called while recording, outside a render pass");
        return;
    }
    TextureRecord* record = m_device.findTexture(texture);
    if (record == nullptr) {
        fail("generateMips(): invalid or destroyed texture handle");
        return;
    }
    if (record->mipLevels <= 1) {
        fail("generateMips(): the texture has only one mip level");
        return;
    }
    if (record->state != ResourceState::CopySource && record->state != ResourceState::CopyDest) {
        fail("generateMips(): the texture must be in CopySource or CopyDest");
        return;
    }
    if (!textureUsageAllows(record->usage, ResourceState::CopySource) ||
        !textureUsageAllows(record->usage, ResourceState::CopyDest)) {
        fail("generateMips(): the texture needs both CopySource and CopyDest usage");
        return;
    }
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(m_device.physicalDevice(), toVkFormat(record->format), &properties);
    constexpr VkFormatFeatureFlags kBlitFeatures =
        static_cast<VkFormatFeatureFlags>(VK_FORMAT_FEATURE_BLIT_SRC_BIT) |
        static_cast<VkFormatFeatureFlags>(VK_FORMAT_FEATURE_BLIT_DST_BIT) |
        static_cast<VkFormatFeatureFlags>(VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
    if ((properties.optimalTilingFeatures & kBlitFeatures) != kBlitFeatures) {
        fail("generateMips(): the texture format cannot be linearly blitted");
        return;
    }

    const StateInfo before = stateInfo(record->state);
    VkDependencyInfo dependency = makeInfo<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
    VkImageMemoryBarrier2 barrier = makeInfo<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
    barrier.srcStageMask = before.stages;
    barrier.srcAccessMask = before.access;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    barrier.oldLayout = before.layout;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.image = record->image;
    barrier.subresourceRange = {record->aspect, 0, 1, 0, record->arrayLayers};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(m_commandBuffer, &dependency);

    const auto mipExtent = [](u32 size, u32 level) -> i32 {
        return static_cast<i32>(std::max(1u, size >> level));
    };
    for (u32 level = 1; level < record->mipLevels; ++level) {
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        barrier.srcAccessMask = VK_ACCESS_2_NONE;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.subresourceRange = {record->aspect, level, 1, 0, record->arrayLayers};
        vkCmdPipelineBarrier2(m_commandBuffer, &dependency);

        VkImageBlit blit{};
        blit.srcSubresource = {record->aspect, level - 1, 0, record->arrayLayers};
        blit.srcOffsets[0] = {0, 0, 0};
        blit.srcOffsets[1] = {mipExtent(record->width, level - 1), mipExtent(record->height, level - 1), 1};
        blit.dstSubresource = {record->aspect, level, 0, record->arrayLayers};
        blit.dstOffsets[0] = {0, 0, 0};
        blit.dstOffsets[1] = {mipExtent(record->width, level), mipExtent(record->height, level), 1};
        vkCmdBlitImage(m_commandBuffer, record->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, record->image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

        // The mip we just wrote becomes the source for the next level.
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        vkCmdPipelineBarrier2(m_commandBuffer, &dependency);
    }

    const StateInfo after = stateInfo(ResourceState::ShaderRead);
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    barrier.dstStageMask = after.stages;
    barrier.dstAccessMask = after.access;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = after.layout;
    barrier.subresourceRange = {record->aspect, 0, record->mipLevels, 0, record->arrayLayers};
    vkCmdPipelineBarrier2(m_commandBuffer, &dependency);

    m_undo.push_back({true, texture.index, texture.generation, record->state});
    record->state = ResourceState::ShaderRead;
}

void VulkanCommandList::clearBuffer(BufferHandle buffer, u32 value) {
    if (!m_recording || m_inRendering) {
        fail("clearBuffer() must be called while recording, outside a render pass");
        return;
    }
    const BufferRecord* record = m_device.findBuffer(buffer);
    if (record == nullptr || record->state != ResourceState::CopyDest) {
        fail("clearBuffer(): invalid buffer or the buffer is not in the CopyDest state");
        return;
    }
    if (record->size % 4 != 0) {
        fail("clearBuffer(): the buffer size must be a multiple of 4");
        return;
    }
    vkCmdFillBuffer(m_commandBuffer, record->buffer, 0, VK_WHOLE_SIZE, value);
}

// ---- Rendering -------------------------------------------------------------------------------------

void VulkanCommandList::beginRendering(const RenderPassDesc& pass) {
    if (!m_recording || m_inRendering) {
        fail("beginRendering() must be called while recording and not already rendering");
        return;
    }
    const bool hasDepth = pass.depthAttachment.texture.isValid();
    if (pass.colorAttachmentCount > kMaxColorAttachments || (pass.colorAttachmentCount == 0 && !hasDepth)) {
        fail("beginRendering(): needs between 1 and 4 color attachments, or a depth attachment");
        return;
    }

    VkRenderingAttachmentInfo colors[kMaxColorAttachments]{};
    u32 width = 0;
    u32 height = 0;
    bool sizeSet = false;
    const auto checkSize = [&](u32 w, u32 h) {
        if (!sizeSet) {
            width = w;
            height = h;
            sizeSet = true;
            return true;
        }
        return w == width && h == height;
    };

    const auto attachmentView = [this](TextureHandle handle, const TextureRecord* record, u32 mipLevel,
                                       u32 arrayLayer) -> VkImageView {
        if (mipLevel >= record->mipLevels || arrayLayer >= record->arrayLayers) {
            return VK_NULL_HANDLE;
        }
        if (mipLevel == 0 && arrayLayer == 0 && record->mipLevels == 1 &&
            (!record->cube || record->arrayLayers == 1)) {
            return record->view;
        }
        return m_device.getImageView(handle, mipLevel, arrayLayer, VK_IMAGE_VIEW_TYPE_2D);
    };

    for (u32 i = 0; i < pass.colorAttachmentCount; ++i) {
        const ColorAttachment& attachment = pass.colorAttachments[i];
        const TextureRecord* record = m_device.findTexture(attachment.texture);
        if (record == nullptr || record->view == VK_NULL_HANDLE ||
            record->state != ResourceState::RenderTarget) {
            fail("beginRendering(): a color attachment is invalid or not in the RenderTarget state");
            return;
        }
        const VkImageView view =
            attachmentView(attachment.texture, record, attachment.mipLevel, attachment.arrayLayer);
        if (view == VK_NULL_HANDLE) {
            fail("beginRendering(): a color attachment refers to a missing mip level or array layer");
            return;
        }
        const u32 mipWidth = std::max(1u, record->width >> attachment.mipLevel);
        const u32 mipHeight = std::max(1u, record->height >> attachment.mipLevel);
        if (!checkSize(mipWidth, mipHeight)) {
            fail("beginRendering(): all attachments must have the same size");
            return;
        }
        colors[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colors[i].imageView = view;
        colors[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colors[i].loadOp = toVkLoadOp(attachment.loadOp);
        colors[i].storeOp = toVkStoreOp(attachment.storeOp);
        for (u32 channel = 0; channel < 4; ++channel) {
            colors[i].clearValue.color.float32[channel] = attachment.clearValue[channel];
        }
    }

    VkRenderingAttachmentInfo depth =
        makeInfo<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
    if (hasDepth) {
        const TextureRecord* record = m_device.findTexture(pass.depthAttachment.texture);
        if (record == nullptr || record->view == VK_NULL_HANDLE ||
            record->state != ResourceState::DepthWrite) {
            fail("beginRendering(): the depth attachment is invalid or not in the DepthWrite state");
            return;
        }
        if (!checkSize(std::max(1u, record->width >> pass.depthAttachment.mipLevel),
                       std::max(1u, record->height >> pass.depthAttachment.mipLevel))) {
            fail("beginRendering(): all attachments must have the same size");
            return;
        }
        const VkImageView depthView =
            (pass.depthAttachment.mipLevel == 0 && pass.depthAttachment.arrayLayer == 0 &&
             record->mipLevels == 1 && record->arrayLayers == 1)
                ? record->view
                : m_device.getImageView(pass.depthAttachment.texture, pass.depthAttachment.mipLevel,
                                        pass.depthAttachment.arrayLayer, VK_IMAGE_VIEW_TYPE_2D);
        if (depthView == VK_NULL_HANDLE) {
            fail("beginRendering(): the depth attachment refers to a missing mip level or array layer");
            return;
        }
        depth.imageView = depthView;
        depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth.loadOp = toVkLoadOp(pass.depthAttachment.loadOp);
        depth.storeOp = toVkStoreOp(pass.depthAttachment.storeOp);
        depth.clearValue.depthStencil = {pass.depthAttachment.clearDepth, 0};
    }

    VkRenderingInfo renderingInfo = makeInfo<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
    renderingInfo.renderArea = {{0, 0}, {width, height}};
    renderingInfo.layerCount = 1;
    renderingInfo.colorAttachmentCount = pass.colorAttachmentCount;
    renderingInfo.pColorAttachments = colors;
    renderingInfo.pDepthAttachment = hasDepth ? &depth : nullptr;
    vkCmdBeginRendering(m_commandBuffer, &renderingInfo);
    m_inRendering = true;

    setViewport(0.0f, 0.0f, static_cast<f32>(width), static_cast<f32>(height), 0.0f, 1.0f);
    setScissor(0, 0, width, height);
}

void VulkanCommandList::endRendering() {
    if (!m_inRendering) {
        fail("endRendering() called outside a render pass");
        return;
    }
    vkCmdEndRendering(m_commandBuffer);
    m_inRendering = false;
}

void VulkanCommandList::setViewport(f32 x, f32 y, f32 width, f32 height, f32 minDepth, f32 maxDepth) {
    if (!m_recording) {
        fail("setViewport() called while not recording");
        return;
    }
    const VkViewport viewport{x, y, width, height, minDepth, maxDepth};
    vkCmdSetViewport(m_commandBuffer, 0, 1, &viewport);
}

void VulkanCommandList::setScissor(i32 x, i32 y, u32 width, u32 height) {
    if (!m_recording) {
        fail("setScissor() called while not recording");
        return;
    }
    const VkRect2D scissor{{x, y}, {width, height}};
    vkCmdSetScissor(m_commandBuffer, 0, 1, &scissor);
}

// ---- Binding and drawing ---------------------------------------------------------------------------

void VulkanCommandList::bindPipeline(PipelineHandle pipeline) {
    const PipelineRecord* record = m_device.findPipeline(pipeline);
    if (!m_recording || record == nullptr) {
        fail("bindPipeline(): not recording, or the pipeline handle is invalid");
        return;
    }
    if (record->kind != PipelineKind::Graphics && record->kind != PipelineKind::Mesh) {
        fail("bindPipeline(): the pipeline is not a graphics or mesh pipeline");
        return;
    }
    vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, record->pipeline);
    const VkDescriptorSet bindlessSet = m_device.bindlessSet();
    vkCmdBindDescriptorSets(m_commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, record->layout, 0, 1,
                            &bindlessSet, 0, nullptr);
    m_hasPipeline = true;
    m_pipelineKind = record->kind;
    m_pipelineLayout = record->layout;
    m_pushConstantBytes = record->pushConstantBytes;
    m_pushStages = record->pushStages;
}

void VulkanCommandList::bindComputePipeline(PipelineHandle pipeline) {
    const PipelineRecord* record = m_device.findPipeline(pipeline);
    if (!m_recording || m_inRendering || record == nullptr) {
        fail("bindComputePipeline(): not recording, inside a render pass, or invalid pipeline handle");
        return;
    }
    if (record->kind != PipelineKind::Compute) {
        fail("bindComputePipeline(): the pipeline is not a compute pipeline");
        return;
    }
    vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, record->pipeline);
    const VkDescriptorSet bindlessSet = m_device.bindlessSet();
    vkCmdBindDescriptorSets(m_commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, record->layout, 0, 1,
                            &bindlessSet, 0, nullptr);
    m_hasPipeline = true;
    m_pipelineKind = PipelineKind::Compute;
    m_pipelineLayout = record->layout;
    m_pushConstantBytes = record->pushConstantBytes;
    m_pushStages = record->pushStages;
}

void VulkanCommandList::bindVertexBuffer(u32 slot, BufferHandle buffer, usize offsetBytes) {
    const BufferRecord* record = m_device.findBuffer(buffer);
    if (!m_recording || record == nullptr || record->state != ResourceState::VertexBuffer ||
        offsetBytes >= record->size || slot >= kMaxVertexBindings) {
        fail("bindVertexBuffer(): invalid buffer, offset or slot, or the buffer is not in the VertexBuffer "
             "state");
        return;
    }
    const VkDeviceSize offset = offsetBytes;
    vkCmdBindVertexBuffers(m_commandBuffer, slot, 1, &record->buffer, &offset);
}

void VulkanCommandList::bindIndexBuffer(BufferHandle buffer, IndexType indexType, usize offsetBytes) {
    const BufferRecord* record = m_device.findBuffer(buffer);
    if (!m_recording || record == nullptr || record->state != ResourceState::IndexBuffer ||
        offsetBytes >= record->size) {
        fail("bindIndexBuffer(): invalid buffer or offset, or the buffer is not in the IndexBuffer state");
        return;
    }
    vkCmdBindIndexBuffer(m_commandBuffer, record->buffer, offsetBytes,
                         indexType == IndexType::Uint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
}

void VulkanCommandList::setPushConstants(const void* data, u32 sizeBytes) {
    if (!m_recording || !m_hasPipeline) {
        fail("setPushConstants(): bind a pipeline first");
        return;
    }
    if (data == nullptr || sizeBytes == 0 || sizeBytes % 4 != 0 || sizeBytes > m_pushConstantBytes) {
        fail("setPushConstants(): bad size (must be a non-zero multiple of 4 and fit the pipeline's push "
             "constants)");
        return;
    }
    vkCmdPushConstants(m_commandBuffer, m_pipelineLayout, m_pushStages, 0, sizeBytes, data);
}

void VulkanCommandList::draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance) {
    if (!m_inRendering || !m_hasPipeline || m_pipelineKind != PipelineKind::Graphics) {
        fail("draw(): needs an active render pass and a bound graphics pipeline");
        return;
    }
    vkCmdDraw(m_commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
}

void VulkanCommandList::drawIndexed(u32 indexCount, u32 instanceCount, u32 firstIndex, i32 vertexOffset,
                                    u32 firstInstance) {
    if (!m_inRendering || !m_hasPipeline || m_pipelineKind != PipelineKind::Graphics) {
        fail("drawIndexed(): needs an active render pass and a bound graphics pipeline");
        return;
    }
    vkCmdDrawIndexed(m_commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

void VulkanCommandList::drawIndexedIndirect(BufferHandle args, usize offset, u32 drawCount, u32 stride) {
    if (!m_inRendering || !m_hasPipeline || m_pipelineKind != PipelineKind::Graphics) {
        fail("drawIndexedIndirect(): needs an active render pass and a bound graphics pipeline");
        return;
    }
    const BufferRecord* record = m_device.findBuffer(args);
    if (record == nullptr || record->state != ResourceState::IndirectArgument || stride % 4 != 0 ||
        offset % 4 != 0 || drawCount == 0 || offset > record->size ||
        (drawCount > 1 && stride < sizeof(DrawIndexedIndirectCommand)) ||
        static_cast<u64>(drawCount - 1) * stride + sizeof(DrawIndexedIndirectCommand) >
            record->size - offset) {
        fail("drawIndexedIndirect(): invalid arguments buffer, state, offset, count or stride");
        return;
    }
    vkCmdDrawIndexedIndirect(m_commandBuffer, record->buffer, offset, drawCount, stride);
}

void VulkanCommandList::drawIndexedIndirectCount(BufferHandle args, usize offset, BufferHandle countBuffer,
                                                 usize countOffset, u32 maxDrawCount, u32 stride) {
    if (!m_inRendering || !m_hasPipeline || m_pipelineKind != PipelineKind::Graphics) {
        fail("drawIndexedIndirectCount(): needs an active render pass and a bound graphics pipeline");
        return;
    }
    if (!m_device.info().drawIndirectCount) {
        fail("drawIndexedIndirectCount(): not supported by this device; use drawIndexedIndirect()");
        return;
    }
    const BufferRecord* argRecord = m_device.findBuffer(args);
    const BufferRecord* countRecord = m_device.findBuffer(countBuffer);
    if (argRecord == nullptr || countRecord == nullptr ||
        argRecord->state != ResourceState::IndirectArgument ||
        countRecord->state != ResourceState::IndirectArgument || stride % 4 != 0 || offset % 4 != 0 ||
        countOffset % 4 != 0 || maxDrawCount == 0 || stride < sizeof(DrawIndexedIndirectCommand) ||
        offset > argRecord->size ||
        static_cast<u64>(maxDrawCount - 1) * stride + sizeof(DrawIndexedIndirectCommand) >
            argRecord->size - offset ||
        countOffset > countRecord->size || sizeof(u32) > countRecord->size - countOffset) {
        fail("drawIndexedIndirectCount(): invalid arguments/count buffer, state, offset, count or stride");
        return;
    }
    vkCmdDrawIndexedIndirectCount(m_commandBuffer, argRecord->buffer, offset, countRecord->buffer,
                                  countOffset, maxDrawCount, stride);
}

void VulkanCommandList::drawMeshTasks(u32 groupsX, u32 groupsY, u32 groupsZ) {
    if (!m_recording || !m_inRendering || !m_hasPipeline || m_pipelineKind != PipelineKind::Mesh) {
        fail("drawMeshTasks(): needs an active render pass and a bound mesh pipeline");
        return;
    }
    if (groupsX == 0 || groupsY == 0 || groupsZ == 0 || groupsX > m_device.maxTaskWorkGroupCount(0) ||
        groupsY > m_device.maxTaskWorkGroupCount(1) || groupsZ > m_device.maxTaskWorkGroupCount(2)) {
        fail("drawMeshTasks(): invalid workgroup count");
        return;
    }
    vkCmdDrawMeshTasksEXT(m_commandBuffer, groupsX, groupsY, groupsZ);
}

void VulkanCommandList::dispatch(u32 groupsX, u32 groupsY, u32 groupsZ) {
    if (!m_recording || m_inRendering || !m_hasPipeline || m_pipelineKind != PipelineKind::Compute) {
        fail("dispatch(): needs a bound compute pipeline and no active render pass");
        return;
    }
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(m_device.physicalDevice(), &properties);
    const VkPhysicalDeviceLimits& limits = properties.limits;
    if (groupsX == 0 || groupsY == 0 || groupsZ == 0 || groupsX > limits.maxComputeWorkGroupCount[0] ||
        groupsY > limits.maxComputeWorkGroupCount[1] || groupsZ > limits.maxComputeWorkGroupCount[2]) {
        fail("dispatch(): invalid workgroup count");
        return;
    }
    vkCmdDispatch(m_commandBuffer, groupsX, groupsY, groupsZ);
}

void VulkanCommandList::dispatchIndirect(BufferHandle args, usize offset) {
    if (!m_recording || m_inRendering || !m_hasPipeline || m_pipelineKind != PipelineKind::Compute) {
        fail("dispatchIndirect(): needs a bound compute pipeline and no active render pass");
        return;
    }
    const BufferRecord* record = m_device.findBuffer(args);
    if (record == nullptr || record->state != ResourceState::IndirectArgument || offset % 4 != 0 ||
        offset > record->size || 3 * sizeof(u32) > record->size - offset) {
        fail("dispatchIndirect(): invalid arguments buffer, state or offset");
        return;
    }
    vkCmdDispatchIndirect(m_commandBuffer, record->buffer, offset);
}

}  // namespace spes::rhi::vulkan
