#include "metal_internal.h"

namespace spes::rhi_metal {

bool isBufferState(rhi::ResourceState state) {
    switch (state) {
    case rhi::ResourceState::CopySource:
    case rhi::ResourceState::CopyDest:
    case rhi::ResourceState::VertexBuffer:
    case rhi::ResourceState::IndexBuffer:
    case rhi::ResourceState::ConstantBuffer:
    case rhi::ResourceState::ShaderRead:
    case rhi::ResourceState::ShaderWrite:
    case rhi::ResourceState::IndirectArgument:
        return true;
    default:
        return false;
    }
}

bool isTextureState(rhi::ResourceState state) {
    switch (state) {
    case rhi::ResourceState::CopySource:
    case rhi::ResourceState::CopyDest:
    case rhi::ResourceState::ShaderRead:
    case rhi::ResourceState::ShaderWrite:
    case rhi::ResourceState::RenderTarget:
    case rhi::ResourceState::DepthWrite:
    case rhi::ResourceState::DepthRead:
    case rhi::ResourceState::Present:
        return true;
    default:
        return false;
    }
}

bool bufferUsageAllows(rhi::BufferUsage usage, rhi::ResourceState state) {
    switch (state) {
    case rhi::ResourceState::CopySource:
        return rhi::hasFlag(usage, rhi::BufferUsage::CopySource);
    case rhi::ResourceState::CopyDest:
        return rhi::hasFlag(usage, rhi::BufferUsage::CopyDest);
    case rhi::ResourceState::VertexBuffer:
        return rhi::hasFlag(usage, rhi::BufferUsage::Vertex);
    case rhi::ResourceState::IndexBuffer:
        return rhi::hasFlag(usage, rhi::BufferUsage::Index);
    case rhi::ResourceState::ConstantBuffer:
        return rhi::hasFlag(usage, rhi::BufferUsage::Uniform);
    case rhi::ResourceState::ShaderRead:
        return rhi::hasFlag(usage, rhi::BufferUsage::Storage) ||
               rhi::hasFlag(usage, rhi::BufferUsage::Uniform);
    case rhi::ResourceState::ShaderWrite:
        return rhi::hasFlag(usage, rhi::BufferUsage::Storage);
    case rhi::ResourceState::IndirectArgument:
        return rhi::hasFlag(usage, rhi::BufferUsage::Indirect);
    default:
        return false;
    }
}

bool textureUsageAllows(rhi::TextureUsage usage, rhi::ResourceState state) {
    switch (state) {
    case rhi::ResourceState::CopySource:
        return rhi::hasFlag(usage, rhi::TextureUsage::CopySource);
    case rhi::ResourceState::CopyDest:
        return rhi::hasFlag(usage, rhi::TextureUsage::CopyDest);
    case rhi::ResourceState::ShaderRead:
        return rhi::hasFlag(usage, rhi::TextureUsage::Sampled) ||
               rhi::hasFlag(usage, rhi::TextureUsage::Storage);
    case rhi::ResourceState::ShaderWrite:
        return rhi::hasFlag(usage, rhi::TextureUsage::Storage);
    case rhi::ResourceState::RenderTarget:
    case rhi::ResourceState::Present:
        return rhi::hasFlag(usage, rhi::TextureUsage::RenderTarget);
    case rhi::ResourceState::DepthWrite:
    case rhi::ResourceState::DepthRead:
        return rhi::hasFlag(usage, rhi::TextureUsage::DepthStencil);
    default:
        return false;
    }
}

}  // namespace spes::rhi_metal
