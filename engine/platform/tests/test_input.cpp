#include <doctest.h>

#include "spes/platform/input.h"

using namespace spes;

namespace {

Event keyEvent(EventType type, KeyCode key, bool repeat = false) {
    Event event;
    event.type = type;
    event.key = key;
    event.keyRepeat = repeat;
    return event;
}

Event mouseButtonEvent(EventType type, MouseButton button, i32 x, i32 y) {
    Event event;
    event.type = type;
    event.mouseButton = button;
    event.mouseX = x;
    event.mouseY = y;
    return event;
}

}  // namespace

TEST_CASE("InputState tracks held keys and per-frame press/release edges") {
    InputState input;

    input.processEvent(keyEvent(EventType::KeyDown, KeyCode::A));
    CHECK(input.isKeyDown(KeyCode::A));
    CHECK(input.wasKeyPressed(KeyCode::A));
    CHECK_FALSE(input.wasKeyReleased(KeyCode::A));

    // Repeats and duplicate downs must not create new press edges.
    input.processEvent(keyEvent(EventType::KeyDown, KeyCode::A, true));
    input.processEvent(keyEvent(EventType::KeyDown, KeyCode::A));
    CHECK(input.wasKeyPressed(KeyCode::A));

    input.endFrame();
    CHECK(input.isKeyDown(KeyCode::A));            // still held across frames
    CHECK_FALSE(input.wasKeyPressed(KeyCode::A));  // edge cleared

    input.processEvent(keyEvent(EventType::KeyUp, KeyCode::A));
    CHECK_FALSE(input.isKeyDown(KeyCode::A));
    CHECK(input.wasKeyReleased(KeyCode::A));

    input.endFrame();
    CHECK_FALSE(input.wasKeyReleased(KeyCode::A));
    CHECK_FALSE(input.isKeyDown(KeyCode::Unknown));
}

TEST_CASE("InputState tracks mouse buttons, position, delta and wheel per frame") {
    InputState input;

    Event moved;
    moved.type = EventType::MouseMoved;
    moved.mouseX = 100;
    moved.mouseY = 50;
    input.processEvent(moved);
    CHECK(input.mouseX() == 100);
    CHECK(input.mouseY() == 50);
    CHECK(input.mouseDeltaX() == 100);
    CHECK(input.mouseDeltaY() == 50);

    moved.mouseX = 90;
    moved.mouseY = 70;
    input.processEvent(moved);
    CHECK(input.mouseDeltaX() == 90);
    CHECK(input.mouseDeltaY() == 70);

    input.processEvent(mouseButtonEvent(EventType::MouseButtonDown, MouseButton::Left, 90, 70));
    CHECK(input.isMouseButtonDown(MouseButton::Left));
    CHECK(input.wasMouseButtonPressed(MouseButton::Left));

    Event wheel;
    wheel.type = EventType::MouseWheelScrolled;
    wheel.wheelY = 1.0f;
    input.processEvent(wheel);
    wheel.wheelY = -0.5f;
    input.processEvent(wheel);
    CHECK(input.mouseWheelY() == 0.5f);

    input.endFrame();
    CHECK(input.isMouseButtonDown(MouseButton::Left));  // held state persists
    CHECK_FALSE(input.wasMouseButtonPressed(MouseButton::Left));
    CHECK(input.mouseDeltaX() == 0);
    CHECK(input.mouseWheelY() == 0.0f);
    CHECK(input.mouseX() == 90);  // position persists

    input.processEvent(mouseButtonEvent(EventType::MouseButtonUp, MouseButton::Left, 90, 70));
    CHECK_FALSE(input.isMouseButtonDown(MouseButton::Left));
    CHECK(input.wasMouseButtonReleased(MouseButton::Left));
}

TEST_CASE("InputState quit is sticky and window close is a frame edge") {
    InputState input;

    Event close;
    close.type = EventType::WindowCloseRequested;
    input.processEvent(close);
    CHECK(input.windowCloseRequested());
    CHECK_FALSE(input.quitRequested());

    input.endFrame();
    CHECK_FALSE(input.windowCloseRequested());

    Event quit;
    quit.type = EventType::Quit;
    input.processEvent(quit);
    CHECK(input.quitRequested());

    input.endFrame();
    CHECK(input.quitRequested());  // sticky across frames

    input.reset();
    CHECK_FALSE(input.quitRequested());
    CHECK_FALSE(input.isKeyDown(KeyCode::A));
}

TEST_CASE("modifier flags combine and test correctly") {
    u32 modifiers = static_cast<u32>(KeyModifiers::Shift) | static_cast<u32>(KeyModifiers::Control);
    CHECK(hasModifier(modifiers, KeyModifiers::Shift));
    CHECK(hasModifier(modifiers, KeyModifiers::Control));
    CHECK_FALSE(hasModifier(modifiers, KeyModifiers::Alt));
}
