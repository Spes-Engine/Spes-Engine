#include <doctest.h>

#include <filesystem>
#include <string>

#include "spes/platform/filesystem.h"
#include "spes/scene/scene_file.h"
#include "spes/scene/world.h"

using namespace spes;
using namespace spes::scene;

namespace {

std::string tempScenePath(const char* name) {
    return (std::filesystem::temp_directory_path() / name).string();
}

}  // namespace

TEST_CASE("entity handles go stale after destroy and are not reused as valid") {
    EntityRegistry registry;
    const Entity first = registry.create();
    const Entity second = registry.create();
    CHECK(first.index == 0u);
    CHECK(second.index == 1u);
    CHECK(registry.isAlive(first));
    registry.destroy(first);
    CHECK_FALSE(registry.isAlive(first));
    CHECK(registry.isAlive(second));

    const Entity reused = registry.create();
    CHECK(reused.index == first.index);
    CHECK(reused.generation != first.generation);
    CHECK_FALSE(registry.isAlive(first));
    CHECK(registry.isAlive(reused));
    CHECK(registry.aliveCount() == 2u);
}

TEST_CASE("sparse-set storage add, remove, get and multi-component views") {
    World world;
    const Entity a = world.entities().create();
    const Entity b = world.entities().create();
    const Entity c = world.entities().create();
    world.add<Transform>(a, {.position = Vec3(1.0f, 2.0f, 3.0f)});
    world.add<MeshRenderer>(a, {.meshId = 7u, .materialId = 2u});
    world.add<Transform>(b, {.position = Vec3(4.0f, 5.0f, 6.0f)});
    world.add<Transform>(c, {.position = Vec3(9.0f, 9.0f, 9.0f)});
    world.add<MeshRenderer>(c, {.meshId = 3u, .materialId = 1u});

    REQUIRE(world.get<Transform>(a) != nullptr);
    CHECK(world.get<Transform>(a)->position == Vec3(1.0f, 2.0f, 3.0f));
    CHECK(world.has<MeshRenderer>(a));
    CHECK_FALSE(world.has<MeshRenderer>(b));

    u32 seen = 0;
    f32 sumX = 0.0f;
    world.forEach<Transform, MeshRenderer>([&](Entity entity, const Transform& t, const MeshRenderer& m) {
        CHECK((entity == a || entity == c));
        sumX += t.position.x;
        seen += m.meshId;
    });
    CHECK(sumX == 10.0f);
    CHECK(seen == 10u);

    CHECK(world.remove<MeshRenderer>(a));
    CHECK_FALSE(world.has<MeshRenderer>(a));
    CHECK(world.has<Transform>(a));  // removal updates the sparse set without touching other components
    world.forEach<Transform, MeshRenderer>([&](Entity, const Transform&, const MeshRenderer&) { ++seen; });
    CHECK(seen == 11u);

    const Entity stale = a;
    world.destroyEntity(stale);
    CHECK_FALSE(world.entities().isAlive(stale));
    CHECK_FALSE(world.get<Transform>(stale));
    CHECK_FALSE(world.has<Name>(stale));
}

TEST_CASE("save then load reproduces state and identical bytes on a second save") {
    const std::string path = tempScenePath("spes_scene_roundtrip.txt");
    World world;
    const Entity sun = world.entities().create();
    world.add<Name>(sun, [] {
        Name n;
        n.set("Sun");
        return n;
    }());
    world.add<DirectionalLight>(
        sun, {.direction = Vec3(0.45f, 0.72f, 0.52f), .color = Vec3(1.0f, 0.96f, 0.9f), .intensity = 2.5f});
    const Entity cube = world.entities().create();
    world.add<Name>(cube, [] {
        Name n;
        n.set("Cube");
        return n;
    }());
    world.add<Transform>(cube, {.position = Vec3(1.5f, -2.25f, 3.75f),
                                .rotation = quatFromAxisAngle(Vec3(0.0f, 1.0f, 0.0f), 0.5f),
                                .scale = Vec3(1.0f, 2.0f, 1.0f)});
    world.add<MeshRenderer>(cube, {.meshId = 0u, .materialId = 1u});

    const Result<void> firstSave = saveScene(world, path);
    REQUIRE(firstSave);
    const Result<std::string> firstBytes = readFileText(path);
    REQUIRE(firstBytes);

    World loaded;
    const Result<void> result = loadScene(loaded, path);
    REQUIRE(result);
    CHECK(loaded.entities().aliveCount() == 2u);
    REQUIRE(loaded.get<Name>(cube) != nullptr);
    CHECK(loaded.get<Name>(cube)->view() == "Cube");
    REQUIRE(loaded.get<Transform>(cube) != nullptr);
    CHECK(nearlyEqual(loaded.get<Transform>(cube)->position, Vec3(1.5f, -2.25f, 3.75f)));
    CHECK(
        nearlyEqual(loaded.get<Transform>(cube)->rotation, quatFromAxisAngle(Vec3(0.0f, 1.0f, 0.0f), 0.5f)));
    REQUIRE(loaded.get<MeshRenderer>(cube) != nullptr);
    CHECK(loaded.get<MeshRenderer>(cube)->meshId == 0u);
    REQUIRE(loaded.get<DirectionalLight>(sun) != nullptr);
    CHECK(loaded.get<DirectionalLight>(sun)->intensity == 2.5f);

    REQUIRE(saveScene(loaded, path));
    const Result<std::string> secondBytes = readFileText(path);
    REQUIRE(secondBytes);
    CHECK(secondBytes.value() == firstBytes.value());
    removeFile(path);
}

TEST_CASE("loadScene rejects malformed lines and unknown component names") {
    const std::string path = tempScenePath("spes_scene_invalid.txt");
    World world;

    REQUIRE(writeFileText(path, "spes_scene 1\ncomponent 0 Name 1\nentity 0 1\n  Name\n"));
    CHECK_FALSE(loadScene(world, path));

    REQUIRE(writeFileText(path, "spes_scene 1\ncomponent 0 NotAComponent 1\n"));
    const Result<void> unknown = loadScene(world, path);
    CHECK_FALSE(unknown);
    CHECK(unknown.error().code == ErrorCode::InvalidData);

    REQUIRE(writeFileText(path, "spes_scene 1\ncomponent 0 Name 99\n"));
    CHECK_FALSE(loadScene(world, path));

    REQUIRE(writeFileText(path, "not a scene file\n"));
    CHECK_FALSE(loadScene(world, path));

    removeFile(path);
}
