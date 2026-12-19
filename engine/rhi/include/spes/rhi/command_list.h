#pragma once

#include <span>

#include "spes/rhi/types.h"

namespace spes::rhi {

// A command list records GPU work. It is single-use: begin() -> record -> end(), then
// submit() on the Device. After submit the list is consumed; reset it with begin() for reuse.
// Recording outside a begin/end pair is a programming error (logged+ignored in release,
// asserted in debug). Backends may also reject misordered state (e.g. draw before a
// bound pipeline) as InvalidState.
class CommandList {
public:
    virtual ~CommandList() = default;

    CommandList() = default;
    CommandList(const CommandList&) = delete;
    CommandList& operator=(const CommandList&) = delete;
    CommandList(CommandList&&) = delete;
    CommandList& operator=(CommandList&&) = delete;

    virtual void begin() = 0;
    virtual void end() = 0;

    // Copy a host-provided buffer into a device buffer at byte offset.
    virtual void copyToBuffer(BufferHandle destination, u64 dstOffset, std::span<const std::byte> data) = 0;

    // Transition and begin rendering to the given attachments. Viewport/scissor track the
    // render area's size. Must be paired with endRendering().
    virtual void beginRendering(const RenderingDesc& desc) = 0;
    virtual void endRendering() = 0;

    virtual void bindPipeline(PipelineHandle pipeline) = 0;
    virtual void bindVertexBuffer(u32 binding, BufferHandle buffer, u64 offset = 0) = 0;
    virtual void bindIndexBuffer(BufferHandle buffer, u64 offset, IndexType indexType) = 0;

    // Bind a descriptor set created from the currently bound pipeline's layout (set 0).
    virtual void bindDescriptorSet(u32 set, DescriptorSetHandle descriptorSet) = 0;

    // Push constants for the currently bound pipeline. Stages is a ShaderStage flag mask.
    virtual void pushConstants(u8 stages, u32 offset, std::span<const std::byte> data) = 0;

    virtual void draw(u32 vertexCount, u32 instanceCount = 1, u32 firstVertex = 0, u32 firstInstance = 0) = 0;
    virtual void drawIndexed(u32 indexCount, u32 instanceCount = 1, u32 firstIndex = 0, i32 vertexOffset = 0,
                             u32 firstInstance = 0) = 0;
};

}  // namespace spes::rhi
