#include "spes/editor/editor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

#include "imgui.h"

#include "spes/core/log.h"
#include "spes/editor/gizmo.h"
#include "spes/math/scalar.h"

namespace spes::editor {

Ray rayFromScreen(f32 ndcX, f32 ndcY, const Mat4& invViewProj, Vec3 cameraPosition) {
    const Vec4 direction = invViewProj * Vec4(ndcX, ndcY, 0.0f, 1.0f);
    const Vec3 dir = normalize(direction.xyz());
    return Ray{.origin = cameraPosition, .direction = dir};
}

AABB meshLocalBounds(u32 meshId) {
    if (meshId == 2u) {  // ground plane, half extent 8
        return AABB{.min = Vec3(-8.0f, -0.01f, -8.0f), .max = Vec3(8.0f, 0.01f, 8.0f)};
    }
    return AABB{.min = Vec3(-0.5f, -0.5f, -0.5f), .max = Vec3(0.5f, 0.5f, 0.5f)};
}

AABB transformAABB(const AABB& local, const Vec3& position, const Quat& rotation, const Vec3& scale) {
    Vec3 minimum(std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(),
                 std::numeric_limits<f32>::max());
    Vec3 maximum(-std::numeric_limits<f32>::max(), -std::numeric_limits<f32>::max(),
                 -std::numeric_limits<f32>::max());
    for (u32 corner = 0; corner < 8u; ++corner) {
        const Vec3 point((corner & 1u) != 0u ? local.max.x : local.min.x,
                         (corner & 2u) != 0u ? local.max.y : local.min.y,
                         (corner & 4u) != 0u ? local.max.z : local.min.z);
        const Vec3 scaled(point.x * scale.x, point.y * scale.y, point.z * scale.z);
        const Vec3 world = position + rotate(rotation, scaled);
        minimum =
            Vec3(std::min(minimum.x, world.x), std::min(minimum.y, world.y), std::min(minimum.z, world.z));
        maximum =
            Vec3(std::max(maximum.x, world.x), std::max(maximum.y, world.y), std::max(maximum.z, world.z));
    }
    return AABB{.min = minimum, .max = maximum};
}

bool rayIntersectsAABB(const Ray& ray, const AABB& box, f32& outDistance) {
    f32 tMin = 0.0f;
    f32 tMax = std::numeric_limits<f32>::max();
    const f32 origin[3] = {ray.origin.x, ray.origin.y, ray.origin.z};
    const f32 direction[3] = {ray.direction.x, ray.direction.y, ray.direction.z};
    const f32 minimum[3] = {box.min.x, box.min.y, box.min.z};
    const f32 maximum[3] = {box.max.x, box.max.y, box.max.z};
    for (u32 axis = 0; axis < 3u; ++axis) {
        if (std::abs(direction[axis]) < 1e-7f) {
            if (origin[axis] < minimum[axis] || origin[axis] > maximum[axis]) {
                return false;
            }
            continue;
        }
        const f32 inverse = 1.0f / direction[axis];
        f32 t1 = (minimum[axis] - origin[axis]) * inverse;
        f32 t2 = (maximum[axis] - origin[axis]) * inverse;
        if (t1 > t2) {
            std::swap(t1, t2);
        }
        tMin = std::max(tMin, t1);
        tMax = std::min(tMax, t2);
        if (tMin > tMax) {
            return false;
        }
    }
    outDistance = tMin;
    return true;
}

SelectionHit pickEntity(const Ray& ray, const scene::World& world) {
    SelectionHit best;
    best.distance = std::numeric_limits<f32>::max();
    world.forEach<scene::Transform, scene::MeshRenderer>(
        [&](scene::Entity entity, const scene::Transform& transform, const scene::MeshRenderer& renderer) {
            const AABB box = transformAABB(meshLocalBounds(renderer.meshId), transform.position,
                                           transform.rotation, transform.scale);
            f32 distance = 0.0f;
            if (rayIntersectsAABB(ray, box, distance) && distance < best.distance) {
                best.hit = true;
                best.distance = distance;
                best.entity = entity;
            }
        });
    return best;
}

void feedImguiEvent(ImGuiIO& io, const Event& event) {
    auto key = [](KeyCode code) -> ImGuiKey {
        switch (code) {
        case KeyCode::A:
            return ImGuiKey_A;
        case KeyCode::B:
            return ImGuiKey_B;
        case KeyCode::C:
            return ImGuiKey_C;
        case KeyCode::D:
            return ImGuiKey_D;
        case KeyCode::E:
            return ImGuiKey_E;
        case KeyCode::F:
            return ImGuiKey_F;
        case KeyCode::G:
            return ImGuiKey_G;
        case KeyCode::H:
            return ImGuiKey_H;
        case KeyCode::I:
            return ImGuiKey_I;
        case KeyCode::J:
            return ImGuiKey_J;
        case KeyCode::K:
            return ImGuiKey_K;
        case KeyCode::L:
            return ImGuiKey_L;
        case KeyCode::M:
            return ImGuiKey_M;
        case KeyCode::N:
            return ImGuiKey_N;
        case KeyCode::O:
            return ImGuiKey_O;
        case KeyCode::P:
            return ImGuiKey_P;
        case KeyCode::Q:
            return ImGuiKey_Q;
        case KeyCode::R:
            return ImGuiKey_R;
        case KeyCode::S:
            return ImGuiKey_S;
        case KeyCode::T:
            return ImGuiKey_T;
        case KeyCode::U:
            return ImGuiKey_U;
        case KeyCode::V:
            return ImGuiKey_V;
        case KeyCode::W:
            return ImGuiKey_W;
        case KeyCode::X:
            return ImGuiKey_X;
        case KeyCode::Y:
            return ImGuiKey_Y;
        case KeyCode::Z:
            return ImGuiKey_Z;
        case KeyCode::Zero:
            return ImGuiKey_0;
        case KeyCode::One:
            return ImGuiKey_1;
        case KeyCode::Two:
            return ImGuiKey_2;
        case KeyCode::Three:
            return ImGuiKey_3;
        case KeyCode::Four:
            return ImGuiKey_4;
        case KeyCode::Five:
            return ImGuiKey_5;
        case KeyCode::Six:
            return ImGuiKey_6;
        case KeyCode::Seven:
            return ImGuiKey_7;
        case KeyCode::Eight:
            return ImGuiKey_8;
        case KeyCode::Nine:
            return ImGuiKey_9;
        case KeyCode::Enter:
            return ImGuiKey_Enter;
        case KeyCode::Space:
            return ImGuiKey_Space;
        case KeyCode::Tab:
            return ImGuiKey_Tab;
        case KeyCode::Backspace:
            return ImGuiKey_Backspace;
        case KeyCode::Delete:
            return ImGuiKey_Delete;
        case KeyCode::Left:
            return ImGuiKey_LeftArrow;
        case KeyCode::Right:
            return ImGuiKey_RightArrow;
        case KeyCode::Up:
            return ImGuiKey_UpArrow;
        case KeyCode::Down:
            return ImGuiKey_DownArrow;
        case KeyCode::LeftShift:
            return ImGuiKey_LeftShift;
        case KeyCode::RightShift:
            return ImGuiKey_RightShift;
        case KeyCode::LeftControl:
            return ImGuiKey_LeftCtrl;
        case KeyCode::RightControl:
            return ImGuiKey_RightCtrl;
        case KeyCode::LeftAlt:
            return ImGuiKey_LeftAlt;
        case KeyCode::RightAlt:
            return ImGuiKey_RightAlt;
        case KeyCode::Escape:
            return ImGuiKey_Escape;
        default:
            return ImGuiKey_None;
        }
    };

    switch (event.type) {
    case EventType::KeyDown: {
        const ImGuiKey imguiKey = key(event.key);
        if (imguiKey != ImGuiKey_None) {
            io.AddKeyEvent(imguiKey, true);
        }
        io.AddKeyEvent(ImGuiKey_LeftShift, hasModifier(event.modifiers, KeyModifiers::Shift));
        io.AddKeyEvent(ImGuiKey_LeftCtrl, hasModifier(event.modifiers, KeyModifiers::Control));
        break;
    }
    case EventType::KeyUp: {
        const ImGuiKey imguiKey = key(event.key);
        if (imguiKey != ImGuiKey_None) {
            io.AddKeyEvent(imguiKey, false);
        }
        io.AddKeyEvent(ImGuiKey_LeftShift, hasModifier(event.modifiers, KeyModifiers::Shift));
        io.AddKeyEvent(ImGuiKey_LeftCtrl, hasModifier(event.modifiers, KeyModifiers::Control));
        break;
    }
    case EventType::MouseButtonDown:
    case EventType::MouseButtonUp: {
        const bool down = event.type == EventType::MouseButtonDown;
        io.AddMousePosEvent(static_cast<f32>(event.mouseX), static_cast<f32>(event.mouseY));
        switch (event.mouseButton) {
        case MouseButton::Left:
            io.AddMouseButtonEvent(0, down);
            break;
        case MouseButton::Right:
            io.AddMouseButtonEvent(1, down);
            break;
        case MouseButton::Middle:
            io.AddMouseButtonEvent(2, down);
            break;
        default:
            break;
        }
        break;
    }
    case EventType::MouseMoved:
        io.AddMousePosEvent(static_cast<f32>(event.mouseX), static_cast<f32>(event.mouseY));
        break;
    case EventType::MouseWheelScrolled:
        io.AddMouseWheelEvent(event.wheelX, -event.wheelY);
        break;
    default:
        break;
    }
}

void LogBuffer::append(LogLevel level, const char* category, const char* message) {
    char line[768];
    std::snprintf(line, sizeof(line), "[%s] %s: %s", logLevelName(level), category != nullptr ? category : "",
                  message != nullptr ? message : "");
    m_lines.emplace_back(line);
    if (m_lines.size() > kMaxLines) {
        m_lines.erase(m_lines.begin());
    }
}

}  // namespace spes::editor
