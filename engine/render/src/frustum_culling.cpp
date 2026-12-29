#include "spes/render/frustum_culling.h"

#include <cmath>

namespace spes::render {

FrustumPlanes FrustumCulling::extractPlanes(const Mat4& viewProj) {
    // Row i of a column-major matrix M is (M[0][i], M[1][i], M[2][i], M[3][i]).
    const Vec4 row0(viewProj.cols[0][0], viewProj.cols[1][0], viewProj.cols[2][0], viewProj.cols[3][0]);
    const Vec4 row1(viewProj.cols[0][1], viewProj.cols[1][1], viewProj.cols[2][1], viewProj.cols[3][1]);
    const Vec4 row2(viewProj.cols[0][2], viewProj.cols[1][2], viewProj.cols[2][2], viewProj.cols[3][2]);
    const Vec4 row3(viewProj.cols[0][3], viewProj.cols[1][3], viewProj.cols[2][3], viewProj.cols[3][3]);

    // Inside the Vulkan clip volume: -w <= x <= w, -w <= y <= w, 0 <= z <= w (reverse-Z).
    // perspectiveReverseZ is an infinite-far reverse-Z projection: row2 is (0, 0, 0, near), so
    // z >= 0 imposes no constraint on world-space geometry. The actual near clip is z <= w
    // (row3 - row2), and the far plane sits at infinity; slot 5 is a permissive sentinel.
    FrustumPlanes frustum;
    frustum.planes[0] = row3 + row0;                   // left
    frustum.planes[1] = row3 - row0;                   // right
    frustum.planes[2] = row3 + row1;                   // bottom
    frustum.planes[3] = row3 - row1;                   // top
    frustum.planes[4] = row3 - row2;                   // near (z <= w)
    frustum.planes[5] = Vec4(0.0f, 0.0f, 0.0f, 1.0f);  // infinite far: never rejects
    for (u32 i = 0; i < 5u; ++i) {
        Vec4& plane = frustum.planes[i];
        const f32 length = std::sqrt(plane.x * plane.x + plane.y * plane.y + plane.z * plane.z);
        if (length > 0.0f) {
            plane /= length;
        }
    }
    return frustum;
}

bool FrustumCulling::isSphereVisible(const FrustumPlanes& frustum, Vec3 center, f32 radius) {
    for (const Vec4& plane : frustum.planes) {
        if (plane.x * center.x + plane.y * center.y + plane.z * center.z + plane.w + radius < 0.0f) {
            return false;
        }
    }
    return true;
}

std::pmr::vector<u32> FrustumCulling::cullInstancesReference(std::span<const GpuInstance> instances,
                                                             const FrustumPlanes& frustum,
                                                             std::pmr::memory_resource& resource) {
    std::pmr::vector<u32> visible(&resource);
    visible.reserve(instances.size());
    for (u32 i = 0; i < instances.size(); ++i) {
        const Vec4& sphere = instances[i].boundingSphere;
        if (isSphereVisible(frustum, Vec3(sphere.x, sphere.y, sphere.z), sphere.w)) {
            visible.push_back(i);
        }
    }
    return visible;
}

}  // namespace spes::render
