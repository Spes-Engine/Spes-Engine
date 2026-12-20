#include <doctest.h>

#include <cstdlib>
#include <ostream>
#include <string_view>
#include <utility>

#include "spes/core/memory.h"
#include "spes/platform/input.h"
#include "spes/platform/platform.h"
#include "spes/platform/window.h"

using namespace spes;

namespace {

// Initializes the platform for the scope and balances the reference on destruction.
struct PlatformGuard {
    PlatformGuard() { REQUIRE(initializePlatform()); }
    ~PlatformGuard() { shutdownPlatform(); }
};

bool videoDriverForced() {
#if defined(_WIN32)
    char* driver = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&driver, &length, "SDL_VIDEODRIVER") != 0 || driver == nullptr) {
        return false;
    }
    const bool forced = driver[0] != '\0';
    std::free(driver);
    return forced;
#else
    const char* driver = std::getenv("SDL_VIDEODRIVER");
    return driver != nullptr && driver[0] != '\0';
#endif
}

}  // namespace

TEST_CASE("creating a window before initializing the platform fails cleanly") {
    WindowConfig config;
    config.width = 320;
    config.height = 240;
    config.visible = false;
    const Result<Window> window = createWindow(config);
    if (!isPlatformInitialized()) {
        REQUIRE_FALSE(window);
        CHECK(window.error().code == ErrorCode::Unsupported);
    }
}

TEST_CASE("invalid window sizes are rejected") {
    PlatformGuard guard;
    WindowConfig config;
    config.width = 0;
    config.height = 240;
    CHECK_FALSE(createWindow(config));
    config.width = 320;
    config.height = -1;
    CHECK_FALSE(createWindow(config));
}

TEST_CASE("a window can be created, inspected, moved and destroyed") {
    PlatformGuard guard;

    WindowConfig config;
    config.title = "Spes Test Window";
    config.width = 320;
    config.height = 240;
    config.visible = false;

    Result<Window> created = createWindow(config);
    if (!created) {
        // Headless environments without a video driver cannot create windows. CI sets
        // SDL_VIDEODRIVER=dummy (see the platform CMakeLists), where creation must succeed.
        if (videoDriverForced()) {
            FAIL("window creation failed with a forced video driver");
            CHECK_FALSE(created.error().message == nullptr);
        }
        WARN("skipping window creation test (no video driver available)");
        return;
    }

    Window window = std::move(created.value());
    REQUIRE(window.isValid());
    CHECK(window.id().value != 0);
    CHECK(std::string_view(window.title()) == "Spes Test Window");
    CHECK(window.width() == 320);
    CHECK(window.height() == 240);

    window.setTitle("Renamed");
    CHECK(std::string_view(window.title()) == "Renamed");

    CHECK_FALSE(window.setSize(0, 100));
    CHECK_FALSE(window.setSize(100, -5));

    // Moving transfers ownership; the source becomes invalid.
    Window moved = std::move(window);
    // NOLINTNEXTLINE(bugprone-use-after-move) -- moved-from Window is specified empty-but-valid.
    CHECK_FALSE(window.isValid());
    CHECK(moved.isValid());
    CHECK(moved.width() == 320);

    // Reassigning destroys the previously owned window.
    Window reassigned;
    reassigned = std::move(moved);
    CHECK(reassigned.isValid());
    // NOLINTNEXTLINE(bugprone-use-after-move) -- moved-from Window is specified empty-but-valid.
    CHECK_FALSE(moved.isValid());
}

TEST_CASE("default and moved-from windows are safely invalid") {
    Window window;
    CHECK_FALSE(window.isValid());
    CHECK(window.id().value == 0);
    CHECK(window.width() == 0);
    CHECK(window.height() == 0);
    CHECK(std::string_view(window.title()).empty());
    CHECK_FALSE(window.setSize(10, 10));
    window.setTitle("ignored");
    window.show();
    window.hide();
}

TEST_CASE("platform initialization is reference counted") {
    CHECK_FALSE(isPlatformInitialized());
    REQUIRE(initializePlatform());
    REQUIRE(isPlatformInitialized());
    REQUIRE(initializePlatform());
    shutdownPlatform();
    CHECK(isPlatformInitialized());
    shutdownPlatform();
    CHECK_FALSE(isPlatformInitialized());
    // An unbalanced shutdown is ignored with a warning, not a crash.
    shutdownPlatform();
    CHECK_FALSE(isPlatformInitialized());
}

TEST_CASE("polling events without a window returns no event") {
    PlatformGuard guard;
    clearPendingEvents();
    Event event;
    event.type = EventType::Quit;  // pollEvent resets the output first
    CHECK_FALSE(pollEvent(event));
    CHECK(event.type == EventType::None);
}

TEST_CASE("pixel size and native handle of a window") {
    PlatformGuard platform;
    WindowConfig config;
    config.width = 200;
    config.height = 100;
    config.visible = false;
    Result<Window> result = createWindow(config);
    if (!result) {
        MESSAGE("skipped: no window could be created here");
        return;
    }
    const Window window = std::move(result.value());

    // Without display scaling the pixel size equals the window size; with scaling it is larger.
    CHECK(window.pixelWidth() >= window.width());
    CHECK(window.pixelHeight() >= window.height());
    CHECK(window.pixelWidth() > 0);

    // The dummy video driver (used in tests) has no native handle; real drivers provide one.
    const NativeWindowHandle handle = window.nativeHandle();
    if (handle.type == NativeWindowType::Unknown) {
        CHECK(handle.window == nullptr);
        CHECK(handle.x11Window == 0);
    } else {
        CHECK((handle.window != nullptr || handle.x11Window != 0));
    }

    const Window invalid;
    CHECK(invalid.nativeHandle().type == NativeWindowType::Unknown);
    CHECK(invalid.pixelWidth() == 0);
}
