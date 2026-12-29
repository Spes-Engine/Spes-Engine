#include <doctest.h>

#include <cmath>
#include <cstddef>

#include "spes/core/memory_resource.h"
#include "spes/render/camera.h"
#include "spes/render/frustum_culling.h"
#include "spes/rhi/types.h"

using namespace spes;
using namespace spes::render;

namespace {

bool allPlanesNormalized(const FrustumPlanes& frustum) {
    for (u32 i = 0; i < 5u; ++i) {
        const Vec4& plane = frustum.planes[i];
        if (std::abs(std::sqrt(plane.x * plane.x + plane.y * plane.y + plane.z * plane.z) - 1.0f) > 1e-5f) {
            return false;
        }
    }
    // Infinite-far reverse-Z projection: the last slot is a permissive sentinel.
    return frustum.planes[5].x == 0.0f && frustum.planes[5].y == 0.0f && frustum.planes[5].z == 0.0f &&
           frustum.planes[5].w >= 0.0f;
}

}  // namespace

TEST_CASE("frustum planes are normalized and reverse-Z aware") {
    Camera camera;
    camera.position = Vec3(0.0f, 0.0f, 5.0f);
    const Mat4 viewProj = camera.viewProjectionMatrix(16.0f / 9.0f);
    const FrustumPlanes frustum = FrustumCulling::extractPlanes(viewProj);
    CHECK(allPlanesNormalized(frustum));

    // Finite points on the frustum boundary at several depths must satisfy all plane inequalities.
    // The infinite-far reverse-Z projection maps depth d to z_ndc = nearPlane / d, so clip.z is
    // always camera.nearPlane and clip.w is the depth d.
    for (f32 d : {camera.nearPlane, 2.0f, 20.0f, 200.0f}) {
        for (f32 x : {-1.0f, 1.0f}) {
            for (f32 y : {-1.0f, 1.0f}) {
                const Vec4 clip = inverse(viewProj) * Vec4(x * d, y * d, camera.nearPlane, d);
                const Vec3 world(clip.x / clip.w, clip.y / clip.w, clip.z / clip.w);
                // Reconstructing a point on the exact plane via inverse() leaves f32 rounding error of a few
                // ulps (~1e-5 at far depths), so use a tiny nonzero radius rather than an exact point sphere.
                CHECK(FrustumCulling::isSphereVisible(frustum, world, 0.01f));
            }
        }
    }

    // A point 10 units behind the camera (or well outside to the right) is rejected.
    CHECK_FALSE(FrustumCulling::isSphereVisible(frustum, Vec3(0.0f, 0.0f, 15.0f), 0.0f));
    CHECK_FALSE(FrustumCulling::isSphereVisible(frustum, Vec3(50.0f, 0.0f, 0.0f), 0.0f));
}

TEST_CASE("sphere culling is conservative on frustum boundaries") {
    Camera camera;
    camera.position = Vec3(0.0f, 0.0f, 5.0f);
    const FrustumPlanes frustum = FrustumCulling::extractPlanes(camera.viewProjectionMatrix(1.0f));

    // A sphere fully outside the near plane: center behind the camera, radius smaller than distance.
    CHECK_FALSE(FrustumCulling::isSphereVisible(frustum, Vec3(0.0f, 0.0f, 5.2f), 0.1f));
    // A sphere straddling the near plane is kept.
    CHECK(FrustumCulling::isSphereVisible(frustum, Vec3(0.0f, 0.0f, 5.2f), 0.3f));
    // A sphere tangent to a plane (distance + radius == 0) is kept by the conservative test.
    const Vec4& top = frustum.planes[3];
    const Vec3 tangent = Vec3(0.0f, 0.0f, 0.0f) - Vec3(top.x, top.y, top.z) * (top.w + 0.5f);
    CHECK(std::abs(dot(Vec3(top.x, top.y, top.z), tangent) + top.w + 0.5f) < 1e-4f);
    CHECK(FrustumCulling::isSphereVisible(frustum, tangent, 0.5001f));
}

TEST_CASE("cullInstancesReference returns the expected visible indices") {
    Camera camera;
    camera.position = Vec3(0.0f, 0.0f, 5.0f);
    const FrustumPlanes frustum = FrustumCulling::extractPlanes(camera.viewProjectionMatrix(16.0f / 9.0f));

    AllocatorResource resource(defaultAllocator());
    std::pmr::vector<GpuInstance> instances(&resource);
    GpuInstance visibleCenter{};
    visibleCenter.boundingSphere = Vec4(0.0f, 0.0f, 0.0f, 0.5f);
    instances.push_back(visibleCenter);  // 0: visible

    GpuInstance behind{};
    behind.boundingSphere = Vec4(0.0f, 0.0f, 10.0f, 0.5f);
    instances.push_back(behind);  // 1: behind the camera

    GpuInstance straddling{};
    straddling.boundingSphere = Vec4(0.0f, 0.0f, 5.1f, 0.3f);
    instances.push_back(straddling);  // 2: crosses the near plane

    GpuInstance farRight{};
    farRight.boundingSphere = Vec4(100.0f, 0.0f, 0.0f, 0.1f);
    instances.push_back(farRight);  // 3: outside the right plane

    const std::pmr::vector<u32> visible =
        FrustumCulling::cullInstancesReference(instances, frustum, resource);
    REQUIRE(visible.size() == 2u);
    CHECK(visible[0] == 0u);
    CHECK(visible[1] == 2u);
}

TEST_CASE("DrawIndexedIndirectCommand has the Vulkan indirect draw layout") {
    static_assert(sizeof(rhi::DrawIndexedIndirectCommand) == 20);
    static_assert(alignof(rhi::DrawIndexedIndirectCommand) == 4);
    static_assert(offsetof(rhi::DrawIndexedIndirectCommand, indexCount) == 0);
    static_assert(offsetof(rhi::DrawIndexedIndirectCommand, instanceCount) == 4);
    static_assert(offsetof(rhi::DrawIndexedIndirectCommand, firstIndex) == 8);
    static_assert(offsetof(rhi::DrawIndexedIndirectCommand, vertexOffset) == 12);
    static_assert(offsetof(rhi::DrawIndexedIndirectCommand, firstInstance) == 16);
    CHECK(sizeof(rhi::DrawIndexedIndirectCommand) == 20u);
}
