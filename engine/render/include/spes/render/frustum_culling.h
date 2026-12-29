#pragma once

#include <span>

#include "spes/core/memory_resource.h"
#include "spes/math/mat.h"
#include "spes/math/vec.h"
#include "spes/render/gpu_instances.h"
#include "spes/rhi/types.h"

namespace spes::render {

inline constexpr u32 kCullWorkgroupSize = 64;

// Six clip-space planes, each stored as (normal.xyz, distance) with the normal pointing inward.
// A point is inside when dot(normal, point) + distance >= 0 for every plane; a sphere is kept when
// dot(normal, center) + distance + radius >= 0 (conservative on the boundary).
struct FrustumPlanes {
    Vec4 planes[6]{};
};

// Push constants for cull.slang (std430, 128 bytes). Bindless indices refer to set 0 bindings 6, 9,
// 7 and 8 respectively (see docs/rhi.md).
struct CullPushConstants {
    u32 instanceCount = 0;
    u32 instanceBufferIndex = rhi::kInvalidBindlessIndex;
    u32 meshBufferIndex = rhi::kInvalidBindlessIndex;
    u32 commandBufferIndex = rhi::kInvalidBindlessIndex;
    u32 countBufferIndex = rhi::kInvalidBindlessIndex;
    u32 pad0 = 0;
    FrustumPlanes frustum{};
};
static_assert(sizeof(CullPushConstants) == 128, "unexpected CullPushConstants size");

// Extracts the frustum planes from a column-major view-projection matrix using the Gribb/Hartmann
// method. For the infinite-far reverse-Z projection (perspectiveReverseZ), clip row 2 is degenerate
// so the geometry near plane comes from row 3 - row 2 (z <= w) and the far slot is a permissive
// sentinel; the four side planes are normalized.
struct FrustumCulling {
    static FrustumPlanes extractPlanes(const Mat4& viewProj);
    static bool isSphereVisible(const FrustumPlanes& frustum, Vec3 center, f32 radius);
    static std::pmr::vector<u32> cullInstancesReference(std::span<const GpuInstance> instances,
                                                        const FrustumPlanes& frustum,
                                                        std::pmr::memory_resource& resource);
};

}  // namespace spes::render
