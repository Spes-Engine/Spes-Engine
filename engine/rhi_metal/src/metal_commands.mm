#include "metal_internal.h"

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <algorithm>
#include <cstring>

#include "spes/core/log.h"

namespace spes::rhi_metal {

namespace {

constexpr const char* kLogCategory = "rhi_metal";

void* retainObjC(id object) {
    return object != nil ? (__bridge_retained void*)object : nullptr;
}

void releaseObjC(void* handle) {
    if (handle != nullptr) {
        (void)CFBridgingRelease(handle);
    }
}

template <typename T> T objc(void* handle) {
    return (__bridge T)handle;
}

MTLScissorRect makeScissor(i32 x, i32 y, NSUInteger width, NSUInteger height) {
    MTLScissorRect rect;
    rect.x = static_cast<NSUInteger>(std::max(0, x));
    rect.y = static_cast<NSUInteger>(std::max(0, y));
    rect.width = width;
    rect.height = height;
    return rect;
}

MTLLoadAction toMetalLoadOp(rhi::LoadOp op) {
    switch (op) {
    case rhi::LoadOp::Load:
        return MTLLoadActionLoad;
    case rhi::LoadOp::Clear:
        return MTLLoadActionClear;
    case rhi::LoadOp::DontCare:
        return MTLLoadActionDontCare;
    }
    return MTLLoadActionDontCare;
}

MTLStoreAction toMetalStoreOp(rhi::StoreOp op) {
    return op == rhi::StoreOp::Store ? MTLStoreActionStore : MTLStoreActionDontCare;
}

bool isWriteState(rhi::ResourceState state) {
    return state == rhi::ResourceState::ShaderWrite;
}

}  // namespace

MetalCommandList::MetalCommandList(MetalDevice& device) : m_device(device) {}

MetalCommandList::~MetalCommandList() {
    releaseEncoder();
    releaseObjC(m_renderPass);
    m_renderPass = nullptr;
    releaseObjC(m_commandBuffer);
    m_commandBuffer = nullptr;
}

void MetalCommandList::fail(const char* message) {
    ++m_errorCount;
    SPES_LOG_ERROR(kLogCategory, "command list: %s", message);
}

void MetalCommandList::begin() {
    releaseEncoder();
    releaseObjC(m_renderPass);
    m_renderPass = nullptr;
    releaseObjC(m_commandBuffer);
    id<MTLCommandBuffer> buffer = [objc<id<MTLCommandQueue>>(m_device.queueHandle()) commandBuffer];
    m_commandBuffer = retainObjC(buffer);
    if (m_device.validationEnabled()) {
        [buffer addCompletedHandler:^(id<MTLCommandBuffer> completed) {
          if (completed.error != nil) {
              SPES_LOG_ERROR(kLogCategory, "Metal command buffer error: %s",
                             [[completed.error localizedDescription] UTF8String]);
              m_device.recordDiagnosticError();
          }
        }];
    }
    m_undo.clear();
    m_boundPipeline = nullptr;
    m_pushBytes = 0;
    std::memset(m_pushData, 0, sizeof(m_pushData));
    std::memset(m_vertexBuffers, 0, sizeof(m_vertexBuffers));
    std::memset(m_vertexOffsets, 0, sizeof(m_vertexOffsets));
    m_indexBuffer = nullptr;
    m_hasIndexBuffer = false;
    m_viewport[0] = 0.0f;
    m_viewport[1] = 0.0f;
    m_viewport[2] = 1.0f;
    m_viewport[3] = 1.0f;
    m_viewport[4] = 0.0f;
    m_viewport[5] = 1.0f;
    m_scissor[0] = 0;
    m_scissor[1] = 0;
    m_scissor[2] = 1;
    m_scissor[3] = 1;
    m_recording = true;
    m_errorCount = 0;
}

rhi::Result<void> MetalCommandList::end() {
    if (!m_recording) {
        return makeError(rhi::ErrorCode::InvalidArgument, "end() called without a matching begin()");
    }
    if (m_inRendering) {
        fail("endRendering() was not called before end()");
        endRendering();
    }
    m_recording = false;
    if (m_errorCount > 0) {
        rollBackStates();  // this list will not run, so resources keep the states they had before it
        return makeError(rhi::ErrorCode::InvalidArgument,
                         "the command list had recording errors (see the log)");
    }
    m_undo.clear();
    return {};
}

void MetalCommandList::finishRecording() {
    releaseEncoder();
}

void MetalCommandList::rollBackStates() {
    for (usize i = m_undo.size(); i > 0; --i) {
        const StateUndo& undo = m_undo[i - 1];
        if (undo.isTexture) {
            if (MetalTexture* record = m_device.getTexture(rhi::TextureHandle{undo.index, undo.generation})) {
                record->state = undo.previous;
            }
        } else if (MetalBuffer* record = m_device.getBuffer(rhi::BufferHandle{undo.index, undo.generation})) {
            record->state = undo.previous;
        }
    }
    m_undo.clear();
}

void MetalCommandList::releaseEncoder() {
    id<MTLRenderCommandEncoder> render = objc<id<MTLRenderCommandEncoder>>(m_renderEncoder);
    id<MTLComputeCommandEncoder> compute = objc<id<MTLComputeCommandEncoder>>(m_computeEncoder);
    id<MTLBlitCommandEncoder> blit = objc<id<MTLBlitCommandEncoder>>(m_blitEncoder);
    if (render != nil) {
        [render endEncoding];
        if (render.error != nil) {
            SPES_LOG_ERROR(kLogCategory, "Metal render encoder error: %s",
                           [[render.error localizedDescription] UTF8String]);
            m_device.recordDiagnosticError();
        }
    }
    if (compute != nil) {
        [compute endEncoding];
        if (compute.error != nil) {
            SPES_LOG_ERROR(kLogCategory, "Metal compute encoder error: %s",
                           [[compute.error localizedDescription] UTF8String]);
            m_device.recordDiagnosticError();
        }
    }
    if (blit != nil) {
        [blit endEncoding];
        if (blit.error != nil) {
            SPES_LOG_ERROR(kLogCategory, "Metal blit encoder error: %s",
                           [[blit.error localizedDescription] UTF8String]);
            m_device.recordDiagnosticError();
        }
    }
    m_renderEncoder = nullptr;
    m_computeEncoder = nullptr;
    m_blitEncoder = nullptr;
    m_inRendering = false;
}

void MetalCommandList::beginComputeEncoder() {
    if (m_computeEncoder != nullptr) {
        return;
    }
    releaseEncoder();
    id<MTLComputeCommandEncoder> encoder =
        [objc<id<MTLCommandBuffer>>(m_commandBuffer) computeCommandEncoder];
    m_computeEncoder = (__bridge void*)encoder;
}

void MetalCommandList::endComputeEncoder() {
    if (m_computeEncoder == nullptr) {
        return;
    }
    id<MTLComputeCommandEncoder> encoder = objc<id<MTLComputeCommandEncoder>>(m_computeEncoder);
    [encoder endEncoding];
    if (encoder.error != nil) {
        SPES_LOG_ERROR(kLogCategory, "Metal compute encoder error: %s",
                       [[encoder.error localizedDescription] UTF8String]);
        m_device.recordDiagnosticError();
    }
    m_computeEncoder = nullptr;
}

void MetalCommandList::beginBlitEncoder() {
    if (m_blitEncoder != nullptr) {
        return;
    }
    releaseEncoder();
    id<MTLBlitCommandEncoder> encoder = [objc<id<MTLCommandBuffer>>(m_commandBuffer) blitCommandEncoder];
    m_blitEncoder = (__bridge void*)encoder;
}

void MetalCommandList::endBlitEncoder() {
    if (m_blitEncoder == nullptr) {
        return;
    }
    id<MTLBlitCommandEncoder> encoder = objc<id<MTLBlitCommandEncoder>>(m_blitEncoder);
    [encoder endEncoding];
    if (encoder.error != nil) {
        SPES_LOG_ERROR(kLogCategory, "Metal blit encoder error: %s",
                       [[encoder.error localizedDescription] UTF8String]);
        m_device.recordDiagnosticError();
    }
    m_blitEncoder = nullptr;
}

void MetalCommandList::ensureBindlessResidency(void* encoder) {
    id<MTLCommandEncoder> commandEncoder = objc<id<MTLCommandEncoder>>(encoder);
    id<MTLBuffer> argBuffer = objc<id<MTLBuffer>>(m_device.argumentBuffer(m_device.argumentBufferSlot()));
    if (argBuffer != nil) {
        [commandEncoder useResource:argBuffer usage:MTLResourceUsageRead];
    }
    for (void* resource : m_device.boundResources()) {
        id object = (__bridge id)resource;
        const MTLResourceUsage usage = [object conformsToProtocol:@protocol(MTLBuffer)]
                                           ? (MTLResourceUsageRead | MTLResourceUsageWrite)
                                           : MTLResourceUsageRead;
        [commandEncoder useResource:object usage:usage];
    }
}

void MetalCommandList::applyBindings(void* encoder, bool isCompute) {
    id<MTLBuffer> argBuffer = objc<id<MTLBuffer>>(m_device.argumentBuffer(m_device.argumentBufferSlot()));
    ensureBindlessResidency(encoder);
    if (isCompute) {
        id<MTLComputeCommandEncoder> compute = objc<id<MTLComputeCommandEncoder>>(encoder);
        if (m_pushBytes > 0) {
            [compute setBytes:m_pushData length:m_pushBytes atIndex:0];
        }
        [compute setBuffer:argBuffer offset:0 atIndex:1];
        return;
    }
    id<MTLRenderCommandEncoder> render = objc<id<MTLRenderCommandEncoder>>(encoder);
    if (m_boundPipeline != nullptr && m_boundPipeline->kind == PipelineKind::Mesh) {
        if (@available(macOS 13.0, *)) {
            if (m_pushBytes > 0) {
                [render setMeshBytes:m_pushData length:m_pushBytes atIndex:0];
                [render setFragmentBytes:m_pushData length:m_pushBytes atIndex:0];
            }
            [render setMeshBuffer:argBuffer offset:0 atIndex:1];
            [render setFragmentBuffer:argBuffer offset:0 atIndex:1];
        }
    } else {
        if (m_pushBytes > 0) {
            [render setVertexBytes:m_pushData length:m_pushBytes atIndex:0];
            [render setFragmentBytes:m_pushData length:m_pushBytes atIndex:0];
        }
        [render setVertexBuffer:argBuffer offset:0 atIndex:1];
        [render setFragmentBuffer:argBuffer offset:0 atIndex:1];
    }
}

// ---- Barriers (validated like Vulkan; Metal tracks resource hazards itself) --------------------------

void MetalCommandList::transition(rhi::BufferHandle buffer, rhi::ResourceState newState) {
    if (!m_recording || m_inRendering) {
        fail("transition() must be called while recording, outside a render pass");
        return;
    }
    MetalBuffer* record = m_device.getBuffer(buffer);
    if (record == nullptr) {
        fail("transition(): invalid or destroyed buffer handle");
        return;
    }
    if (!isBufferState(newState) || !bufferUsageAllows(record->desc.usage, newState)) {
        fail("transition(): the state is not valid for this buffer (wrong kind of state or missing usage "
             "flag)");
        return;
    }
    if (record->state == newState && !isWriteState(newState)) {
        return;
    }
    m_undo.push_back({false, buffer.index, buffer.generation, record->state});
    record->state = newState;
}

void MetalCommandList::transition(rhi::TextureHandle texture, rhi::ResourceState newState) {
    if (!m_recording || m_inRendering) {
        fail("transition() must be called while recording, outside a render pass");
        return;
    }
    MetalTexture* record = m_device.getTexture(texture);
    if (record == nullptr) {
        fail("transition(): invalid or destroyed texture handle");
        return;
    }
    if (!isTextureState(newState) || !textureUsageAllows(record->desc.usage, newState)) {
        fail("transition(): the state is not valid for this texture (wrong kind of state or missing usage "
             "flag)");
        return;
    }
    if (record->state == newState && !isWriteState(newState)) {
        return;
    }
    m_undo.push_back({true, texture.index, texture.generation, record->state});
    record->state = newState;
}

// ---- Copies ----------------------------------------------------------------------------------------

void MetalCommandList::copyBuffer(rhi::BufferHandle source, rhi::BufferHandle destination, usize sizeBytes,
                                  usize sourceOffset, usize destinationOffset) {
    if (!m_recording || m_inRendering) {
        fail("copyBuffer() must be called while recording, outside a render pass");
        return;
    }
    const MetalBuffer* src = m_device.getBuffer(source);
    const MetalBuffer* dst = m_device.getBuffer(destination);
    if (src == nullptr || dst == nullptr) {
        fail("copyBuffer(): invalid or destroyed buffer handle");
        return;
    }
    if (src->state != rhi::ResourceState::CopySource || dst->state != rhi::ResourceState::CopyDest) {
        fail("copyBuffer(): the source must be in CopySource and the destination in CopyDest");
        return;
    }
    if (sizeBytes == 0 || sourceOffset > src->desc.size || sizeBytes > src->desc.size - sourceOffset ||
        destinationOffset > dst->desc.size || sizeBytes > dst->desc.size - destinationOffset) {
        fail("copyBuffer(): the copy range is empty or outside a buffer");
        return;
    }
    beginBlitEncoder();
    [objc<id<MTLBlitCommandEncoder>>(m_blitEncoder) copyFromBuffer:objc<id<MTLBuffer>>(src->object)
                                                      sourceOffset:sourceOffset
                                                          toBuffer:objc<id<MTLBuffer>>(dst->object)
                                                 destinationOffset:destinationOffset
                                                              size:sizeBytes];
}

void MetalCommandList::copyBufferToTexture(rhi::BufferHandle source, rhi::TextureHandle destination,
                                           u32 mipLevel, usize bufferOffset, u32 arrayLayer) {
    if (!m_recording || m_inRendering) {
        fail("copyBufferToTexture() must be called while recording, outside a render pass");
        return;
    }
    const MetalBuffer* src = m_device.getBuffer(source);
    const MetalTexture* dst = m_device.getTexture(destination);
    if (src == nullptr || dst == nullptr) {
        fail("copyBufferToTexture(): invalid or destroyed handle");
        return;
    }
    if (src->state != rhi::ResourceState::CopySource || dst->state != rhi::ResourceState::CopyDest) {
        fail("copyBufferToTexture(): the buffer must be in CopySource and the texture in CopyDest");
        return;
    }
    if (mipLevel >= dst->desc.mipLevels || arrayLayer >= dst->desc.arrayLayers || (bufferOffset % 4) != 0) {
        fail("copyBufferToTexture(): invalid mip level, array layer or unaligned buffer offset");
        return;
    }
    const u32 width = std::max(1u, dst->desc.width >> mipLevel);
    const u32 height = std::max(1u, dst->desc.height >> mipLevel);
    const usize bytes = static_cast<usize>(width) * height * rhi::formatSizeBytes(dst->desc.format);
    if (bufferOffset > src->desc.size || bytes > src->desc.size - bufferOffset) {
        fail("copyBufferToTexture(): the buffer is smaller than the texture mip");
        return;
    }
    // Upload buffers are MTLStorageModeShared; replaceRegion writes the already-visible CPU bytes
    // into the private texture. Metal has no GPU-side buffer -> texture blit command.
    const u8* data = static_cast<const u8*>(m_device.mapBuffer(source));
    if (data == nullptr) {
        fail("copyBufferToTexture(): the source buffer is not CPU visible");
        return;
    }
    releaseEncoder();
    const NSUInteger slice = dst->desc.cube ? arrayLayer % 6 : arrayLayer;
    [objc<id<MTLTexture>>(dst->object)
        replaceRegion:MTLRegionMake2D(0, 0, width, height)
          mipmapLevel:mipLevel
                slice:slice
            withBytes:data + bufferOffset
          bytesPerRow:static_cast<NSUInteger>(width * rhi::formatSizeBytes(dst->desc.format))];
}

void MetalCommandList::copyTextureToBuffer(rhi::TextureHandle source, rhi::BufferHandle destination) {
    if (!m_recording || m_inRendering) {
        fail("copyTextureToBuffer() must be called while recording, outside a render pass");
        return;
    }
    const MetalTexture* src = m_device.getTexture(source);
    const MetalBuffer* dst = m_device.getBuffer(destination);
    if (src == nullptr || dst == nullptr) {
        fail("copyTextureToBuffer(): invalid or destroyed handle");
        return;
    }
    if (src->state != rhi::ResourceState::CopySource || dst->state != rhi::ResourceState::CopyDest) {
        fail("copyTextureToBuffer(): the texture must be in CopySource and the buffer in CopyDest");
        return;
    }
    if (dst->desc.size <
        static_cast<usize>(src->desc.width) * src->desc.height * rhi::formatSizeBytes(src->desc.format)) {
        fail("copyTextureToBuffer(): the buffer is smaller than the texture");
        return;
    }
    void* pipeline = m_device.readbackPipeline(src->desc.format);
    if (pipeline == nullptr) {
        fail("copyTextureToBuffer(): unsupported Metal readback format");
        return;
    }
    releaseEncoder();
    @autoreleasepool {
        id<MTLComputeCommandEncoder> encoder =
            [objc<id<MTLCommandBuffer>>(m_commandBuffer) computeCommandEncoder];
        [encoder setComputePipelineState:objc<id<MTLComputePipelineState>>(pipeline)];
        [encoder setTexture:objc<id<MTLTexture>>(src->object) atIndex:0];
        [encoder setBuffer:objc<id<MTLBuffer>>(dst->object) offset:0 atIndex:0];
        const u32 size[2] = {src->desc.width, src->desc.height};
        [encoder setBytes:size length:sizeof(size) atIndex:1];
        [encoder dispatchThreads:MTLSizeMake(src->desc.width, src->desc.height, 1)
            threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
        [encoder endEncoding];
        if (encoder.error != nil) {
            SPES_LOG_ERROR(kLogCategory, "Metal readback encoder error: %s",
                           [[encoder.error localizedDescription] UTF8String]);
            m_device.recordDiagnosticError();
        }
    }
}

void MetalCommandList::generateMips(rhi::TextureHandle texture) {
    if (!m_recording || m_inRendering) {
        fail("generateMips() must be called while recording, outside a render pass");
        return;
    }
    MetalTexture* record = m_device.getTexture(texture);
    if (record == nullptr) {
        fail("generateMips(): invalid or destroyed texture handle");
        return;
    }
    if (record->desc.mipLevels <= 1) {
        fail("generateMips(): the texture has only one mip level");
        return;
    }
    if (record->state != rhi::ResourceState::CopySource && record->state != rhi::ResourceState::CopyDest) {
        fail("generateMips(): the texture must be in CopySource or CopyDest");
        return;
    }
    if (!textureUsageAllows(record->desc.usage, rhi::ResourceState::CopySource) ||
        !textureUsageAllows(record->desc.usage, rhi::ResourceState::CopyDest)) {
        fail("generateMips(): the texture needs both CopySource and CopyDest usage");
        return;
    }
    releaseEncoder();
    @autoreleasepool {
        id<MTLComputeCommandEncoder> encoder =
            [objc<id<MTLCommandBuffer>>(m_commandBuffer) computeCommandEncoder];
        [encoder generateMipmapsForTexture:objc<id<MTLTexture>>(record->object)];
        [encoder endEncoding];
        if (encoder.error != nil) {
            SPES_LOG_ERROR(kLogCategory, "Metal mipmap encoder error: %s",
                           [[encoder.error localizedDescription] UTF8String]);
            m_device.recordDiagnosticError();
        }
    }
    m_undo.push_back({true, texture.index, texture.generation, record->state});
    record->state = rhi::ResourceState::ShaderRead;
}

void MetalCommandList::clearBuffer(rhi::BufferHandle buffer, u32 value) {
    if (!m_recording || m_inRendering) {
        fail("clearBuffer() must be called while recording, outside a render pass");
        return;
    }
    const MetalBuffer* record = m_device.getBuffer(buffer);
    if (record == nullptr || record->state != rhi::ResourceState::CopyDest) {
        fail("clearBuffer(): invalid buffer or the buffer is not in the CopyDest state");
        return;
    }
    if (record->desc.size % 4 != 0) {
        fail("clearBuffer(): the buffer size must be a multiple of 4");
        return;
    }
    id<MTLBuffer> metalBuffer = objc<id<MTLBuffer>>(record->object);
    beginBlitEncoder();
    [objc<id<MTLBlitCommandEncoder>>(m_blitEncoder) fillBuffer:metalBuffer
                                                         range:NSMakeRange(0, metalBuffer.length)
                                                         value:value];
}

// ---- Rendering -------------------------------------------------------------------------------------

void MetalCommandList::beginRendering(const rhi::RenderPassDesc& pass) {
    if (!m_recording || m_inRendering) {
        fail("beginRendering() must be called while recording and not already rendering");
        return;
    }
    const bool hasDepth = pass.depthAttachment.texture.isValid();
    if (pass.colorAttachmentCount > rhi::kMaxColorAttachments ||
        (pass.colorAttachmentCount == 0 && !hasDepth)) {
        fail("beginRendering(): needs between 1 and 4 color attachments, or a depth attachment");
        return;
    }

    @autoreleasepool {
        MTLRenderPassDescriptor* descriptor = [[MTLRenderPassDescriptor alloc] init];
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

        for (u32 i = 0; i < pass.colorAttachmentCount; ++i) {
            const rhi::ColorAttachment& attachment = pass.colorAttachments[i];
            const MetalTexture* record = m_device.getTexture(attachment.texture);
            if (record == nullptr || record->state != rhi::ResourceState::RenderTarget) {
                fail("beginRendering(): a color attachment is invalid or not in the RenderTarget state");
                return;
            }
            if (attachment.mipLevel >= record->desc.mipLevels ||
                attachment.arrayLayer >= record->desc.arrayLayers) {
                fail("beginRendering(): a color attachment refers to a missing mip level or array layer");
                return;
            }
            if (!checkSize(std::max(1u, record->desc.width >> attachment.mipLevel),
                           std::max(1u, record->desc.height >> attachment.mipLevel))) {
                fail("beginRendering(): all attachments must have the same size");
                return;
            }
            id<MTLTexture> texture = objc<id<MTLTexture>>(record->object);
            if (attachment.mipLevel != 0 || attachment.arrayLayer != 0 ||
                (record->desc.cube && record->desc.arrayLayers > 6) || record->desc.arrayLayers > 1) {
                texture = [texture newTextureViewWithPixelFormat:texture.pixelFormat
                                                     textureType:MTLTextureType2D
                                                          levels:NSMakeRange(attachment.mipLevel, 1)
                                                          slices:NSMakeRange(attachment.arrayLayer, 1)];
            }
            MTLRenderPassColorAttachmentDescriptor* target = descriptor.colorAttachments[i];
            target.texture = texture;
            target.loadAction = toMetalLoadOp(attachment.loadOp);
            target.storeAction = toMetalStoreOp(attachment.storeOp);
            target.clearColor = MTLClearColorMake(attachment.clearValue[0], attachment.clearValue[1],
                                                  attachment.clearValue[2], attachment.clearValue[3]);
        }

        if (hasDepth) {
            const rhi::DepthAttachment& attachment = pass.depthAttachment;
            const MetalTexture* record = m_device.getTexture(attachment.texture);
            if (record == nullptr || record->state != rhi::ResourceState::DepthWrite) {
                fail("beginRendering(): the depth attachment is invalid or not in the DepthWrite state");
                return;
            }
            if (attachment.mipLevel >= record->desc.mipLevels ||
                attachment.arrayLayer >= record->desc.arrayLayers) {
                fail("beginRendering(): the depth attachment refers to a missing mip level or array layer");
                return;
            }
            if (!checkSize(std::max(1u, record->desc.width >> attachment.mipLevel),
                           std::max(1u, record->desc.height >> attachment.mipLevel))) {
                fail("beginRendering(): all attachments must have the same size");
                return;
            }
            id<MTLTexture> texture = objc<id<MTLTexture>>(record->object);
            if (attachment.mipLevel != 0 || attachment.arrayLayer != 0 || record->desc.arrayLayers > 1) {
                texture = [texture newTextureViewWithPixelFormat:texture.pixelFormat
                                                     textureType:MTLTextureType2D
                                                          levels:NSMakeRange(attachment.mipLevel, 1)
                                                          slices:NSMakeRange(attachment.arrayLayer, 1)];
            }
            descriptor.depthAttachment.texture = texture;
            descriptor.depthAttachment.loadAction = toMetalLoadOp(attachment.loadOp);
            descriptor.depthAttachment.storeAction = toMetalStoreOp(attachment.storeOp);
            descriptor.depthAttachment.clearDepth = static_cast<double>(attachment.clearDepth);
        }

        releaseEncoder();
        releaseObjC(m_renderPass);
        m_renderPass = retainObjC(descriptor);
        m_renderEncoder = (__bridge void*)[objc<id<MTLCommandBuffer>>(m_commandBuffer)
            renderCommandEncoderWithDescriptor:descriptor];
        m_inRendering = true;
        setViewport(0.0f, 0.0f, static_cast<f32>(width), static_cast<f32>(height), 0.0f, 1.0f);
        setScissor(0, 0, width, height);
    }
}

void MetalCommandList::endRendering() {
    if (!m_inRendering) {
        fail("endRendering() called outside a render pass");
        return;
    }
    id<MTLRenderCommandEncoder> encoder = objc<id<MTLRenderCommandEncoder>>(m_renderEncoder);
    [encoder endEncoding];
    if (encoder.error != nil) {
        SPES_LOG_ERROR(kLogCategory, "Metal render encoder error: %s",
                       [[encoder.error localizedDescription] UTF8String]);
        m_device.recordDiagnosticError();
    }
    m_renderEncoder = nullptr;
    m_inRendering = false;
}

void MetalCommandList::restartRenderEncoder() {
    id<MTLRenderPassDescriptor> descriptor = objc<id<MTLRenderPassDescriptor>>(m_renderPass);
    for (u32 i = 0; i < rhi::kMaxColorAttachments; ++i) {
        MTLRenderPassColorAttachmentDescriptor* attachment = descriptor.colorAttachments[i];
        if (attachment.texture != nil) {
            attachment.loadAction = MTLLoadActionLoad;
            attachment.storeAction = MTLStoreActionStore;
        }
    }
    if (descriptor.depthAttachment.texture != nil) {
        descriptor.depthAttachment.loadAction = MTLLoadActionLoad;
        descriptor.depthAttachment.storeAction = MTLStoreActionStore;
    }
    id<MTLRenderCommandEncoder> encoder =
        [objc<id<MTLCommandBuffer>>(m_commandBuffer) renderCommandEncoderWithDescriptor:descriptor];
    m_renderEncoder = (__bridge void*)encoder;
    m_inRendering = true;

    const MTLViewport viewport = {m_viewport[0], m_viewport[1], m_viewport[2],
                                  m_viewport[3], m_viewport[4], m_viewport[5]};
    [encoder setViewport:viewport];
    [encoder setScissorRect:makeScissor(m_scissor[0], m_scissor[1], static_cast<NSUInteger>(m_scissor[2]),
                                        static_cast<NSUInteger>(m_scissor[3]))];
    if (m_boundPipeline != nullptr) {
        [encoder setRenderPipelineState:objc<id<MTLRenderPipelineState>>(m_boundPipeline->object)];
        if (m_boundPipeline->depthState != nullptr) {
            [encoder setDepthStencilState:objc<id<MTLDepthStencilState>>(m_boundPipeline->depthState)];
        }
        applyBindings(m_renderEncoder, false);
    }
    for (u32 slot = 0; slot < rhi::kMaxVertexBindings; ++slot) {
        if (m_vertexBuffers[slot] != nullptr) {
            [encoder setVertexBuffer:objc<id<MTLBuffer>>(m_vertexBuffers[slot])
                              offset:m_vertexOffsets[slot]
                             atIndex:slot];
        }
    }
    if (m_hasIndexBuffer) {
        [encoder
               setIndexBuffer:objc<id<MTLBuffer>>(m_indexBuffer)
                    indexType:m_indexType == rhi::IndexType::Uint16 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32
            indexBufferOffset:m_indexOffset];
    }
}

void MetalCommandList::setViewport(f32 x, f32 y, f32 width, f32 height, f32 minDepth, f32 maxDepth) {
    if (!m_recording) {
        fail("setViewport() called while not recording");
        return;
    }
    m_viewport[0] = x;
    m_viewport[1] = y;
    m_viewport[2] = width;
    m_viewport[3] = height;
    m_viewport[4] = minDepth;
    m_viewport[5] = maxDepth;
    if (m_renderEncoder != nullptr) {
        const MTLViewport viewport = {x, y, width, height, minDepth, maxDepth};
        [objc<id<MTLRenderCommandEncoder>>(m_renderEncoder) setViewport:viewport];
    }
}

void MetalCommandList::setScissor(i32 x, i32 y, u32 width, u32 height) {
    if (!m_recording) {
        fail("setScissor() called while not recording");
        return;
    }
    m_scissor[0] = x;
    m_scissor[1] = y;
    m_scissor[2] = static_cast<i32>(width);
    m_scissor[3] = static_cast<i32>(height);
    if (m_renderEncoder != nullptr) {
        [objc<id<MTLRenderCommandEncoder>>(m_renderEncoder)
            setScissorRect:makeScissor(x, y, static_cast<NSUInteger>(width),
                                       static_cast<NSUInteger>(height))];
    }
}

// ---- Binding and drawing ---------------------------------------------------------------------------

void MetalCommandList::bindPipeline(rhi::PipelineHandle pipeline) {
    MetalPipeline* record = m_device.getPipeline(pipeline);
    if (!m_recording || record == nullptr) {
        fail("bindPipeline(): not recording, or the pipeline handle is invalid");
        return;
    }
    if (record->kind != PipelineKind::Graphics && record->kind != PipelineKind::Mesh) {
        fail("bindPipeline(): the pipeline is not a graphics or mesh pipeline");
        return;
    }
    id<MTLRenderCommandEncoder> encoder = objc<id<MTLRenderCommandEncoder>>(m_renderEncoder);
    if (encoder != nil) {
        [encoder setRenderPipelineState:objc<id<MTLRenderPipelineState>>(record->object)];
        if (record->depthState != nullptr) {
            [encoder setDepthStencilState:objc<id<MTLDepthStencilState>>(record->depthState)];
        }
    }
    m_boundPipeline = record;
}

void MetalCommandList::bindComputePipeline(rhi::PipelineHandle pipeline) {
    MetalPipeline* record = m_device.getPipeline(pipeline);
    if (!m_recording || m_inRendering || record == nullptr) {
        fail("bindComputePipeline(): not recording, inside a render pass, or invalid pipeline handle");
        return;
    }
    if (record->kind != PipelineKind::Compute) {
        fail("bindComputePipeline(): the pipeline is not a compute pipeline");
        return;
    }
    id<MTLComputeCommandEncoder> encoder = objc<id<MTLComputeCommandEncoder>>(m_computeEncoder);
    if (encoder != nil) {
        [encoder setComputePipelineState:objc<id<MTLComputePipelineState>>(record->object)];
    }
    m_boundPipeline = record;
}

void MetalCommandList::bindVertexBuffer(u32 slot, rhi::BufferHandle buffer, usize offsetBytes) {
    const MetalBuffer* record = m_device.getBuffer(buffer);
    if (!m_recording || record == nullptr || record->state != rhi::ResourceState::VertexBuffer ||
        offsetBytes >= record->desc.size || slot >= rhi::kMaxVertexBindings) {
        fail("bindVertexBuffer(): invalid buffer, offset or slot, or the buffer is not in the VertexBuffer "
             "state");
        return;
    }
    m_vertexBuffers[slot] = record->object;
    m_vertexOffsets[slot] = offsetBytes;
    if (m_renderEncoder != nullptr) {
        [objc<id<MTLRenderCommandEncoder>>(m_renderEncoder)
            setVertexBuffer:objc<id<MTLBuffer>>(record->object)
                     offset:offsetBytes
                    atIndex:slot];
    }
}

void MetalCommandList::bindIndexBuffer(rhi::BufferHandle buffer, rhi::IndexType indexType,
                                       usize offsetBytes) {
    const MetalBuffer* record = m_device.getBuffer(buffer);
    if (!m_recording || record == nullptr || record->state != rhi::ResourceState::IndexBuffer ||
        offsetBytes >= record->desc.size) {
        fail("bindIndexBuffer(): invalid buffer or offset, or the buffer is not in the IndexBuffer state");
        return;
    }
    m_indexBuffer = record->object;
    m_indexType = indexType;
    m_indexOffset = offsetBytes;
    m_hasIndexBuffer = true;
    if (m_renderEncoder != nullptr) {
        [objc<id<MTLRenderCommandEncoder>>(m_renderEncoder)
               setIndexBuffer:objc<id<MTLBuffer>>(record->object)
                    indexType:indexType == rhi::IndexType::Uint16 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32
            indexBufferOffset:offsetBytes];
    }
}

void MetalCommandList::setPushConstants(const void* data, u32 sizeBytes) {
    if (!m_recording || m_boundPipeline == nullptr) {
        fail("setPushConstants(): bind a pipeline first");
        return;
    }
    if (data == nullptr || sizeBytes == 0 || sizeBytes % 4 != 0 ||
        sizeBytes > m_boundPipeline->pushConstantBytes) {
        fail("setPushConstants(): bad size (must be a non-zero multiple of 4 and fit the pipeline's push "
             "constants)");
        return;
    }
    std::memset(m_pushData, 0, sizeof(m_pushData));
    std::memcpy(m_pushData, data, sizeBytes);
    m_pushBytes = sizeBytes;
}

void MetalCommandList::draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance) {
    if (!m_inRendering || !m_recording || m_boundPipeline == nullptr ||
        m_boundPipeline->kind != PipelineKind::Graphics) {
        fail("draw(): needs an active render pass and a bound graphics pipeline");
        return;
    }
    id<MTLRenderCommandEncoder> encoder = objc<id<MTLRenderCommandEncoder>>(m_renderEncoder);
    applyBindings(m_renderEncoder, false);
    [encoder drawPrimitives:static_cast<MTLPrimitiveType>(m_boundPipeline->topology)
                vertexStart:firstVertex
                vertexCount:vertexCount
              instanceCount:instanceCount
               baseInstance:firstInstance];
}

void MetalCommandList::drawIndexed(u32 indexCount, u32 instanceCount, u32 firstIndex, i32 vertexOffset,
                                   u32 firstInstance) {
    if (!m_inRendering || !m_recording || m_boundPipeline == nullptr ||
        m_boundPipeline->kind != PipelineKind::Graphics || !m_hasIndexBuffer) {
        fail("drawIndexed(): needs an active render pass, a bound graphics pipeline and an index buffer");
        return;
    }
    id<MTLRenderCommandEncoder> encoder = objc<id<MTLRenderCommandEncoder>>(m_renderEncoder);
    applyBindings(m_renderEncoder, false);
    const NSUInteger indexSize = m_indexType == rhi::IndexType::Uint16 ? 2 : 4;
    [encoder
        drawIndexedPrimitives:static_cast<MTLPrimitiveType>(m_boundPipeline->topology)
                   indexCount:indexCount
                    indexType:m_indexType == rhi::IndexType::Uint16 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32
                  indexBuffer:objc<id<MTLBuffer>>(m_indexBuffer)
            indexBufferOffset:m_indexOffset + static_cast<NSUInteger>(firstIndex) * indexSize
                instanceCount:instanceCount
                   baseVertex:vertexOffset
                 baseInstance:firstInstance];
}

void MetalCommandList::drawIndexedIndirect(rhi::BufferHandle args, usize offset, u32 drawCount, u32 stride) {
    if (!m_inRendering || !m_recording || m_boundPipeline == nullptr ||
        m_boundPipeline->kind != PipelineKind::Graphics) {
        fail("drawIndexedIndirect(): needs an active render pass and a bound graphics pipeline");
        return;
    }
    const MetalBuffer* record = m_device.getBuffer(args);
    if (record == nullptr || record->state != rhi::ResourceState::IndirectArgument || stride % 4 != 0 ||
        offset % 4 != 0 || drawCount == 0 || offset > record->desc.size ||
        (drawCount > 1 && stride < sizeof(rhi::DrawIndexedIndirectCommand)) ||
        static_cast<u64>(drawCount - 1) * stride + sizeof(rhi::DrawIndexedIndirectCommand) >
            record->desc.size - offset) {
        fail("drawIndexedIndirect(): invalid arguments buffer, state, offset, count or stride");
        return;
    }
    // Metal's indirect indexed draw takes a single 20-byte MTLDrawIndexedPrimitivesIndirectArguments.
    id<MTLRenderCommandEncoder> encoder = objc<id<MTLRenderCommandEncoder>>(m_renderEncoder);
    applyBindings(m_renderEncoder, false);
    for (u32 i = 0; i < drawCount; ++i) {
        [encoder drawIndexedPrimitives:static_cast<MTLPrimitiveType>(m_boundPipeline->topology)
                             indexType:m_indexType == rhi::IndexType::Uint16 ? MTLIndexTypeUInt16
                                                                             : MTLIndexTypeUInt32
                           indexBuffer:objc<id<MTLBuffer>>(m_indexBuffer)
                     indexBufferOffset:m_indexOffset
                        indirectBuffer:objc<id<MTLBuffer>>(record->object)
                  indirectBufferOffset:offset + static_cast<NSUInteger>(i) * stride];
    }
}

void MetalCommandList::drawIndexedIndirectCount(rhi::BufferHandle args, usize offset,
                                                rhi::BufferHandle countBuffer, usize countOffset,
                                                u32 maxDrawCount, u32 stride) {
    if (!m_inRendering || !m_recording || m_boundPipeline == nullptr ||
        m_boundPipeline->kind != PipelineKind::Graphics) {
        fail("drawIndexedIndirectCount(): needs an active render pass and a bound graphics pipeline");
        return;
    }
    if (!m_device.info().drawIndirectCount) {
        fail("drawIndexedIndirectCount(): not supported by this device; use drawIndexedIndirect()");
        return;
    }
    const MetalBuffer* argRecord = m_device.getBuffer(args);
    const MetalBuffer* countRecord = m_device.getBuffer(countBuffer);
    if (argRecord == nullptr || countRecord == nullptr ||
        argRecord->state != rhi::ResourceState::IndirectArgument ||
        countRecord->state != rhi::ResourceState::IndirectArgument || stride % 4 != 0 || offset % 4 != 0 ||
        countOffset % 4 != 0 || maxDrawCount == 0 || stride < sizeof(rhi::DrawIndexedIndirectCommand) ||
        offset > argRecord->desc.size ||
        static_cast<u64>(maxDrawCount - 1) * stride + sizeof(rhi::DrawIndexedIndirectCommand) >
            argRecord->desc.size - offset ||
        countOffset > countRecord->desc.size || sizeof(u32) > countRecord->desc.size - countOffset) {
        fail("drawIndexedIndirectCount(): invalid arguments/count buffer, state, offset, count or stride");
        return;
    }
    void* scratch = m_device.scratchIndirectBuffer(maxDrawCount * sizeof(rhi::DrawIndexedIndirectCommand));
    if (scratch == nullptr) {
        fail("drawIndexedIndirectCount(): failed to allocate the scratch indirect buffer");
        return;
    }
    // End the render encoder, compact `args` into `scratch` using the visible draw count, then
    // restart the render pass with Load actions and rebind its state.
    endRendering();
    @autoreleasepool {
        id<MTLComputeCommandEncoder> compute =
            [objc<id<MTLCommandBuffer>>(m_commandBuffer) computeCommandEncoder];
        [compute setComputePipelineState:objc<id<MTLComputePipelineState>>(m_device.indirectPrepPipeline())];
        [compute setBuffer:objc<id<MTLBuffer>>(argRecord->object) offset:offset atIndex:0];
        [compute setBuffer:objc<id<MTLBuffer>>(countRecord->object) offset:countOffset atIndex:1];
        [compute setBuffer:objc<id<MTLBuffer>>(scratch) offset:0 atIndex:2];
        [compute setBytes:&maxDrawCount length:sizeof(maxDrawCount) atIndex:3];
        [compute dispatchThreads:MTLSizeMake(maxDrawCount, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        [compute endEncoding];
    }
    restartRenderEncoder();
    id<MTLRenderCommandEncoder> encoder = objc<id<MTLRenderCommandEncoder>>(m_renderEncoder);
    [encoder
        drawIndexedPrimitives:static_cast<MTLPrimitiveType>(m_boundPipeline->topology)
                    indexType:m_indexType == rhi::IndexType::Uint16 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32
                  indexBuffer:objc<id<MTLBuffer>>(m_indexBuffer)
            indexBufferOffset:m_indexOffset
               indirectBuffer:objc<id<MTLBuffer>>(scratch)
         indirectBufferOffset:0];
}

void MetalCommandList::drawMeshTasks(u32 groupsX, u32 groupsY, u32 groupsZ) {
    if (!m_recording || !m_inRendering || m_boundPipeline == nullptr ||
        m_boundPipeline->kind != PipelineKind::Mesh || groupsX == 0 || groupsY == 0 || groupsZ == 0) {
        fail(
            "drawMeshTasks(): needs an active render pass, a bound mesh pipeline and a non-zero group count");
        return;
    }
    if (@available(macOS 13.0, *)) {
        id<MTLRenderCommandEncoder> encoder = objc<id<MTLRenderCommandEncoder>>(m_renderEncoder);
        applyBindings(m_renderEncoder, false);
        const MTLSize groups = MTLSizeMake(groupsX, groupsY, groupsZ);
        if (m_boundPipeline->hasTaskStage) {
            [encoder drawMeshThreadgroups:groups
                threadsPerObjectThreadgroup:MTLSizeMake(32, 1, 1)
                  threadsPerMeshThreadgroup:MTLSizeMake(32, 1, 1)];
        } else {
            [encoder drawMeshThreadgroups:groups threadsPerMeshThreadgroup:MTLSizeMake(32, 1, 1)];
        }
    } else {
        fail("drawMeshTasks(): requires macOS 13 or newer");
    }
}

void MetalCommandList::dispatch(u32 groupsX, u32 groupsY, u32 groupsZ) {
    if (!m_recording || m_inRendering || m_boundPipeline == nullptr ||
        m_boundPipeline->kind != PipelineKind::Compute) {
        fail("dispatch(): needs a bound compute pipeline and no active render pass");
        return;
    }
    if (groupsX == 0 || groupsY == 0 || groupsZ == 0) {
        fail("dispatch(): invalid workgroup count");
        return;
    }
    beginComputeEncoder();
    id<MTLComputeCommandEncoder> encoder = objc<id<MTLComputeCommandEncoder>>(m_computeEncoder);
    [encoder setComputePipelineState:objc<id<MTLComputePipelineState>>(m_boundPipeline->object)];
    applyBindings(m_computeEncoder, true);
    [encoder dispatchThreadgroups:MTLSizeMake(groupsX, groupsY, groupsZ)
            threadsPerThreadgroup:MTLSizeMake(m_boundPipeline->threadGroupSize, 1, 1)];
}

void MetalCommandList::dispatchIndirect(rhi::BufferHandle args, usize offset) {
    if (!m_recording || m_inRendering || m_boundPipeline == nullptr ||
        m_boundPipeline->kind != PipelineKind::Compute) {
        fail("dispatchIndirect(): needs a bound compute pipeline and no active render pass");
        return;
    }
    const MetalBuffer* record = m_device.getBuffer(args);
    if (record == nullptr || record->state != rhi::ResourceState::IndirectArgument || offset % 4 != 0 ||
        offset > record->desc.size || 3 * sizeof(u32) > record->desc.size - offset) {
        fail("dispatchIndirect(): invalid arguments buffer, state or offset");
        return;
    }
    beginComputeEncoder();
    id<MTLComputeCommandEncoder> encoder = objc<id<MTLComputeCommandEncoder>>(m_computeEncoder);
    [encoder setComputePipelineState:objc<id<MTLComputePipelineState>>(m_boundPipeline->object)];
    applyBindings(m_computeEncoder, true);
    [encoder dispatchThreadgroupsWithIndirectBuffer:objc<id<MTLBuffer>>(record->object)
                               indirectBufferOffset:offset
                              threadsPerThreadgroup:MTLSizeMake(m_boundPipeline->threadGroupSize, 1, 1)];
}

}  // namespace spes::rhi_metal
