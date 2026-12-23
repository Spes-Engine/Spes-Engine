#include <doctest.h>

#include <cmath>

#include "spes/render/camera.h"

using namespace spes;
using namespace spes::render;

namespace {

Vec4 clip(const Mat4& matrix, Vec3 point) {
    return matrix * Vec4(point, 1.0f);
}

Vec3 ndc(const Mat4& matrix, Vec3 point) {
    const Vec4 c = clip(matrix, point);
    return Vec3(c.x / c.w, c.y / c.w, c.z / c.w);
}

}  // namespace

TEST_CASE("camera projection uses reverse-Z and right-handed view space") {
    Camera camera;
    camera.position = Vec3(0.0f, 0.0f, 3.0f);
    camera.yaw = 0.0f;
    camera.pitch = 0.0f;
    camera.verticalFov = 1.04719755f;  // 60 degrees
    camera.nearPlane = 0.1f;

    CHECK(camera.forward() == Vec3(0.0f, 0.0f, -1.0f));
    CHECK(camera.right() == Vec3(1.0f, 0.0f, 0.0f));
    CHECK(camera.up() == Vec3(0.0f, 1.0f, 0.0f));

    const Mat4 viewProj = camera.viewProjectionMatrix(2.0f);

    // The origin is 3 units in front of the camera, so it lands at the center with depth near/3.
    const Vec3 center = ndc(viewProj, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(std::abs(center.x) < 1e-5f);
    CHECK(std::abs(center.y) < 1e-5f);
    CHECK(std::abs(center.z - 0.1f / 3.0f) < 1e-5f);

    // Near plane maps to depth 1; a far point approaches 0.
    const Vec3 nearPoint = ndc(viewProj, Vec3(0.0f, 0.0f, 3.0f - camera.nearPlane));
    CHECK(std::abs(nearPoint.z - 1.0f) < 1e-4f);
    const Vec3 farPoint = ndc(viewProj, Vec3(0.0f, 0.0f, -97.0f));  // 100 units away
    CHECK(farPoint.z > 0.0f);
    CHECK(farPoint.z < 0.002f);

    // An offset +X point projects to +X in NDC; +Y projects to -Y because perspectiveReverseZ flips Y
    // for Vulkan's clip space (where +Y is down).
    const Vec3 rightPoint = ndc(viewProj, Vec3(1.0f, 0.0f, 0.0f));
    CHECK(rightPoint.x > 0.0f);
    const Vec3 upPoint = ndc(viewProj, Vec3(0.0f, 1.0f, 0.0f));
    CHECK(upPoint.y < 0.0f);

    camera.yaw = 1.57079633f;  // +90 degrees: looking toward +X
    CHECK(dot(camera.forward(), Vec3(1.0f, 0.0f, 0.0f)) > 0.999f);
    CHECK(dot(camera.right(), Vec3(0.0f, 0.0f, 1.0f)) > 0.999f);
}
