#include "spes/platform/window.h"

#include <SDL3/SDL.h>
#include <string>
#include <utility>

#include "spes/core/log.h"
#include "spes/platform/platform.h"

namespace spes {

struct Window::Impl {
    SDL_Window* handle = nullptr;
    std::string title;
};

Window::Window() = default;

Window::Window(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}

Window::~Window() {
    if (m_impl != nullptr && m_impl->handle != nullptr) {
        SDL_DestroyWindow(m_impl->handle);
    }
}

Window::Window(Window&& other) noexcept : m_impl(std::move(other.m_impl)) {}

Window& Window::operator=(Window&& other) noexcept {
    if (this != &other) {
        if (m_impl != nullptr && m_impl->handle != nullptr) {
            SDL_DestroyWindow(m_impl->handle);
        }
        m_impl = std::move(other.m_impl);
    }
    return *this;
}

WindowId Window::id() const {
    if (m_impl == nullptr || m_impl->handle == nullptr) {
        return WindowId{};
    }
    return WindowId{static_cast<u32>(SDL_GetWindowID(m_impl->handle))};
}

i32 Window::width() const {
    i32 width = 0;
    i32 height = 0;
    if (m_impl != nullptr && m_impl->handle != nullptr) {
        SDL_GetWindowSize(m_impl->handle, &width, &height);
    }
    return width;
}

i32 Window::height() const {
    i32 width = 0;
    i32 height = 0;
    if (m_impl != nullptr && m_impl->handle != nullptr) {
        SDL_GetWindowSize(m_impl->handle, &width, &height);
    }
    return height;
}

i32 Window::pixelWidth() const {
    i32 width = 0;
    i32 height = 0;
    if (m_impl != nullptr && m_impl->handle != nullptr) {
        SDL_GetWindowSizeInPixels(m_impl->handle, &width, &height);
    }
    return width;
}

i32 Window::pixelHeight() const {
    i32 width = 0;
    i32 height = 0;
    if (m_impl != nullptr && m_impl->handle != nullptr) {
        SDL_GetWindowSizeInPixels(m_impl->handle, &width, &height);
    }
    return height;
}

NativeWindowHandle nativeHandleFromProperties(const NativeWindowProperties& properties) {
    NativeWindowHandle result;
    if (properties.androidWindow != nullptr) {
        result.type = NativeWindowType::Android;
        result.window = properties.androidWindow;
    } else if (properties.cocoaWindow != nullptr) {
        result.type = NativeWindowType::Cocoa;
        result.window = properties.cocoaWindow;
    } else if (properties.win32Hwnd != nullptr) {
        result.type = NativeWindowType::Win32;
        result.window = properties.win32Hwnd;
        result.display = properties.win32Instance;
    } else if (properties.waylandSurface != nullptr) {
        result.type = NativeWindowType::Wayland;
        result.window = properties.waylandSurface;
        result.display = properties.waylandDisplay;
    } else if (properties.x11Window != 0) {
        result.type = NativeWindowType::X11;
        result.x11Window = properties.x11Window;
        result.display = properties.x11Display;
    }
    return result;
}

NativeWindowHandle Window::nativeHandle() const {
    if (m_impl == nullptr || m_impl->handle == nullptr) {
        return NativeWindowHandle{};
    }

    // SDL exposes each platform's handles as window properties; whichever are present identify the backend.
    const SDL_PropertiesID properties = SDL_GetWindowProperties(m_impl->handle);
    NativeWindowProperties values;
    values.androidWindow =
        SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
    values.cocoaWindow = SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    values.win32Hwnd = SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    values.win32Instance =
        SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
    values.waylandSurface =
        SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    values.waylandDisplay =
        SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
    values.x11Display = SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
    values.x11Window =
        static_cast<u64>(SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    return nativeHandleFromProperties(values);
}

const char* Window::title() const {
    return m_impl != nullptr ? m_impl->title.c_str() : "";
}

bool Window::setSize(i32 width, i32 height) {
    if (width <= 0 || height <= 0) {
        SPES_LOG_WARN("window", "ignoring invalid window size %d x %d", width, height);
        return false;
    }
    if (m_impl == nullptr || m_impl->handle == nullptr) {
        return false;
    }
    return SDL_SetWindowSize(m_impl->handle, width, height);
}

void Window::setTitle(const char* title) {
    if (m_impl == nullptr || m_impl->handle == nullptr || title == nullptr) {
        return;
    }
    if (SDL_SetWindowTitle(m_impl->handle, title)) {
        m_impl->title = title;
    }
}

void Window::show() {
    if (m_impl != nullptr && m_impl->handle != nullptr) {
        SDL_ShowWindow(m_impl->handle);
    }
}

void Window::hide() {
    if (m_impl != nullptr && m_impl->handle != nullptr) {
        SDL_HideWindow(m_impl->handle);
    }
}

Result<Window> createWindow(const WindowConfig& config) {
    if (config.width <= 0 || config.height <= 0) {
        return makeError(ErrorCode::InvalidArgument, "window width and height must be positive");
    }
    if (!isPlatformInitialized()) {
        // A recoverable Result failure, not an assertion: creating a window before
        // initializePlatform() is an ordinary startup-order mistake worth reporting.
        return makeError(ErrorCode::Unsupported, "platform not initialized; call initializePlatform() first");
    }

    const char* title = config.title != nullptr ? config.title : "Spes Engine";
    SDL_WindowFlags flags = 0;
    if (config.resizable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }
    if (!config.visible) {
        flags |= SDL_WINDOW_HIDDEN;
    }

    SDL_Window* handle = SDL_CreateWindow(title, config.width, config.height, flags);
    if (handle == nullptr) {
        SPES_LOG_ERROR("window", "SDL_CreateWindow failed: %s", SDL_GetError());
        return makeError(ErrorCode::IoError, "failed to create the platform window");
    }

    auto impl = std::make_unique<Window::Impl>();
    impl->handle = handle;
    impl->title = title;
    return Result<Window>{Window{std::move(impl)}};
}

}  // namespace spes
