#include "spes/render/camera.h"

#include "spes/math/scalar.h"

namespace spes::render {

Vec3 Camera::forward() const {
    const f32 cp = std::cos(pitch);
    return Vec3(std::sin(yaw) * cp, std::sin(pitch), -std::cos(yaw) * cp);
}

Vec3 Camera::right() const {
    return Vec3(std::cos(yaw), 0.0f, std::sin(yaw));
}

Vec3 Camera::up() const {
    return cross(right(), forward());
}

Mat4 Camera::viewMatrix() const {
    return lookAt(position, position + forward(), Vec3(0.0f, 1.0f, 0.0f));
}

Mat4 Camera::projectionMatrix(f32 aspectRatio) const {
    return perspectiveReverseZ(verticalFov, aspectRatio, nearPlane);
}

Mat4 Camera::viewProjectionMatrix(f32 aspectRatio) const {
    return projectionMatrix(aspectRatio) * viewMatrix();
}

}  // namespace spes::render
