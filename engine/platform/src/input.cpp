#include "spes/platform/input.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>

#include "spes/platform/platform.h"

namespace spes {

namespace {

KeyCode translateScancode(SDL_Scancode scancode) {
    switch (scancode) {
    case SDL_SCANCODE_A:
        return KeyCode::A;
    case SDL_SCANCODE_B:
        return KeyCode::B;
    case SDL_SCANCODE_C:
        return KeyCode::C;
    case SDL_SCANCODE_D:
        return KeyCode::D;
    case SDL_SCANCODE_E:
        return KeyCode::E;
    case SDL_SCANCODE_F:
        return KeyCode::F;
    case SDL_SCANCODE_G:
        return KeyCode::G;
    case SDL_SCANCODE_H:
        return KeyCode::H;
    case SDL_SCANCODE_I:
        return KeyCode::I;
    case SDL_SCANCODE_J:
        return KeyCode::J;
    case SDL_SCANCODE_K:
        return KeyCode::K;
    case SDL_SCANCODE_L:
        return KeyCode::L;
    case SDL_SCANCODE_M:
        return KeyCode::M;
    case SDL_SCANCODE_N:
        return KeyCode::N;
    case SDL_SCANCODE_O:
        return KeyCode::O;
    case SDL_SCANCODE_P:
        return KeyCode::P;
    case SDL_SCANCODE_Q:
        return KeyCode::Q;
    case SDL_SCANCODE_R:
        return KeyCode::R;
    case SDL_SCANCODE_S:
        return KeyCode::S;
    case SDL_SCANCODE_T:
        return KeyCode::T;
    case SDL_SCANCODE_U:
        return KeyCode::U;
    case SDL_SCANCODE_V:
        return KeyCode::V;
    case SDL_SCANCODE_W:
        return KeyCode::W;
    case SDL_SCANCODE_X:
        return KeyCode::X;
    case SDL_SCANCODE_Y:
        return KeyCode::Y;
    case SDL_SCANCODE_Z:
        return KeyCode::Z;
    case SDL_SCANCODE_1:
        return KeyCode::One;
    case SDL_SCANCODE_2:
        return KeyCode::Two;
    case SDL_SCANCODE_3:
        return KeyCode::Three;
    case SDL_SCANCODE_4:
        return KeyCode::Four;
    case SDL_SCANCODE_5:
        return KeyCode::Five;
    case SDL_SCANCODE_6:
        return KeyCode::Six;
    case SDL_SCANCODE_7:
        return KeyCode::Seven;
    case SDL_SCANCODE_8:
        return KeyCode::Eight;
    case SDL_SCANCODE_9:
        return KeyCode::Nine;
    case SDL_SCANCODE_0:
        return KeyCode::Zero;
    case SDL_SCANCODE_ESCAPE:
        return KeyCode::Escape;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
        return KeyCode::Enter;
    case SDL_SCANCODE_SPACE:
        return KeyCode::Space;
    case SDL_SCANCODE_TAB:
        return KeyCode::Tab;
    case SDL_SCANCODE_BACKSPACE:
        return KeyCode::Backspace;
    case SDL_SCANCODE_DELETE:
        return KeyCode::Delete;
    case SDL_SCANCODE_INSERT:
        return KeyCode::Insert;
    case SDL_SCANCODE_HOME:
        return KeyCode::Home;
    case SDL_SCANCODE_END:
        return KeyCode::End;
    case SDL_SCANCODE_PAGEUP:
        return KeyCode::PageUp;
    case SDL_SCANCODE_PAGEDOWN:
        return KeyCode::PageDown;
    case SDL_SCANCODE_LEFT:
        return KeyCode::Left;
    case SDL_SCANCODE_RIGHT:
        return KeyCode::Right;
    case SDL_SCANCODE_UP:
        return KeyCode::Up;
    case SDL_SCANCODE_DOWN:
        return KeyCode::Down;
    case SDL_SCANCODE_LSHIFT:
        return KeyCode::LeftShift;
    case SDL_SCANCODE_RSHIFT:
        return KeyCode::RightShift;
    case SDL_SCANCODE_LCTRL:
        return KeyCode::LeftControl;
    case SDL_SCANCODE_RCTRL:
        return KeyCode::RightControl;
    case SDL_SCANCODE_LALT:
        return KeyCode::LeftAlt;
    case SDL_SCANCODE_RALT:
        return KeyCode::RightAlt;
    case SDL_SCANCODE_LGUI:
        return KeyCode::LeftSuper;
    case SDL_SCANCODE_RGUI:
        return KeyCode::RightSuper;
    case SDL_SCANCODE_CAPSLOCK:
        return KeyCode::CapsLock;
    case SDL_SCANCODE_NUMLOCKCLEAR:
        return KeyCode::NumLock;
    case SDL_SCANCODE_SCROLLLOCK:
        return KeyCode::ScrollLock;
    case SDL_SCANCODE_F1:
        return KeyCode::F1;
    case SDL_SCANCODE_F2:
        return KeyCode::F2;
    case SDL_SCANCODE_F3:
        return KeyCode::F3;
    case SDL_SCANCODE_F4:
        return KeyCode::F4;
    case SDL_SCANCODE_F5:
        return KeyCode::F5;
    case SDL_SCANCODE_F6:
        return KeyCode::F6;
    case SDL_SCANCODE_F7:
        return KeyCode::F7;
    case SDL_SCANCODE_F8:
        return KeyCode::F8;
    case SDL_SCANCODE_F9:
        return KeyCode::F9;
    case SDL_SCANCODE_F10:
        return KeyCode::F10;
    case SDL_SCANCODE_F11:
        return KeyCode::F11;
    case SDL_SCANCODE_F12:
        return KeyCode::F12;
    case SDL_SCANCODE_MINUS:
        return KeyCode::Minus;
    case SDL_SCANCODE_EQUALS:
        return KeyCode::Equal;
    case SDL_SCANCODE_LEFTBRACKET:
        return KeyCode::LeftBracket;
    case SDL_SCANCODE_RIGHTBRACKET:
        return KeyCode::RightBracket;
    case SDL_SCANCODE_SEMICOLON:
        return KeyCode::Semicolon;
    case SDL_SCANCODE_APOSTROPHE:
        return KeyCode::Apostrophe;
    case SDL_SCANCODE_COMMA:
        return KeyCode::Comma;
    case SDL_SCANCODE_PERIOD:
        return KeyCode::Period;
    case SDL_SCANCODE_SLASH:
        return KeyCode::Slash;
    case SDL_SCANCODE_BACKSLASH:
        return KeyCode::Backslash;
    case SDL_SCANCODE_GRAVE:
        return KeyCode::Grave;
    default:
        return KeyCode::Unknown;
    }
}

u32 translateModifiers(SDL_Keymod modifiers) {
    u32 result = 0;
    if ((modifiers & SDL_KMOD_SHIFT) != 0) {
        result |= static_cast<u32>(KeyModifiers::Shift);
    }
    if ((modifiers & SDL_KMOD_CTRL) != 0) {
        result |= static_cast<u32>(KeyModifiers::Control);
    }
    if ((modifiers & SDL_KMOD_ALT) != 0) {
        result |= static_cast<u32>(KeyModifiers::Alt);
    }
    if ((modifiers & SDL_KMOD_GUI) != 0) {
        result |= static_cast<u32>(KeyModifiers::Super);
    }
    if ((modifiers & SDL_KMOD_CAPS) != 0) {
        result |= static_cast<u32>(KeyModifiers::CapsLock);
    }
    if ((modifiers & SDL_KMOD_NUM) != 0) {
        result |= static_cast<u32>(KeyModifiers::NumLock);
    }
    return result;
}

MouseButton translateMouseButton(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT:
        return MouseButton::Left;
    case SDL_BUTTON_MIDDLE:
        return MouseButton::Middle;
    case SDL_BUTTON_RIGHT:
        return MouseButton::Right;
    case SDL_BUTTON_X1:
        return MouseButton::X1;
    case SDL_BUTTON_X2:
        return MouseButton::X2;
    default:
        return MouseButton::None;
    }
}

}  // namespace

bool pollEvent(Event& outEvent) {
    outEvent = Event{};
    if (!isPlatformInitialized()) {
        return false;
    }

    while (true) {
        SDL_Event sdlEvent;
        if (!SDL_PollEvent(&sdlEvent)) {
            return false;
        }

        switch (sdlEvent.type) {
        case SDL_EVENT_QUIT:
            outEvent.type = EventType::Quit;
            break;
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            outEvent.type = EventType::WindowCloseRequested;
            outEvent.windowId = static_cast<u32>(sdlEvent.window.windowID);
            break;
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            outEvent.type = EventType::WindowResized;
            outEvent.windowId = static_cast<u32>(sdlEvent.window.windowID);
            outEvent.windowWidth = sdlEvent.window.data1;
            outEvent.windowHeight = sdlEvent.window.data2;
            break;
        case SDL_EVENT_WINDOW_SHOWN:
            outEvent.type = EventType::SurfaceCreated;
            outEvent.windowId = static_cast<u32>(sdlEvent.window.windowID);
            break;
        case SDL_EVENT_WINDOW_HIDDEN:
            outEvent.type = EventType::SurfaceDestroyed;
            outEvent.windowId = static_cast<u32>(sdlEvent.window.windowID);
            break;
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
            outEvent.type = EventType::Paused;
            break;
        case SDL_EVENT_DID_ENTER_FOREGROUND:
            outEvent.type = EventType::Resumed;
            break;
        case SDL_EVENT_LOW_MEMORY:
            outEvent.type = EventType::LowMemory;
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            outEvent.type = EventType::WindowFocusGained;
            outEvent.windowId = static_cast<u32>(sdlEvent.window.windowID);
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            outEvent.type = EventType::WindowFocusLost;
            outEvent.windowId = static_cast<u32>(sdlEvent.window.windowID);
            break;
        case SDL_EVENT_KEY_DOWN:
            outEvent.type = EventType::KeyDown;
            outEvent.windowId = static_cast<u32>(sdlEvent.key.windowID);
            outEvent.key = translateScancode(sdlEvent.key.scancode);
            outEvent.keyRepeat = sdlEvent.key.repeat;
            outEvent.modifiers = translateModifiers(sdlEvent.key.mod);
            break;
        case SDL_EVENT_KEY_UP:
            outEvent.type = EventType::KeyUp;
            outEvent.windowId = static_cast<u32>(sdlEvent.key.windowID);
            outEvent.key = translateScancode(sdlEvent.key.scancode);
            outEvent.modifiers = translateModifiers(sdlEvent.key.mod);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            outEvent.type = EventType::MouseButtonDown;
            outEvent.windowId = static_cast<u32>(sdlEvent.button.windowID);
            outEvent.mouseButton = translateMouseButton(sdlEvent.button.button);
            outEvent.mouseX = static_cast<i32>(sdlEvent.button.x);
            outEvent.mouseY = static_cast<i32>(sdlEvent.button.y);
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            outEvent.type = EventType::MouseButtonUp;
            outEvent.windowId = static_cast<u32>(sdlEvent.button.windowID);
            outEvent.mouseButton = translateMouseButton(sdlEvent.button.button);
            outEvent.mouseX = static_cast<i32>(sdlEvent.button.x);
            outEvent.mouseY = static_cast<i32>(sdlEvent.button.y);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            outEvent.type = EventType::MouseMoved;
            outEvent.windowId = static_cast<u32>(sdlEvent.motion.windowID);
            outEvent.mouseX = static_cast<i32>(sdlEvent.motion.x);
            outEvent.mouseY = static_cast<i32>(sdlEvent.motion.y);
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            outEvent.type = EventType::MouseWheelScrolled;
            outEvent.windowId = static_cast<u32>(sdlEvent.wheel.windowID);
            outEvent.wheelX = sdlEvent.wheel.x;
            outEvent.wheelY = sdlEvent.wheel.y;
            break;
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_CANCELED: {
            const SDL_TouchFingerEvent& finger = sdlEvent.tfinger;
            if (sdlEvent.type == SDL_EVENT_FINGER_DOWN) {
                outEvent.type = EventType::TouchDown;
            } else if (sdlEvent.type == SDL_EVENT_FINGER_UP) {
                outEvent.type = EventType::TouchUp;
            } else if (sdlEvent.type == SDL_EVENT_FINGER_MOTION) {
                outEvent.type = EventType::TouchMoved;
            } else {
                outEvent.type = EventType::TouchCanceled;
            }
            outEvent.windowId = static_cast<u32>(finger.windowID);
            outEvent.touchId = static_cast<i64>(finger.fingerID);
            outEvent.touchX = finger.x;
            outEvent.touchY = finger.y;
            break;
        }
        default:
            // Unhandled SDL event kinds (text input, gamepad, ...) are skipped for now; keep
            // draining the queue until a handled event or the end of the queue.
            continue;
        }
        return true;
    }
}

void clearPendingEvents() {
    if (isPlatformInitialized()) {
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    }
}

// ---- InputState --------------------------------------------------------------------------------

i32 InputState::touchToAxis(f32 normalized, i32 extent) const {
    const f32 clamped = std::clamp(normalized, 0.0f, 1.0f);
    return static_cast<i32>(std::lround(clamped * static_cast<f32>(extent)));
}

void InputState::setViewport(i32 width, i32 height) {
    if (width > 0) {
        m_viewportWidth = width;
    }
    if (height > 0) {
        m_viewportHeight = height;
    }
}

// The first finger down acts as a mouse pointer: its press/drag/release maps to left button
// and mouse motion, so mouse-driven code (such as a camera) works with a single touch.
void InputState::pressTouch(i64 id, f32 x, f32 y) {
    usize index = m_touchCount;
    for (usize i = 0; i < m_touchCount; ++i) {
        if (m_touches[i].id == id) {
            index = i;
            break;
        }
    }
    if (index == m_touchCount) {
        if (m_touchCount >= m_touches.size()) {
            return;
        }
        m_touches[m_touchCount++] = TouchPoint{id, x, y};
    } else {
        m_touches[index].x = x;
        m_touches[index].y = y;
    }

    Event synthetic;
    synthetic.mouseX = touchToAxis(x, m_viewportWidth);
    synthetic.mouseY = touchToAxis(y, m_viewportHeight);
    if (m_primaryTouchId < 0) {
        m_primaryTouchId = id;
        synthetic.type = EventType::MouseButtonDown;
        synthetic.mouseButton = MouseButton::Left;
    } else if (id == m_primaryTouchId) {
        synthetic.type = EventType::MouseMoved;
    } else {
        return;
    }
    processEvent(synthetic);
}

void InputState::moveTouch(i64 id, f32 x, f32 y) {
    for (usize i = 0; i < m_touchCount; ++i) {
        if (m_touches[i].id == id) {
            m_touches[i].x = x;
            m_touches[i].y = y;
            if (id == m_primaryTouchId) {
                Event synthetic;
                synthetic.type = EventType::MouseMoved;
                synthetic.mouseX = touchToAxis(x, m_viewportWidth);
                synthetic.mouseY = touchToAxis(y, m_viewportHeight);
                processEvent(synthetic);
            }
            return;
        }
    }
}

void InputState::releaseTouch(i64 id, f32 x, f32 y) {
    for (usize i = 0; i < m_touchCount; ++i) {
        if (m_touches[i].id == id) {
            m_touches[i] = m_touches[m_touchCount - 1];
            --m_touchCount;
            break;
        }
    }
    if (id == m_primaryTouchId) {
        m_primaryTouchId = -1;
        Event synthetic;
        synthetic.type = EventType::MouseButtonUp;
        synthetic.mouseButton = MouseButton::Left;
        synthetic.mouseX = touchToAxis(x, m_viewportWidth);
        synthetic.mouseY = touchToAxis(y, m_viewportHeight);
        processEvent(synthetic);
    }
}

void InputState::processEvent(const Event& event) {
    switch (event.type) {
    case EventType::Quit:
        m_quitRequested = true;
        break;
    case EventType::WindowCloseRequested:
        m_windowCloseRequested = true;
        break;
    case EventType::KeyDown: {
        if (event.key == KeyCode::Unknown || event.keyRepeat) {
            break;
        }
        const usize index = keyIndex(event.key);
        if (!m_keysDown[index]) {
            m_keysDown[index] = true;
            m_keysPressed[index] = true;
        }
        break;
    }
    case EventType::KeyUp: {
        if (event.key == KeyCode::Unknown) {
            break;
        }
        const usize index = keyIndex(event.key);
        if (m_keysDown[index]) {
            m_keysDown[index] = false;
            m_keysReleased[index] = true;
        }
        break;
    }
    case EventType::MouseButtonDown: {
        if (event.mouseButton == MouseButton::None) {
            break;
        }
        const usize index = buttonIndex(event.mouseButton);
        if (!m_buttonsDown[index]) {
            m_buttonsDown[index] = true;
            m_buttonsPressed[index] = true;
        }
        m_mouseX = event.mouseX;
        m_mouseY = event.mouseY;
        break;
    }
    case EventType::MouseButtonUp: {
        if (event.mouseButton == MouseButton::None) {
            break;
        }
        const usize index = buttonIndex(event.mouseButton);
        if (m_buttonsDown[index]) {
            m_buttonsDown[index] = false;
            m_buttonsReleased[index] = true;
        }
        m_mouseX = event.mouseX;
        m_mouseY = event.mouseY;
        break;
    }
    case EventType::MouseMoved:
        m_mouseDeltaX += event.mouseX - m_mouseX;
        m_mouseDeltaY += event.mouseY - m_mouseY;
        m_mouseX = event.mouseX;
        m_mouseY = event.mouseY;
        break;
    case EventType::MouseWheelScrolled:
        m_wheelX += event.wheelX;
        m_wheelY += event.wheelY;
        break;
    case EventType::Paused:
        m_paused = true;
        break;
    case EventType::Resumed:
        m_paused = false;
        break;
    case EventType::SurfaceCreated:
        m_surfaceAvailable = true;
        break;
    case EventType::SurfaceDestroyed:
        m_surfaceAvailable = false;
        break;
    case EventType::TouchDown:
        pressTouch(event.touchId, event.touchX, event.touchY);
        break;
    case EventType::TouchMoved:
        moveTouch(event.touchId, event.touchX, event.touchY);
        break;
    case EventType::TouchUp:
    case EventType::TouchCanceled:
        releaseTouch(event.touchId, event.touchX, event.touchY);
        break;
    case EventType::LowMemory:
    case EventType::None:
    case EventType::WindowResized:
    case EventType::WindowFocusGained:
    case EventType::WindowFocusLost:
        break;
    }
}

bool InputState::isKeyDown(KeyCode key) const {
    return key != KeyCode::Unknown && m_keysDown[keyIndex(key)];
}

bool InputState::wasKeyPressed(KeyCode key) const {
    return key != KeyCode::Unknown && m_keysPressed[keyIndex(key)];
}

bool InputState::wasKeyReleased(KeyCode key) const {
    return key != KeyCode::Unknown && m_keysReleased[keyIndex(key)];
}

bool InputState::isMouseButtonDown(MouseButton button) const {
    return button != MouseButton::None && m_buttonsDown[buttonIndex(button)];
}

bool InputState::wasMouseButtonPressed(MouseButton button) const {
    return button != MouseButton::None && m_buttonsPressed[buttonIndex(button)];
}

bool InputState::wasMouseButtonReleased(MouseButton button) const {
    return button != MouseButton::None && m_buttonsReleased[buttonIndex(button)];
}

void InputState::endFrame() {
    m_keysPressed.fill(false);
    m_keysReleased.fill(false);
    m_buttonsPressed.fill(false);
    m_buttonsReleased.fill(false);
    m_mouseDeltaX = 0;
    m_mouseDeltaY = 0;
    m_wheelX = 0.0f;
    m_wheelY = 0.0f;
    m_windowCloseRequested = false;
}

void InputState::reset() {
    m_keysDown.fill(false);
    m_buttonsDown.fill(false);
    m_mouseX = 0;
    m_mouseY = 0;
    m_quitRequested = false;
    m_paused = false;
    m_surfaceAvailable = true;
    m_touches.fill(TouchPoint{});
    m_touchCount = 0;
    m_primaryTouchId = -1;
    endFrame();
}

}  // namespace spes
