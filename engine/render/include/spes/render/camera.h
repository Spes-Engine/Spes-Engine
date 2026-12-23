#pragma once

#include "spes/math/mat.h"
#include "spes/math/vec.h"

namespace spes::render {

// Right-handed, Y-up fly camera looking down -Z when yaw and pitch are zero. Yaw rotates around +Y
// (positive yaw turns right, toward +X); pitch is positive when looking up. Angles are in radians.
struct Camera {
    Vec3 position{0.0f, 0.0f, 3.0f};
    f32 yaw = 0.0f;
    f32 pitch = 0.0f;
    f32 verticalFov = 1.04719755f;  // 60 degrees
    f32 nearPlane = 0.1f;

    Vec3 forward() const;
    Vec3 right() const;
    Vec3 up() const;

    Mat4 viewMatrix() const;
    Mat4 projectionMatrix(f32 aspectRatio) const;
    Mat4 viewProjectionMatrix(f32 aspectRatio) const;
};

}  // namespace spes::render
