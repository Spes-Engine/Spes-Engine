#pragma once

#include "spes/math/mat.h"
#include "spes/math/vec.h"
#include "spes/scene/components.h"

namespace spes::editor {

// 15 degrees, used when Shift is held while dragging the rotate gizmo.
inline constexpr f32 kRotationSnapRadians = 0.2617993878f;
inline constexpr f32 kTranslationSnap = 0.25f;

enum class GizmoMode : u8 { Translate, Rotate };
enum class GizmoAxis : u8 { None, X, Y, Z };

// Snaps an angle to the nearest multiple of 15 degrees when `snap` is true.
f32 snapAngle(f32 radians, bool snap);
// Snaps a translation magnitude to 0.25 units when `snap` is true.
f32 snapTranslation(f32 distance, bool snap);

struct GizmoHandle {
    GizmoAxis axis = GizmoAxis::None;
    f32 screenX = 0.0f;  // handle endpoint in window coordinates
    f32 screenY = 0.0f;
};

// Projects the three axis endpoint handles for the selected transform into window coordinates.
// `originX/Y` and `sizeX/Y` are the viewport's rectangle in window coordinates.
void projectGizmoHandles(const scene::Transform& transform, const Mat4& viewProj, f32 originX, f32 originY,
                         f32 sizeX, f32 sizeY, GizmoHandle outHandles[3]);

// Picks the closest gizmo handle within `radiusPx` of the pointer.
GizmoAxis pickGizmoAxis(const GizmoHandle handles[3], f32 pointerX, f32 pointerY, f32 radiusPx);

// Applies a screen-space drag along `axis` to `transform`. For rotation, `snap` (Shift) snaps to
// 15-degree increments; for translation it snaps to 0.25-unit increments.
void applyGizmoDrag(scene::Transform& transform, GizmoMode mode, GizmoAxis axis, f32 deltaPixels, bool snap);

}  // namespace spes::editor
