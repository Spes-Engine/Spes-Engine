#pragma once

#include <memory>

#include "spes/core/result.h"
#include "spes/core/types.h"

namespace spes {

// Identifies a window in events. The default (0) value never matches a real window.
struct WindowId {
    u32 value = 0;

    constexpr bool operator==(const WindowId&) const = default;
};

// The operating system's own handles for a window, for graphics APIs that create a surface from it.
// Which fields are used depends on `type`:
//   Win32:   display = HINSTANCE, window = HWND
//   X11:     display = Display*,  x11Window = the X11 Window id
//   Wayland: display = wl_display*, window = wl_surface*
//   Android: window = ANativeWindow*
//   Cocoa:   window = NSWindow*
// `type` is Unknown when the window has no native handle (for example with SDL's dummy video driver).
enum class NativeWindowType : u8 { Unknown, Win32, X11, Wayland, Android, Cocoa };

struct NativeWindowHandle {
    NativeWindowType type = NativeWindowType::Unknown;
    void* display = nullptr;
    void* window = nullptr;
    u64 x11Window = 0;
};

// The native window property values read from the window-system backend. Plain data so that the
// resolution logic can be unit-tested on desktop without including any platform headers.
struct NativeWindowProperties {
    void* androidWindow = nullptr;
    void* cocoaWindow = nullptr;
    void* win32Hwnd = nullptr;
    void* win32Instance = nullptr;
    void* waylandSurface = nullptr;
    void* waylandDisplay = nullptr;
    void* x11Display = nullptr;
    u64 x11Window = 0;
};

// Resolves the native handle from a property set, in backend priority order (Android first).
NativeWindowHandle nativeHandleFromProperties(const NativeWindowProperties& properties);

struct WindowConfig {
    const char* title = "Spes Engine";
    i32 width = 1280;
    i32 height = 720;
    bool resizable = true;
    // Hidden windows are useful for headless tests (they also avoid flashing a window on screen).
    bool visible = true;
};

// A platform window. Create with createWindow(); the window is destroyed when the last
// Window object holding it is destroyed (move-assigned-from windows are empty and valid to
// destroy or reassign). Windows are move-only.
//
// The platform must be initialized (spes/platform/platform.h) before creating a window.
class Window {
public:
    Window();
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&& other) noexcept;
    Window& operator=(Window&& other) noexcept;

    bool isValid() const { return m_impl != nullptr; }
    explicit operator bool() const { return isValid(); }

    WindowId id() const;
    // Size in window (logical) units, as the OS reports it.
    i32 width() const;
    i32 height() const;
    // Size of the drawable area in pixels. Differs from width()/height() on high-DPI displays; use this
    // for swapchains and render targets.
    i32 pixelWidth() const;
    i32 pixelHeight() const;
    // The handles a graphics API needs to present into this window. Valid while the window exists.
    NativeWindowHandle nativeHandle() const;
    const char* title() const;

    // Returns false (and does nothing) for invalid sizes or an invalid window.
    bool setSize(i32 width, i32 height);
    void setTitle(const char* title);
    void show();
    void hide();

private:
    friend Result<Window> createWindow(const WindowConfig& config);

    struct Impl;
    explicit Window(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> m_impl;
};

// Creates a window according to the config. Returns an error when the platform is not
// initialized, the size is invalid, or the OS cannot create the window (for example when
// running headless without a dummy/offscreen video driver -- see docs/platform.md).
Result<Window> createWindow(const WindowConfig& config);

}  // namespace spes
