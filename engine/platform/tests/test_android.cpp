#include <doctest.h>

#include <SDL3/SDL.h>
#include <array>
#include <utility>

#include "spes/platform/input.h"
#include "spes/platform/platform.h"
#include "spes/platform/window.h"

using namespace spes;

namespace {

struct PlatformGuard {
    PlatformGuard() { REQUIRE(initializePlatform()); }
    ~PlatformGuard() { shutdownPlatform(); }
};

Event touchEvent(EventType type, i64 id, f32 x, f32 y) {
    Event event;
    event.type = type;
    event.touchId = id;
    event.touchX = x;
    event.touchY = y;
    return event;
}

}  // namespace

TEST_CASE("touch input maps the primary finger to mouse events") {
    InputState input;
    input.setViewport(800, 400);

    input.processEvent(touchEvent(EventType::TouchDown, 7, 0.25f, 0.5f));
    CHECK(input.activeTouches().size() == 1);
    CHECK(input.activeTouches()[0].id == 7);
    CHECK(input.isMouseButtonDown(MouseButton::Left));
    CHECK(input.wasMouseButtonPressed(MouseButton::Left));
    CHECK(input.mouseX() == 200);
    CHECK(input.mouseY() == 200);

    input.endFrame();
    CHECK(input.mouseDeltaX() == 0);

    // A second finger is tracked as a touch but does not hijack the mouse pointer.
    input.processEvent(touchEvent(EventType::TouchDown, 9, 0.9f, 0.9f));
    CHECK(input.activeTouches().size() == 2);
    CHECK(input.mouseDeltaX() == 0);

    input.processEvent(touchEvent(EventType::TouchMoved, 7, 0.5f, 0.75f));
    CHECK(input.mouseX() == 400);
    CHECK(input.mouseY() == 300);
    CHECK(input.mouseDeltaX() == 200);
    CHECK(input.mouseDeltaY() == 100);

    input.processEvent(touchEvent(EventType::TouchUp, 7, 0.5f, 0.75f));
    CHECK_FALSE(input.isMouseButtonDown(MouseButton::Left));
    CHECK(input.wasMouseButtonReleased(MouseButton::Left));
    CHECK(input.activeTouches().size() == 1);
    CHECK(input.activeTouches()[0].id == 9);

    // After the primary finger lifts, the next press becomes primary again.
    input.processEvent(touchEvent(EventType::TouchDown, 11, 0.0f, 0.0f));
    CHECK(input.isMouseButtonDown(MouseButton::Left));
    input.processEvent(touchEvent(EventType::TouchCanceled, 11, 0.0f, 0.0f));
    CHECK_FALSE(input.isMouseButtonDown(MouseButton::Left));

    input.reset();
    CHECK(input.activeTouches().empty());
}

TEST_CASE("lifecycle events are delivered in order and tracked by InputState") {
    PlatformGuard platform;
    clearPendingEvents();

    const std::array<SDL_EventType, 6> eventTypes{
        SDL_EVENT_WINDOW_SHOWN,         SDL_EVENT_LOW_MEMORY,    SDL_EVENT_WILL_ENTER_BACKGROUND,
        SDL_EVENT_DID_ENTER_FOREGROUND, SDL_EVENT_WINDOW_HIDDEN, SDL_EVENT_WINDOW_SHOWN,
    };
    for (SDL_EventType type : eventTypes) {
        SDL_Event sdlEvent{};
        sdlEvent.type = type;
        REQUIRE(SDL_PushEvent(&sdlEvent) == 1);
    }

    const std::array<EventType, 6> expected{
        EventType::SurfaceCreated, EventType::LowMemory,        EventType::Paused,
        EventType::Resumed,        EventType::SurfaceDestroyed, EventType::SurfaceCreated,
    };
    InputState input;
    for (EventType expectedType : expected) {
        Event event;
        REQUIRE(pollEvent(event));
        CHECK(event.type == expectedType);
        input.processEvent(event);
    }
    CHECK_FALSE(input.paused());
    CHECK(input.surfaceAvailable());

    Event event;
    CHECK_FALSE(pollEvent(event));
    CHECK(input.activeTouches().empty());
}

TEST_CASE("Android native window handle is resolved from synthetic properties") {
    NativeWindowProperties properties;
    CHECK(nativeHandleFromProperties(properties).type == NativeWindowType::Unknown);

    void* fakeNativeWindow = reinterpret_cast<void*>(0x1234);
    properties.androidWindow = fakeNativeWindow;
    const NativeWindowHandle handle = nativeHandleFromProperties(properties);
    CHECK(handle.type == NativeWindowType::Android);
    CHECK(handle.window == fakeNativeWindow);
    CHECK(handle.display == nullptr);
    CHECK(handle.x11Window == 0);
}

TEST_CASE("Cocoa native window handle is resolved from synthetic properties") {
    NativeWindowProperties properties;
    CHECK(nativeHandleFromProperties(properties).type == NativeWindowType::Unknown);

    void* fakeNsWindow = reinterpret_cast<void*>(0x4321);
    properties.cocoaWindow = fakeNsWindow;
    const NativeWindowHandle handle = nativeHandleFromProperties(properties);
    CHECK(handle.type == NativeWindowType::Cocoa);
    CHECK(handle.window == fakeNsWindow);
    CHECK(handle.display == nullptr);
    CHECK(handle.x11Window == 0);
}
