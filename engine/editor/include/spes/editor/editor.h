#pragma once

#include <string>
#include <vector>

#include "spes/core/log.h"
#include "spes/core/types.h"
#include "spes/math/mat.h"
#include "spes/math/vec.h"
#include "spes/platform/input.h"
#include "spes/scene/world.h"

struct ImDrawData;
struct ImGuiIO;

namespace spes::editor {

struct Ray {
    Vec3 origin;
    Vec3 direction;  // normalized
};

struct AABB {
    Vec3 min{0.0f, 0.0f, 0.0f};
    Vec3 max{0.0f, 0.0f, 0.0f};
};

struct SelectionHit {
    bool hit = false;
    f32 distance = 0.0f;
    scene::Entity entity;
};

// Constructs a world-space ray from normalized device coordinates (x, y in [-1, 1]) and the inverse
// view-projection matrix. Reverse-Z projection maps NDC z = 0 to the far plane, so the homogeneous
// w = 0 result is the forward view direction.
Ray rayFromScreen(f32 ndcX, f32 ndcY, const Mat4& invViewProj, Vec3 cameraPosition);

// Local-space AABB of the three built-in editor meshes (0 = cube, 1 = sphere, 2 = plane).
AABB meshLocalBounds(u32 meshId);

// Transforms a local AABB by a TRS transform (conservative for rotated boxes, exact for axis-aligned).
AABB transformAABB(const AABB& local, const Vec3& position, const Quat& rotation, const Vec3& scale);

// Slab test; returns true when the ray hits the box at a positive distance and writes that distance.
bool rayIntersectsAABB(const Ray& ray, const AABB& box, f32& outDistance);

// Returns the nearest entity whose transformed mesh AABB is hit by `ray`.
SelectionHit pickEntity(const Ray& ray, const scene::World& world);

// Feeds an SDL-independent platform event into Dear ImGui's IO.
void feedImguiEvent(ImGuiIO& io, const Event& event);

// Ring buffer of log lines shown by the editor's log panel.
class LogBuffer {
public:
    static constexpr usize kMaxLines = 256;

    void append(LogLevel level, const char* category, const char* message);

    const std::vector<std::string>& lines() const { return m_lines; }

private:
    std::vector<std::string> m_lines;
};

}  // namespace spes::editor
