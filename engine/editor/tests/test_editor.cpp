#include <doctest.h>

#include "spes/editor/editor.h"
#include "spes/editor/gizmo.h"
#include "spes/scene/world.h"

using namespace spes;
using namespace spes::editor;
using namespace spes::scene;

TEST_CASE("ray versus AABB hit, parallel miss and nearest of two boxes") {
    const Ray throughBox{.origin = Vec3(0.0f, 0.0f, 5.0f), .direction = normalize(Vec3(0.0f, 0.0f, -1.0f))};
    const AABB box{.min = Vec3(-1.0f, -1.0f, -1.0f), .max = Vec3(1.0f, 1.0f, 1.0f)};
    f32 distance = 0.0f;
    REQUIRE(rayIntersectsAABB(throughBox, box, distance));
    CHECK(distance == doctest::Approx(4.0f));

    const Ray parallelMiss{.origin = Vec3(5.0f, 0.0f, 5.0f), .direction = normalize(Vec3(0.0f, 0.0f, -1.0f))};
    CHECK_FALSE(rayIntersectsAABB(parallelMiss, box, distance));

    const Ray behind{.origin = Vec3(0.0f, 0.0f, -5.0f), .direction = normalize(Vec3(0.0f, 0.0f, -1.0f))};
    CHECK_FALSE(rayIntersectsAABB(behind, box, distance));

    // pickEntity returns the nearest box along the ray.
    World world;
    const Entity far = world.entities().create();
    const Entity near = world.entities().create();
    world.add<Transform>(far, {.position = Vec3(0.0f, 0.0f, -4.0f)});
    world.add<MeshRenderer>(far, {.meshId = 0u});
    world.add<Transform>(near, {.position = Vec3(0.0f, 0.0f, 0.0f)});
    world.add<MeshRenderer>(near, {.meshId = 0u});
    const SelectionHit hit = pickEntity(throughBox, world);
    REQUIRE(hit.hit);
    CHECK(hit.entity == near);
    CHECK(hit.distance == doctest::Approx(4.5f));
}

TEST_CASE("gizmo handles project with Vulkan NDC y-down (positive clip y is lower on screen)") {
    const scene::Transform transform;
    GizmoHandle handles[3];
    projectGizmoHandles(transform, Mat4(), 100.0f, 50.0f, 200.0f, 100.0f, handles);
    CHECK(handles[0].screenX == doctest::Approx(300.0f));  // +X endpoint: clip x = 1
    CHECK(handles[0].screenY == doctest::Approx(100.0f));
    CHECK(handles[1].screenY == doctest::Approx(150.0f));  // +Y endpoint: clip y = 1 -> bottom edge
}

TEST_CASE("gizmo rotation snaps to 15 degrees with Shift and translation to 0.25 units") {
    CHECK(snapAngle(radians(22.0f), false) == doctest::Approx(radians(22.0f)));
    CHECK(snapAngle(radians(22.0f), true) == doctest::Approx(radians(15.0f)));
    CHECK(snapAngle(radians(83.0f), true) == doctest::Approx(radians(90.0f)));
    CHECK(snapTranslation(0.31f, false) == doctest::Approx(0.31f));
    CHECK(snapTranslation(0.31f, true) == doctest::Approx(0.25f));
    CHECK(snapTranslation(0.64f, true) == doctest::Approx(0.75f));

    Transform transform;
    applyGizmoDrag(transform, GizmoMode::Translate, GizmoAxis::X, -30.0f, true);
    CHECK(transform.position.x == doctest::Approx(-0.25f));
    applyGizmoDrag(transform, GizmoMode::Rotate, GizmoAxis::Y, 314.0f, true);
    const Vec3 forward = rotate(transform.rotation, Vec3(0.0f, 0.0f, -1.0f));
    const Vec3 expected =
        rotate(quatFromAxisAngle(Vec3(0.0f, 1.0f, 0.0f), radians(180.0f)), Vec3(0.0f, 0.0f, -1.0f));
    CHECK(nearlyEqual(forward, expected, 1e-4f));
}
