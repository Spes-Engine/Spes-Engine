#pragma once

#include <algorithm>
#include <cmath>

#include "spes/platform/input.h"
#include "spes/render/camera.h"

namespace spes::sample {

// Shared fly-camera controller used by samples/cube and samples/model.
// Controls: right mouse drag to look, WASD to move, Shift to sprint, Space/Ctrl for vertical movement.
inline void updateFlyCamera(render::Camera& camera, const InputState& input, f32 dt) {
    if (input.isMouseButtonDown(MouseButton::Right)) {
        camera.yaw += static_cast<f32>(input.mouseDeltaX()) * 0.005f;
        camera.pitch = std::clamp(camera.pitch - static_cast<f32>(input.mouseDeltaY()) * 0.005f, -1.5f, 1.5f);
    }
    const f32 speed =
        (input.isKeyDown(KeyCode::LeftShift) || input.isKeyDown(KeyCode::RightShift)) ? 8.0f : 3.0f;
    const Vec3 forward = camera.forward();
    const Vec3 flatForward = normalize(Vec3(forward.x, 0.0f, forward.z));
    const Vec3 right = camera.right();
    Vec3 move;
    if (input.isKeyDown(KeyCode::W)) {
        move += flatForward;
    }
    if (input.isKeyDown(KeyCode::S)) {
        move -= flatForward;
    }
    if (input.isKeyDown(KeyCode::D)) {
        move += right;
    }
    if (input.isKeyDown(KeyCode::A)) {
        move -= right;
    }
    if (input.isKeyDown(KeyCode::Space)) {
        move.y += 1.0f;
    }
    if (input.isKeyDown(KeyCode::LeftControl)) {
        move.y -= 1.0f;
    }
    if (length(move) > 0.0f) {
        camera.position += normalize(move) * (speed * dt);
    }
}

// Deterministic orbit camera used by the sample smoke tests (--frames=N).
inline render::Camera orbitCamera(f32 time, f32 radius = 3.5f, f32 height = 1.6f) {
    render::Camera camera;
    camera.position = Vec3(radius * std::sin(time), height, radius * std::cos(time));
    const Vec3 toOrigin = normalize(-camera.position);
    camera.yaw = std::atan2(toOrigin.x, -toOrigin.z);
    camera.pitch = std::asin(toOrigin.y);
    return camera;
}

// Right-handed rotation about +Y (column-major storage).
inline Mat4 rotateY(f32 angle) {
    const f32 c = std::cos(angle);
    const f32 s = std::sin(angle);
    return Mat4(Vec4(c, 0.0f, -s, 0.0f), Vec4(0.0f, 1.0f, 0.0f, 0.0f), Vec4(s, 0.0f, c, 0.0f),
                Vec4(0.0f, 0.0f, 0.0f, 1.0f));
}

}  // namespace spes::sample
