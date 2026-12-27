#include "spes/editor/gizmo.h"

#include <algorithm>
#include <cmath>

namespace spes::editor {

namespace {

Vec3 axisVector(GizmoAxis axis) {
    switch (axis) {
    case GizmoAxis::X:
        return Vec3(1.0f, 0.0f, 0.0f);
    case GizmoAxis::Y:
        return Vec3(0.0f, 1.0f, 0.0f);
    case GizmoAxis::Z:
        return Vec3(0.0f, 0.0f, 1.0f);
    case GizmoAxis::None:
        break;
    }
    return Vec3(0.0f, 0.0f, 0.0f);
}

Vec2 projectPoint(Vec3 world, const Mat4& viewProj, f32 originX, f32 originY, f32 sizeX, f32 sizeY) {
    const Vec4 clip = viewProj * Vec4(world.x, world.y, world.z, 1.0f);
    if (clip.w <= 1e-5f) {
        return Vec2(originX, originY);
    }
    const f32 ndcX = clip.x / clip.w;
    const f32 ndcY = clip.y / clip.w;
    return Vec2(originX + (ndcX * 0.5f + 0.5f) * sizeX, originY + (ndcY * 0.5f + 0.5f) * sizeY);
}

}  // namespace

f32 snapAngle(f32 radians, bool snap) {
    if (!snap) {
        return radians;
    }
    return std::round(radians / kRotationSnapRadians) * kRotationSnapRadians;
}

f32 snapTranslation(f32 distance, bool snap) {
    if (!snap) {
        return distance;
    }
    return std::round(distance / kTranslationSnap) * kTranslationSnap;
}

void projectGizmoHandles(const scene::Transform& transform, const Mat4& viewProj, f32 originX, f32 originY,
                         f32 sizeX, f32 sizeY, GizmoHandle outHandles[3]) {
    const Vec3 axes[3] = {Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f)};
    const GizmoAxis kinds[3] = {GizmoAxis::X, GizmoAxis::Y, GizmoAxis::Z};
    for (u32 i = 0; i < 3u; ++i) {
        const Vec2 point =
            projectPoint(transform.position + axes[i], viewProj, originX, originY, sizeX, sizeY);
        outHandles[i] = GizmoHandle{.axis = kinds[i], .screenX = point.x, .screenY = point.y};
    }
}

GizmoAxis pickGizmoAxis(const GizmoHandle handles[3], f32 pointerX, f32 pointerY, f32 radiusPx) {
    GizmoAxis best = GizmoAxis::None;
    f32 bestDist = radiusPx;
    for (u32 i = 0; i < 3u; ++i) {
        const f32 dx = handles[i].screenX - pointerX;
        const f32 dy = handles[i].screenY - pointerY;
        const f32 dist = std::sqrt(dx * dx + dy * dy);
        if (dist < bestDist) {
            bestDist = dist;
            best = handles[i].axis;
        }
    }
    return best;
}

void applyGizmoDrag(scene::Transform& transform, GizmoMode mode, GizmoAxis axis, f32 deltaPixels, bool snap) {
    const Vec3 direction = axisVector(axis);
    if (direction == Vec3(0.0f, 0.0f, 0.0f)) {
        return;
    }
    if (mode == GizmoMode::Translate) {
        const f32 amount = snapTranslation(deltaPixels * 0.01f, snap);
        transform.position += direction * amount;
    } else {
        const f32 angle = snapAngle(deltaPixels * 0.01f, snap);
        transform.rotation = normalize(quatFromAxisAngle(direction, angle) * transform.rotation);
    }
}

}  // namespace spes::editor
