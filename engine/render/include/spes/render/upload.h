#pragma once

#include <span>

#include "spes/core/result.h"
#include "spes/core/types.h"
#include "spes/rhi/device.h"
#include "spes/rhi/types.h"

namespace spes::render {

// Load-time upload helpers. They create a persistently mapped Upload (staging) buffer, copy CPU data into
// it, record a one-shot command list that copies/blits to GpuOnly resources, and call Device::submit(),
// which blocks until the GPU is done. These helpers are intended for loading screens/tools/tests only,
// never inside the per-frame loop; async/queued uploads are Phase C+.
//
// The destination buffer gets `usage | BufferUsage::CopyDest` and is left in the state matching its
// primary usage (VertexBuffer, IndexBuffer, ConstantBuffer, or CopyDest). The destination texture gets
// `usage | TextureUsage::CopyDest` and is left in `ResourceState::ShaderRead`. When `generateMips` is
// true, the texture must have mipLevels > 1; mip 0 is uploaded and the full chain is generated with
// CommandList::generateMips().

Result<rhi::BufferHandle> uploadBuffer(rhi::Device& device, const void* data, usize sizeBytes,
                                       rhi::BufferUsage usage, const char* debugName = nullptr);

Result<rhi::TextureHandle> uploadTexture(rhi::Device& device, const void* data, usize sizeBytes,
                                         const rhi::TextureDesc& desc, bool generateMips = false);

// Uploads a full chain of CPU-precomputed mip levels (mips[0] is the largest). `mips.size()` must equal
// `desc.mipLevels`; no GPU mip generation is performed. The texture is left in ShaderRead.
Result<rhi::TextureHandle> uploadTextureMips(rhi::Device& device, std::span<const std::span<const u8>> mips,
                                             const rhi::TextureDesc& desc);

}  // namespace spes::render
