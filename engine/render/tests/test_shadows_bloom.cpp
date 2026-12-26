#include <doctest.h>

#include <algorithm>
#include <bit>
#include <cmath>

#include "spes/render/bloom.h"
#include "spes/render/camera.h"
#include "spes/render/shadows.h"

using namespace spes;
using namespace spes::render;

namespace {

Vec4 mulPoint(const Mat4& m, Vec3 p) {
    return m * Vec4(p.x, p.y, p.z, 1.0f);
}

}  // namespace

TEST_CASE("cascade splits are monotonic and cover the requested range") {
    const f32 near = 0.1f;
    const f32 distance = 60.0f;
    for (f32 lambda : {0.0f, 0.5f, 0.8f, 1.0f}) {
        const std::array<f32, kShadowCascadeCount + 1> splits = shadowCascadeSplits(near, distance, lambda);
        CHECK(splits.front() == near);
        CHECK(splits.back() == distance);
        for (u32 i = 1; i <= kShadowCascadeCount; ++i) {
            CHECK(splits[i] > splits[i - 1]);
        }
        // lambda = 1 is fully logarithmic: first split is much closer than the uniform case.
        if (lambda == 1.0f) {
            CHECK(splits[1] < splits[2] * 0.25f);
        }
    }
}

TEST_CASE("orthographicReverseZ maps near to 1 and far to 0") {
    const Mat4 proj = orthographicReverseZ(-5.0f, 5.0f, -5.0f, 5.0f, 2.0f, 22.0f);
    const Vec4 nearPoint = proj * Vec4(0.0f, 0.0f, -2.0f, 1.0f);
    const Vec4 farPoint = proj * Vec4(0.0f, 0.0f, -22.0f, 1.0f);
    CHECK(nearPoint.w == 1.0f);
    CHECK(farPoint.w == 1.0f);
    CHECK(nearlyEqual(nearPoint.z, 1.0f));
    CHECK(nearlyEqual(farPoint.z, 0.0f));
    CHECK(nearPoint.z > farPoint.z);
}

TEST_CASE("shadow cascade matrices fit frustum slices into the reverse-Z unit cube") {
    Camera camera;
    camera.position = Vec3(0.0f, 1.0f, 5.0f);
    camera.yaw = 0.3f;
    camera.pitch = -0.15f;
    const Mat4 viewProj = camera.viewProjectionMatrix(16.0f / 9.0f);
    const Mat4 invViewProj = inverse(viewProj);
    const Vec3 lightDirection = normalize(Vec3(0.45f, 0.72f, 0.52f));
    const std::array<f32, kShadowCascadeCount + 1> splits =
        shadowCascadeSplits(camera.nearPlane, 60.0f, 0.8f);

    for (u32 i = 0; i < kShadowCascadeCount; ++i) {
        const CascadeMatrices cascade =
            computeShadowCascade(invViewProj, lightDirection, camera.nearPlane, splits[i], splits[i + 1],
                                 static_cast<f32>(ShadowSettings{}.mapSize), 20.0f, 2.0f);
        const std::array<Vec3, 8> corners =
            shadowFrustumCorners(invViewProj, camera.nearPlane, splits[i], splits[i + 1]);
        f32 minDepth = 1.0e10f;
        f32 maxDepth = -1.0e10f;
        for (Vec3 corner : corners) {
            const Vec4 clip = mulPoint(cascade.viewProj, corner);
            REQUIRE(clip.w > 0.0f);
            const Vec3 ndc = clip.xyz() / clip.w;
            CHECK(ndc.x >= -1.0f);
            CHECK(ndc.x <= 1.0f);
            CHECK(ndc.y >= -1.0f);
            CHECK(ndc.y <= 1.0f);
            CHECK(ndc.z >= 0.0f);
            CHECK(ndc.z <= 1.0f);
            minDepth = std::min(minDepth, ndc.z);
            maxDepth = std::max(maxDepth, ndc.z);
        }
        CHECK(maxDepth > minDepth);  // reverse-Z: near side has larger depth than far side
    }
}

TEST_CASE("fillShadowConstants writes split planes, matrices and flags") {
    Camera camera;
    const Mat4 viewProj = camera.viewProjectionMatrix(16.0f / 9.0f);
    FrameConstants frame{};
    frame.renderParams.w = 1234.0f;  // existing bit patterns should be cleared on disable
    fillShadowConstants(frame, inverse(viewProj), Vec3(0.0f, 1.0f, 0.0f), {}, camera.nearPlane, 3, 5, true,
                        true);
    CHECK(frame.cascadeCount == kShadowCascadeCount);
    CHECK(frame.shadowArrayIndex == 3);
    CHECK(frame.shadowSamplerIndex == 5);
    CHECK(frame.cascadePlanes[0].x == camera.nearPlane);
    CHECK(frame.cascadePlanes[0].w < frame.cascadePlanes[1].x);
    const u32 enabledFlags = std::bit_cast<u32>(frame.renderParams.w);
    CHECK((enabledFlags & kShadowFlagEnabled) != 0u);
    CHECK((enabledFlags & kShadowFlagDebugTint) != 0u);
    CHECK(frame.cascadeViewProjCols[0][0].x != 0.0f);

    fillShadowConstants(frame, inverse(viewProj), Vec3(0.0f, 1.0f, 0.0f), {}, camera.nearPlane, 3, 5, false,
                        false);
    CHECK(std::bit_cast<u32>(frame.renderParams.w) == 0u);
}

TEST_CASE("bloom soft-knee threshold is zero below threshold and monotonic above") {
    CHECK(bloomThresholdWeight(0.0f, 1.0f, 0.5f) == 0.0f);
    CHECK(bloomThresholdWeight(0.4f, 1.0f, 0.5f) == 0.0f);
    CHECK(bloomThresholdWeight(0.5f, 1.0f, 0.0f) == 0.0f);
    CHECK(bloomThresholdWeight(1.5f, 1.0f, 0.0f) == 1.0f);
    CHECK(bloomThresholdWeight(1.0f, 1.0f, 0.5f) > 0.0f);
    CHECK(bloomThresholdWeight(1.0f, 1.0f, 0.5f) < bloomThresholdWeight(2.0f, 1.0f, 0.5f));
    f32 previous = 0.0f;
    for (f32 luminance : {0.25f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 5.0f, 20.0f}) {
        const f32 weight = bloomThresholdWeight(luminance, 1.0f, 0.5f);
        CHECK(weight >= previous);
        CHECK(weight <= 1.0f);
        previous = weight;
    }
    CHECK(nearlyEqual(bloomThresholdWeight(100.0f, 1.0f, 0.5f), 1.0f, 1e-3f));
}
