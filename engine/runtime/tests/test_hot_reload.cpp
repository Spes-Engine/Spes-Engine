#include <doctest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

#include "spes/core/memory.h"
#include "spes/core/memory_resource.h"
#include "spes/platform/filesystem.h"
#include "spes/runtime/gameplay_host.h"
#include "spes/runtime/gameplay_module.h"
#include "spes/scene/world.h"

using namespace spes;
using namespace spes::runtime;
using namespace spes::scene;

namespace {

struct TestCounter {
    f32 value;
};

std::string mutableLibraryPath() {
    return (std::filesystem::temp_directory_path() / "spes_hot_reload_test.dll").string();
}

void copyFile(std::string_view source, std::string_view destination) {
    AllocatorResource resource(defaultAllocator());
    std::pmr::vector<u8> bytes(&resource);
    REQUIRE(readFileBytes(source, bytes));
    REQUIRE(writeFileBytes(destination, std::span<const u8>(bytes.data(), bytes.size())));
}

}  // namespace

TEST_CASE("gameplay library reloads with new behavior while host-owned state survives") {
    const std::string path = mutableLibraryPath();
    copyFile(SPES_TEST_GAMEPLAY_A_PATH, path);

    World world;
    GameplayHost host(world);
    const Entity entity = world.entities().create();
    world.add<Transform>(entity, {});

    Result<GameplayModule> loaded = GameplayModule::load(path, host.api(), &host);
    REQUIRE(loaded);
    CHECK(loaded.value().loaded());
    CHECK(loaded.value().reloadCount() == 0u);

    // onLoad added TestCounter to the entity; set a host-owned value to verify it survives reload.
    const TestCounter initial{0.5f};
    CHECK(world.setDynamic("TestCounter", entity, &initial, sizeof(initial)));
    loaded.value().update(1.0f);
    TestCounter counter{0.0f};
    REQUIRE(world.getDynamic("TestCounter", entity, &counter, sizeof(counter)));
    CHECK(counter.value == doctest::Approx(1.5f));  // delta A = 1.0

    // Replace the source library with variant B (delta = 2.0) and make sure the mtime advances.
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    copyFile(SPES_TEST_GAMEPLAY_B_PATH, path);
    CHECK(loaded.value().pollReload(0.1f));  // below the 0.5 s interval
    CHECK(loaded.value().reloadCount() == 0u);
    REQUIRE(loaded.value().pollReload(0.5f));
    CHECK(loaded.value().reloadCount() == 1u);

    REQUIRE(world.getDynamic("TestCounter", entity, &counter, sizeof(counter)));
    CHECK(counter.value == doctest::Approx(1.5f));  // state survived the reload
    loaded.value().update(1.0f);
    REQUIRE(world.getDynamic("TestCounter", entity, &counter, sizeof(counter)));
    CHECK(counter.value == doctest::Approx(3.5f));  // delta B = 2.0

    // A failed reload leaves the previous module active and running.
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    REQUIRE(writeFileText(path, "not a shared library"));
    CHECK_FALSE(loaded.value().pollReload(0.6f));
    CHECK(loaded.value().reloadCount() == 1u);
    loaded.value().update(1.0f);
    REQUIRE(world.getDynamic("TestCounter", entity, &counter, sizeof(counter)));
    CHECK(counter.value == doctest::Approx(5.5f));

    loaded.value().unload();
    removeFile(path);
}

TEST_CASE("gameplay module with a mismatched ABI version is rejected") {
    const Result<GameplayModule> loaded = GameplayModule::load(SPES_TEST_GAMEPLAY_BAD_ABI_PATH, {}, nullptr);
    CHECK_FALSE(loaded);
}
