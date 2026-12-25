#include "spes/render/upload.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

#include "spes/core/assert.h"

namespace spes::render {
namespace {

template <typename T> Result<T> failed(const Error& error) {
    return error;
}

}  // namespace

Result<rhi::BufferHandle> uploadBuffer(rhi::Device& device, const void* data, usize sizeBytes,
                                       rhi::BufferUsage usage, const char* debugName) {
    SPES_ASSERT(data != nullptr || sizeBytes == 0, "uploadBuffer needs data for a non-empty buffer");
    if (sizeBytes == 0) {
        return failed<rhi::BufferHandle>(makeError(ErrorCode::InvalidArgument, "upload size must be > 0"));
    }

    const Result<rhi::BufferHandle> stagingResult =
        device.createBuffer({.size = sizeBytes,
                             .usage = rhi::BufferUsage::CopySource,
                             .memory = rhi::MemoryType::Upload,
                             .debugName = debugName});
    if (!stagingResult) {
        return stagingResult.error();
    }
    const rhi::BufferHandle staging = stagingResult.value();
    void* mapped = device.mapBuffer(staging);
    if (mapped == nullptr) {
        device.destroyBuffer(staging);
        return failed<rhi::BufferHandle>(
            makeError(ErrorCode::OutOfMemory, "could not map the upload buffer"));
    }
    std::memcpy(mapped, data, sizeBytes);
    device.flushBuffer(staging);

    const Result<rhi::BufferHandle> destinationResult =
        device.createBuffer({.size = sizeBytes,
                             .usage = usage | rhi::BufferUsage::CopyDest,
                             .memory = rhi::MemoryType::GpuOnly,
                             .debugName = debugName});
    if (!destinationResult) {
        device.destroyBuffer(staging);
        return destinationResult.error();
    }
    const rhi::BufferHandle destination = destinationResult.value();

    Result<std::unique_ptr<rhi::CommandList>> commandsResult = device.createCommandList();
    if (!commandsResult) {
        device.destroyBuffer(destination);
        device.destroyBuffer(staging);
        return commandsResult.error();
    }
    std::unique_ptr<rhi::CommandList> commands = std::move(commandsResult.value());
    commands->begin();
    commands->transition(staging, rhi::ResourceState::CopySource);
    commands->transition(destination, rhi::ResourceState::CopyDest);
    commands->copyBuffer(staging, destination, sizeBytes, 0, 0);
    // Leave the buffer in the state needed for its primary usage, so it can be bound directly.
    const rhi::ResourceState finalState =
        hasFlag(usage, rhi::BufferUsage::Vertex)    ? rhi::ResourceState::VertexBuffer
        : hasFlag(usage, rhi::BufferUsage::Index)   ? rhi::ResourceState::IndexBuffer
        : hasFlag(usage, rhi::BufferUsage::Uniform) ? rhi::ResourceState::ConstantBuffer
        : hasFlag(usage, rhi::BufferUsage::Storage) ? rhi::ResourceState::ShaderRead
                                                    : rhi::ResourceState::CopyDest;
    commands->transition(destination, finalState);
    Result<void> ended = commands->end();
    if (ended) {
        ended = device.submit(*commands);
    }
    commands.reset();
    device.destroyBuffer(staging);
    if (!ended) {
        device.destroyBuffer(destination);
        return ended.error();
    }
    return destination;
}

Result<rhi::TextureHandle> uploadTexture(rhi::Device& device, const void* data, usize sizeBytes,
                                         const rhi::TextureDesc& desc, bool generateMips) {
    SPES_ASSERT(data != nullptr, "uploadTexture needs CPU pixels");
    const usize expected = static_cast<usize>(desc.width) * desc.height * rhi::formatSizeBytes(desc.format);
    if (sizeBytes < expected) {
        return failed<rhi::TextureHandle>(
            makeError(ErrorCode::InvalidArgument, "uploadTexture: CPU data smaller than mip 0"));
    }
    if (generateMips && desc.mipLevels <= 1) {
        return failed<rhi::TextureHandle>(
            makeError(ErrorCode::InvalidArgument, "uploadTexture: generateMips requires mipLevels > 1"));
    }

    const Result<rhi::BufferHandle> stagingResult =
        device.createBuffer({.size = expected,
                             .usage = rhi::BufferUsage::CopySource,
                             .memory = rhi::MemoryType::Upload,
                             .debugName = desc.debugName});
    if (!stagingResult) {
        return stagingResult.error();
    }
    const rhi::BufferHandle staging = stagingResult.value();
    void* mapped = device.mapBuffer(staging);
    if (mapped == nullptr) {
        device.destroyBuffer(staging);
        return failed<rhi::TextureHandle>(
            makeError(ErrorCode::OutOfMemory, "could not map the upload buffer"));
    }
    std::memcpy(mapped, data, expected);
    device.flushBuffer(staging);

    rhi::TextureDesc gpuDesc = desc;
    gpuDesc.usage = desc.usage | rhi::TextureUsage::CopyDest;
    if (generateMips) {
        gpuDesc.usage |= rhi::TextureUsage::CopySource;  // blit mip 0 into the lower levels
    }
    const Result<rhi::TextureHandle> destinationResult = device.createTexture(gpuDesc);
    if (!destinationResult) {
        device.destroyBuffer(staging);
        return destinationResult.error();
    }
    const rhi::TextureHandle destination = destinationResult.value();

    Result<std::unique_ptr<rhi::CommandList>> commandsResult = device.createCommandList();
    if (!commandsResult) {
        device.destroyTexture(destination);
        device.destroyBuffer(staging);
        return commandsResult.error();
    }
    std::unique_ptr<rhi::CommandList> commands = std::move(commandsResult.value());
    commands->begin();
    commands->transition(staging, rhi::ResourceState::CopySource);
    commands->transition(destination, rhi::ResourceState::CopyDest);
    commands->copyBufferToTexture(staging, destination);
    if (generateMips) {
        commands->generateMips(destination);  // leaves the texture in ShaderRead
    } else {
        commands->transition(destination, rhi::ResourceState::ShaderRead);
    }
    Result<void> ended = commands->end();
    if (ended) {
        ended = device.submit(*commands);
    }
    commands.reset();
    device.destroyBuffer(staging);
    if (!ended) {
        device.destroyTexture(destination);
        return ended.error();
    }
    return destination;
}

Result<rhi::TextureHandle> uploadTextureMips(rhi::Device& device, std::span<const std::span<const u8>> mips,
                                             const rhi::TextureDesc& desc) {
    if (mips.empty() || mips.size() != desc.mipLevels) {
        return failed<rhi::TextureHandle>(
            makeError(ErrorCode::InvalidArgument, "uploadTextureMips: mip count mismatch"));
    }
    const usize bytesPerPixel = rhi::formatSizeBytes(desc.format);
    std::vector<usize> offsets;
    offsets.reserve(mips.size());
    usize total = 0;
    for (u32 level = 0; level < mips.size(); ++level) {
        const u32 width = std::max(1u, desc.width >> level);
        const u32 height = std::max(1u, desc.height >> level);
        const usize expected = static_cast<usize>(width) * height * bytesPerPixel;
        if (mips[level].size() < expected) {
            return failed<rhi::TextureHandle>(
                makeError(ErrorCode::InvalidArgument, "uploadTextureMips: mip data is too small"));
        }
        total = (total + 3u) & ~static_cast<usize>(3u);  // 4-byte alignment for copyBufferToTexture
        offsets.push_back(total);
        total += expected;
    }

    const Result<rhi::BufferHandle> stagingResult =
        device.createBuffer({.size = total,
                             .usage = rhi::BufferUsage::CopySource,
                             .memory = rhi::MemoryType::Upload,
                             .debugName = desc.debugName});
    if (!stagingResult) {
        return stagingResult.error();
    }
    const rhi::BufferHandle staging = stagingResult.value();
    void* mapped = device.mapBuffer(staging);
    if (mapped == nullptr) {
        device.destroyBuffer(staging);
        return failed<rhi::TextureHandle>(
            makeError(ErrorCode::OutOfMemory, "could not map the upload buffer"));
    }
    auto* bytes = static_cast<u8*>(mapped);
    for (u32 level = 0; level < mips.size(); ++level) {
        const u32 width = std::max(1u, desc.width >> level);
        const u32 height = std::max(1u, desc.height >> level);
        std::memcpy(bytes + offsets[level], mips[level].data(),
                    static_cast<usize>(width) * height * bytesPerPixel);
    }
    device.flushBuffer(staging);

    rhi::TextureDesc gpuDesc = desc;
    gpuDesc.usage = desc.usage | rhi::TextureUsage::CopyDest;
    const Result<rhi::TextureHandle> destinationResult = device.createTexture(gpuDesc);
    if (!destinationResult) {
        device.destroyBuffer(staging);
        return destinationResult.error();
    }
    const rhi::TextureHandle destination = destinationResult.value();

    Result<std::unique_ptr<rhi::CommandList>> commandsResult = device.createCommandList();
    if (!commandsResult) {
        device.destroyTexture(destination);
        device.destroyBuffer(staging);
        return commandsResult.error();
    }
    std::unique_ptr<rhi::CommandList> commands = std::move(commandsResult.value());
    commands->begin();
    commands->transition(staging, rhi::ResourceState::CopySource);
    commands->transition(destination, rhi::ResourceState::CopyDest);
    for (u32 level = 0; level < mips.size(); ++level) {
        commands->copyBufferToTexture(staging, destination, level, offsets[level]);
    }
    commands->transition(destination, rhi::ResourceState::ShaderRead);
    Result<void> ended = commands->end();
    if (ended) {
        ended = device.submit(*commands);
    }
    commands.reset();
    device.destroyBuffer(staging);
    if (!ended) {
        device.destroyTexture(destination);
        return ended.error();
    }
    return destination;
}

}  // namespace spes::render
