#include "spes/rhi/types.h"

namespace spes::rhi {

u32 fullMipLevels(u32 width, u32 height) {
    if (width == 0 || height == 0) {
        return 0;
    }
    u32 levels = 1;
    u32 size = width > height ? width : height;
    while (size > 1) {
        size >>= 1;
        ++levels;
    }
    return levels;
}

usize formatSizeBytes(Format format) {
    switch (format) {
    case Format::R8Unorm:
        return 1;
    case Format::RG8Unorm:
    case Format::R16Float:
        return 2;
    case Format::RGBA8Unorm:
    case Format::RGBA8Srgb:
    case Format::BGRA8Unorm:
    case Format::BGRA8Srgb:
    case Format::RG16Float:
    case Format::R32Float:
    case Format::D32Float:
    case Format::R32Uint:
        return 4;
    case Format::RGBA16Float:
    case Format::RG32Float:
        return 8;
    case Format::RGB32Float:
        return 12;
    case Format::RGBA32Float:
        return 16;
    case Format::Undefined:
        return 0;
    }
    return 0;
}

bool isDepthFormat(Format format) {
    return format == Format::D32Float;
}

bool isSrgbFormat(Format format) {
    return format == Format::RGBA8Srgb || format == Format::BGRA8Srgb;
}

const char* formatName(Format format) {
    switch (format) {
    case Format::Undefined:
        return "Undefined";
    case Format::R8Unorm:
        return "R8Unorm";
    case Format::RG8Unorm:
        return "RG8Unorm";
    case Format::RGBA8Unorm:
        return "RGBA8Unorm";
    case Format::RGBA8Srgb:
        return "RGBA8Srgb";
    case Format::BGRA8Unorm:
        return "BGRA8Unorm";
    case Format::BGRA8Srgb:
        return "BGRA8Srgb";
    case Format::R16Float:
        return "R16Float";
    case Format::RG16Float:
        return "RG16Float";
    case Format::RGBA16Float:
        return "RGBA16Float";
    case Format::R32Float:
        return "R32Float";
    case Format::RG32Float:
        return "RG32Float";
    case Format::RGB32Float:
        return "RGB32Float";
    case Format::RGBA32Float:
        return "RGBA32Float";
    case Format::R32Uint:
        return "R32Uint";
    case Format::D32Float:
        return "D32Float";
    }
    return "Unknown";
}

const char* resourceStateName(ResourceState state) {
    switch (state) {
    case ResourceState::Undefined:
        return "Undefined";
    case ResourceState::CopySource:
        return "CopySource";
    case ResourceState::CopyDest:
        return "CopyDest";
    case ResourceState::VertexBuffer:
        return "VertexBuffer";
    case ResourceState::IndexBuffer:
        return "IndexBuffer";
    case ResourceState::ConstantBuffer:
        return "ConstantBuffer";
    case ResourceState::ShaderRead:
        return "ShaderRead";
    case ResourceState::ShaderWrite:
        return "ShaderWrite";
    case ResourceState::IndirectArgument:
        return "IndirectArgument";
    case ResourceState::RenderTarget:
        return "RenderTarget";
    case ResourceState::DepthWrite:
        return "DepthWrite";
    case ResourceState::DepthRead:
        return "DepthRead";
    case ResourceState::Present:
        return "Present";
    }
    return "Unknown";
}

}  // namespace spes::rhi
