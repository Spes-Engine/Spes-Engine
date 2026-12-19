#include "spes/rhi/types.h"

namespace spes::rhi {

usize formatBlockSize(Format format) {
    switch (format) {
    case Format::Undefined:
        return 0;
    case Format::R8_UNorm:
        return 1;
    case Format::R16_Sfloat:
    case Format::D16_UNorm:
        return 2;
    case Format::R8G8B8A8_UNorm:
    case Format::R8G8B8A8_Srgb:
    case Format::B8G8R8A8_UNorm:
    case Format::B8G8R8A8_Srgb:
    case Format::R32_Sfloat:
    case Format::R32G32_Sfloat:
    case Format::D24_UNorm_S8_UInt:
    case Format::D32_Sfloat:
        return 4;
    case Format::R16G16B16A16_Sfloat:
        return 8;
    case Format::R32G32B32A32_Sfloat:
        return 16;
    case Format::Count:
        break;
    }
    return 0;
}

bool formatIsDepthStencil(Format format) {
    switch (format) {
    case Format::D16_UNorm:
    case Format::D24_UNorm_S8_UInt:
    case Format::D32_Sfloat:
        return true;
    case Format::Undefined:
    case Format::R8G8B8A8_UNorm:
    case Format::R8G8B8A8_Srgb:
    case Format::B8G8R8A8_UNorm:
    case Format::B8G8R8A8_Srgb:
    case Format::R16G16B16A16_Sfloat:
    case Format::R32G32B32A32_Sfloat:
    case Format::R8_UNorm:
    case Format::R16_Sfloat:
    case Format::R32_Sfloat:
    case Format::R32G32_Sfloat:
    case Format::Count:
        return false;
    }
    return false;
}

}  // namespace spes::rhi
