#pragma once

#include <span>

#include "spes/core/memory_resource.h"
#include "spes/math/mat.h"
#include "spes/math/vec.h"
#include "spes/render/gpu_instances.h"
#include "spes/rhi/types.h"

namespace spes::render {

inline constexpr u32 kCullWorkgroupSize = 64;
inline constexpr u32 kMeshletCullWorkgroupSize = 64;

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

// Push constants for cull_meshlets.slang (std430, 128 bytes). Buffer indices refer to set 0
// bindings 3 (candidates), 7 (compacted 20-byte indirect commands), 8 (u32 visible count) and
// 9 (compacted u32 visible candidate indices). candidateCount sits in the 4th float of the
// cameraPosition slot (float3 + uint in std430) so everything fits inside 128 bytes.
struct MeshletCullPushConstants {
    u32 candidateBufferIndex = rhi::kInvalidBindlessIndex;
    u32 commandBufferIndex = rhi::kInvalidBindlessIndex;
    u32 countBufferIndex = rhi::kInvalidBindlessIndex;
    u32 visibleBufferIndex = rhi::kInvalidBindlessIndex;
    Vec3 cameraPosition{};    // offset 16, world camera position
    u32 candidateCount = 0;   // offset 28, exact candidate count (not buffer capacity)
    FrustumPlanes frustum{};  // offset 32
};
static_assert(sizeof(MeshletCullPushConstants) == 128, "unexpected MeshletCullPushConstants size");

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

    // CPU reference for cull_meshlets.slang: world-space frustum sphere test plus normal-cone
    // backface test (cull iff cone.w <= 1.0 and dot(normalize(worldCone.xyz),
    // normalize(worldCenter - cameraPosition)) > cone.w). Returns the ascending candidate indices
    // that remain visible.
    static std::pmr::vector<u32> cullMeshletsReference(std::span<const GpuMeshletCandidate> candidates,
                                                       Vec3 cameraPosition, const FrustumPlanes& frustum,
                                                       std::pmr::memory_resource& resource);
};

}  // namespace spes::render
