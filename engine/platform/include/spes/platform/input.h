#pragma once

#include <array>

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

    // Clears per-frame edges (pressed/released, mouse delta, wheel, window close).
    // Held keys/buttons and the quit flag persist.
    void endFrame();

    // Clears everything, including held keys and the quit flag.
    void reset();

private:
    static constexpr usize keyIndex(KeyCode key) { return static_cast<usize>(key); }
    static constexpr usize buttonIndex(MouseButton button) { return static_cast<usize>(button); }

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
};

}  // namespace spes
