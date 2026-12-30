#pragma once

#include <array>
#include <span>

#include "spes/core/types.h"

namespace spes {

// Engine key codes. Deliberately independent of SDL scancodes so that backends can change
// without touching game code; the SDL backend maps its scancodes to these values.
enum class KeyCode : u8 {
    Unknown = 0,
    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    Zero,
    One,
    Two,
    Three,
    Four,
    Five,
    Six,
    Seven,
    Eight,
    Nine,
    Escape,
    Enter,
    Space,
    Tab,
    Backspace,
    Delete,
    Insert,
    Home,
    End,
    PageUp,
    PageDown,
    Left,
    Right,
    Up,
    Down,
    LeftShift,
    RightShift,
    LeftControl,
    RightControl,
    LeftAlt,
    RightAlt,
    LeftSuper,
    RightSuper,
    CapsLock,
    NumLock,
    ScrollLock,
    F1,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,
    Minus,
    Equal,
    LeftBracket,
    RightBracket,
    Semicolon,
    Apostrophe,
    Comma,
    Period,
    Slash,
    Backslash,
    Grave,
    Count,
};

enum class MouseButton : u8 {
    None = 0,
    Left,
    Middle,
    Right,
    X1,
    X2,
    Count,
};

// Bit flags combined into Event::modifiers.
enum class KeyModifiers : u8 {
    None = 0,
    Shift = 1u << 0,
    Control = 1u << 1,
    Alt = 1u << 2,
    Super = 1u << 3,
    CapsLock = 1u << 4,
    NumLock = 1u << 5,
};

inline bool hasModifier(u32 modifiers, KeyModifiers flag) {
    return (modifiers & static_cast<u32>(flag)) != 0;
}

enum class EventType : u8 {
    None,
    Quit,
    WindowCloseRequested,
    WindowResized,
    WindowFocusGained,
    WindowFocusLost,
    KeyDown,
    KeyUp,
    MouseButtonDown,
    MouseButtonUp,
    MouseMoved,
    MouseWheelScrolled,
    // Mobile lifecycle (Android: onPause/onResume, surface creation/loss, onTrimMemory).
    Paused,
    Resumed,
    SurfaceCreated,
    SurfaceDestroyed,
    LowMemory,
    // Touch input. touchX/touchY are normalized to [0, 1]; touchId identifies a finger.
    TouchDown,
    TouchUp,
    TouchMoved,
    TouchCanceled,
};

// One active finger, in normalized [0, 1] coordinates.
struct TouchPoint {
    i64 id = 0;
    f32 x = 0.0f;
    f32 y = 0.0f;
};

// One platform event. Fields that do not apply to the event type keep their default values,
// so reading the whole struct is always safe.
struct Event {
    EventType type = EventType::None;
    u32 windowId = 0;

    // KeyDown / KeyUp. keyRepeat is true for auto-repeated presses while a key is held.
    KeyCode key = KeyCode::Unknown;
    bool keyRepeat = false;
    u32 modifiers = 0;

    // MouseButtonDown / MouseButtonUp (position at the time of the press/release).
    MouseButton mouseButton = MouseButton::None;
    i32 mouseX = 0;
    i32 mouseY = 0;

    // MouseMoved uses mouseX/mouseY; MouseWheelScrolled uses wheelX/wheelY (in detents).
    f32 wheelX = 0.0f;
    f32 wheelY = 0.0f;

    // WindowResized.
    i32 windowWidth = 0;
    i32 windowHeight = 0;

    // TouchDown / TouchUp / TouchMoved / TouchCanceled.
    i64 touchId = 0;
    f32 touchX = 0.0f;
    f32 touchY = 0.0f;
};

// Removes and returns the next queued event. Returns false when the queue is empty (the
// normal end-of-frame case) or when the platform is not initialized.
bool pollEvent(Event& outEvent);

// Drops all currently queued events without processing them.
void clearPendingEvents();

// Tracks keyboard/mouse state from events, frame by frame.
//
// Usage per frame:
//     while (pollEvent(event)) { input.processEvent(event); }
//     ... read isKeyDown()/wasKeyPressed()/mouseDeltaX() ...
//     input.endFrame();
class InputState {
public:
    void processEvent(const Event& event);

    bool isKeyDown(KeyCode key) const;
    // True only during the frame in which the press happened.
    bool wasKeyPressed(KeyCode key) const;
    bool wasKeyReleased(KeyCode key) const;

    bool isMouseButtonDown(MouseButton button) const;
    bool wasMouseButtonPressed(MouseButton button) const;
    bool wasMouseButtonReleased(MouseButton button) const;

    i32 mouseX() const { return m_mouseX; }
    i32 mouseY() const { return m_mouseY; }
    // Movement accumulated since endFrame() was last called.
    i32 mouseDeltaX() const { return m_mouseDeltaX; }
    i32 mouseDeltaY() const { return m_mouseDeltaY; }
    f32 mouseWheelX() const { return m_wheelX; }
    f32 mouseWheelY() const { return m_wheelY; }

    // Sticky: set by a Quit event, cleared only by reset(). The application should exit
    // when this becomes true.
    bool quitRequested() const { return m_quitRequested; }
    // Frame edge: true only during the frame a window close was requested in.
    bool windowCloseRequested() const { return m_windowCloseRequested; }

    // Android lifecycle state, derived from Paused/Resumed and SurfaceCreated/SurfaceDestroyed.
    // Defaults to running with an available surface so desktop games need no lifecycle events.
    bool paused() const { return m_paused; }
    bool surfaceAvailable() const { return m_surfaceAvailable; }

    // Currently pressed fingers (normalized coordinates), for games that want raw multitouch.
    std::span<const TouchPoint> activeTouches() const { return {m_touches.data(), m_touchCount}; }

    // Window size in pixels used to convert normalized touch coordinates into mouse coordinates
    // for the primary finger (default 1280x720).
    void setViewport(i32 width, i32 height);

    // Clears per-frame edges (pressed/released, mouse delta, wheel, window close).
    // Held keys/buttons and the quit flag persist.
    void endFrame();

    // Clears everything, including held keys, touches, and the quit flag.
    void reset();

private:
    static constexpr usize keyIndex(KeyCode key) { return static_cast<usize>(key); }
    static constexpr usize buttonIndex(MouseButton button) { return static_cast<usize>(button); }
    static constexpr usize kMaxTouches = 8;

    void pressTouch(i64 id, f32 x, f32 y);
    void moveTouch(i64 id, f32 x, f32 y);
    void releaseTouch(i64 id, f32 x, f32 y);
    i32 touchToAxis(f32 normalized, i32 extent) const;

    std::array<bool, static_cast<usize>(KeyCode::Count)> m_keysDown{};
    std::array<bool, static_cast<usize>(KeyCode::Count)> m_keysPressed{};
    std::array<bool, static_cast<usize>(KeyCode::Count)> m_keysReleased{};
    std::array<bool, static_cast<usize>(MouseButton::Count)> m_buttonsDown{};
    std::array<bool, static_cast<usize>(MouseButton::Count)> m_buttonsPressed{};
    std::array<bool, static_cast<usize>(MouseButton::Count)> m_buttonsReleased{};

    i32 m_mouseX = 0;
    i32 m_mouseY = 0;
    i32 m_mouseDeltaX = 0;
    i32 m_mouseDeltaY = 0;
    f32 m_wheelX = 0.0f;
    f32 m_wheelY = 0.0f;
    bool m_quitRequested = false;
    bool m_windowCloseRequested = false;
    bool m_paused = false;
    bool m_surfaceAvailable = true;

    std::array<TouchPoint, kMaxTouches> m_touches{};
    usize m_touchCount = 0;
    i64 m_primaryTouchId = -1;
    i32 m_viewportWidth = 1280;
    i32 m_viewportHeight = 720;
};

}  // namespace spes
