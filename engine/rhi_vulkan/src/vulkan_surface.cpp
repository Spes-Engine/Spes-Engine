// The platform headers pulled in below (X11, Wayland, Windows) define macros such as None, Always, Bool
// and min/max that clash with the RHI's names. The RHI headers are therefore included first, and all
// platform-specific code lives in this file.
#include "vulkan_surface.h"

#include <volk.h>

#if defined(VK_USE_PLATFORM_ANDROID_KHR)
#include <android/native_window.h>
#endif

namespace spes::rhi::vulkan {

Result<VkSurfaceKHR> createPlatformSurface(VkInstance instance, const NativeWindow& window) {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkResult result = VK_ERROR_EXTENSION_NOT_PRESENT;
    (void)instance;  // unused when no VK_USE_PLATFORM_* expansion is compiled in (macOS)

    switch (window.kind) {
    case NativeWindowKind::Win32: {
#if defined(VK_USE_PLATFORM_WIN32_KHR)
        if (window.window == nullptr) {
            return makeError(ErrorCode::InvalidArgument, "the Win32 window handle (HWND) is missing");
        }
        VkWin32SurfaceCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        info.hinstance = static_cast<HINSTANCE>(window.display);
        info.hwnd = static_cast<HWND>(window.window);
        result = vkCreateWin32SurfaceKHR(instance, &info, nullptr, &surface);
#endif
        break;
    }
    case NativeWindowKind::X11: {
#if defined(VK_USE_PLATFORM_XLIB_KHR)
        if (window.display == nullptr || window.x11Window == 0) {
            return makeError(ErrorCode::InvalidArgument, "the X11 display or window handle is missing");
        }
        VkXlibSurfaceCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
        info.dpy = static_cast<Display*>(window.display);
        info.window = static_cast<::Window>(window.x11Window);
        result = vkCreateXlibSurfaceKHR(instance, &info, nullptr, &surface);
#endif
        break;
    }
    case NativeWindowKind::Wayland: {
#if defined(VK_USE_PLATFORM_WAYLAND_KHR)
        if (window.display == nullptr || window.window == nullptr) {
            return makeError(ErrorCode::InvalidArgument, "the Wayland display or surface handle is missing");
        }
        VkWaylandSurfaceCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
        info.display = static_cast<wl_display*>(window.display);
        info.surface = static_cast<wl_surface*>(window.window);
        result = vkCreateWaylandSurfaceKHR(instance, &info, nullptr, &surface);
#endif
        break;
    }
    case NativeWindowKind::Android: {
#if defined(VK_USE_PLATFORM_ANDROID_KHR)
        if (window.window == nullptr) {
            return makeError(ErrorCode::InvalidArgument,
                             "the Android native window (ANativeWindow*) is missing");
        }
        VkAndroidSurfaceCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
        info.window = static_cast<ANativeWindow*>(window.window);
        result = vkCreateAndroidSurfaceKHR(instance, &info, nullptr, &surface);
#endif
        break;
    }
    case NativeWindowKind::Cocoa:
        return makeError(ErrorCode::Unsupported, "Cocoa windows require the Metal backend");
    case NativeWindowKind::Unknown:
        return makeError(ErrorCode::InvalidArgument, "the window has no native handle (kind is Unknown)");
    }

    if (result == VK_ERROR_EXTENSION_NOT_PRESENT) {
        return makeError(ErrorCode::Unsupported,
                         "this window system is not supported by this build or driver");
    }
    if (result != VK_SUCCESS) {
        return makeError(ErrorCode::Unsupported, "could not create a Vulkan surface for the window");
    }
    return surface;
}

}  // namespace spes::rhi::vulkan
