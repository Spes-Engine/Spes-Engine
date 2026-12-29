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

TEST_CASE("cullMeshletsReference applies frustum spheres and normal cones exactly") {
    Camera camera;
    camera.position = Vec3(0.0f, 0.0f, 5.0f);
    const FrustumPlanes frustum = FrustumCulling::extractPlanes(camera.viewProjectionMatrix(16.0f / 9.0f));

    AllocatorResource resource(defaultAllocator());
    std::pmr::vector<GpuMeshletCandidate> candidates(&resource);
    const auto addCandidate = [&](Vec4 sphere, Vec4 cone) {
        GpuMeshletCandidate c{};
        c.worldSphere = sphere;
        c.worldCone = cone;
        candidates.push_back(c);
    };
    const Vec4 disabledCone(0.0f, 0.0f, 1.0f, 2.0f);
    // 0: in view, cone disabled -> visible.
    addCandidate(Vec4(0.0f, 0.0f, 0.0f, 0.3f), disabledCone);
    // 1: behind camera -> frustum culled even with cone disabled.
    addCandidate(Vec4(0.0f, 0.0f, 12.0f, 0.3f), disabledCone);
    // 2: outside right frustum plane -> frustum culled.
    addCandidate(Vec4(100.0f, 0.0f, 0.0f, 0.3f), disabledCone);
    // 3: at (0, 0, 0), camera at +Z; cone axis (0,0,-1) points away from camera along view ray (0,0,-1):
    // dot(axis, normalize(center - camera)) = +1 > 0.5 -> cone culled.
    addCandidate(Vec4(0.0f, 0.0f, 0.0f, 0.3f), Vec4(0.0f, 0.0f, -1.0f, 0.5f));
    // 4: cone axis (0,0,1) points toward camera: dot = -1 <= 0.5 -> kept.
    addCandidate(Vec4(0.0f, 0.0f, 0.0f, 0.3f), Vec4(0.0f, 0.0f, 1.0f, 0.5f));
    // 5: exact boundary case: axis (0,0,-1), view ray (0,0,-1) -> dot = 1.0f == cone.w exactly.
    // Strict 'dot > w' keeps dot == w, so this candidate is visible.
    addCandidate(Vec4(0.0f, 0.0f, 0.0f, 0.3f), Vec4(0.0f, 0.0f, -1.0f, 1.0f));
    // 6: cone.w = 2.0 sentinel disables cone culling even when axis points straight away.
    addCandidate(Vec4(0.0f, 0.0f, 1.0f, 0.3f), Vec4(0.0f, 0.0f, -1.0f, 2.0f));
    // 7: candidate centered at the camera position (zero view vector) is never cone-culled.
    addCandidate(Vec4(0.0f, 0.0f, 5.0f, 0.3f), Vec4(0.0f, 0.0f, -1.0f, 0.1f));

    const std::pmr::vector<u32> visible =
        FrustumCulling::cullMeshletsReference(candidates, camera.position, frustum, resource);
    REQUIRE(visible.size() == 5u);
    CHECK(visible[0] == 0u);
    CHECK(visible[1] == 4u);
    CHECK(visible[2] == 5u);
    CHECK(visible[3] == 6u);
    CHECK(visible[4] == 7u);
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
