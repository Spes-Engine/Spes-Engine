# Platform layer

The `platform` module (`engine/platform`, public headers in `spes/platform/`) wraps the OS: window, input/events, filesystem, and timing. SDL3 is the backend for all of it, but **SDL types do not appear in public headers** — game and engine code includes only `spes/platform/*.h`. SDL headers are included only in the module's `.cpp` files.

Layering (enforced by `tools/check_layering.py`): `platform` may depend on `core` and `math` only.

## Lifecycle

- Call `initializePlatform()` once at startup and `shutdownPlatform()` once at exit. Both are reference-counted and idempotent, so subsystems can hold their own reference.
- `createWindow()` and `pollEvent()` require an initialized platform; they fail cleanly (error result / no event) instead of crashing when it is missing.
- The timing functions (`nowMonotonicNanoseconds`, `sleepMilliseconds`, ...) work without `initializePlatform()`: SDL3 timers are always available and need no initialization.

## Window and input

- Create windows with `createWindow(WindowConfig)`; windows are move-only RAII objects.
- Per frame: drain `pollEvent()` into an `InputState` with `processEvent()`, read held/edge state and mouse delta/wheel, then call `endFrame()`. Plain `InputState` logic is testable without a display because events are plain data.
- `keyRepeat` events never create new press edges. `quitRequested()` is sticky; `windowCloseRequested()` is a per-frame edge.
- Not yet in v1: text input and gamepad (SDL_JOYSTICK/SDL_HIDAPI are built OFF — enable in `engine/platform/CMakeLists.txt` when needed).

### Touch input and Android lifecycle

`EventType` also carries mobile events: `Paused`, `Resumed`, `SurfaceCreated`, `SurfaceDestroyed`,
`LowMemory`, and touch events `TouchDown`, `TouchUp`, `TouchMoved`, `TouchCanceled`. Touch events have an
`i64 touchId` identifying the finger and normalized `touchX`/`touchY` in `[0, 1]`. `InputState::activeTouches()`
lists the currently pressed fingers; `paused()` and `surfaceAvailable()` track the lifecycle (both default
to a running app with a surface, so desktop code need not handle lifecycle events).

For mouse-driven camera code, `InputState` maps the **first finger pressed** to left mouse button/mouse
motion using `setViewport(width, height)` (default 1280×720) to convert normalized coordinates to pixels.
Additional fingers are tracked in `activeTouches()` without disturbing the mouse pointer. When the primary
finger lifts or is cancelled, the next press becomes primary. Touch controls for the fly camera (virtual
sticks, on-screen tap to move) are out of scope for v0.14.0; the Android cube sample uses a fixed orbit
camera.

Android lifecycle events map to SDL3 as follows: `SDL_EVENT_WILL_ENTER_BACKGROUND` → `Paused`,
`SDL_EVENT_DID_ENTER_FOREGROUND` → `Resumed`, `SDL_EVENT_WINDOW_SHOWN` → `SurfaceCreated`,
`SDL_EVENT_WINDOW_HIDDEN` → `SurfaceDestroyed`, `SDL_EVENT_LOW_MEMORY` → `LowMemory`. On Android the
`ANativeWindow` is replaced when the surface is destroyed, so the application must destroy and recreate
the swapchain (not merely resize it) on `SurfaceDestroyed` / `SurfaceCreated`. See `samples/cube/main.cpp`.

### Pixel size and native handles

`Window::width()` / `height()` are in window units; `pixelWidth()` / `pixelHeight()` give the drawable size in
pixels, which differs on high-DPI displays. Use the pixel size for swapchains and render targets.

`Window::nativeHandle()` returns the operating system's own handles (`NativeWindowHandle`: Win32 `HWND`
and `HINSTANCE`, X11 `Display*` and window id, Wayland `wl_display*` and `wl_surface*`, Android
`ANativeWindow*`, or macOS `NSWindow*` via SDL's `SDL_PROP_WINDOW_COCOA_WINDOW_POINTER`), which a
graphics API needs to create a surface. The type is `Unknown` where no native handle exists (for
example SDL's dummy video driver). The RHI deliberately does not depend on the platform layer, so the
application converts `NativeWindowHandle` to `rhi::NativeWindow` (see `samples/triangle/main.cpp`).
`NativeWindowKind::Cocoa` / `NativeWindowType::Cocoa` are resolved from synthetic properties in the
platform tests (`engine/platform/tests/test_android.cpp`), so the mapping is checked on every platform.

### macOS

SDL3 creates a Cocoa `NSWindow` and reports its backing-store pixel size through `pixelWidth()` /
`pixelHeight()`, which already accounts for Retina scaling; the Metal backend sets
`CAMetalLayer.contentsScale = 1.0` and sizes `drawableSize` from those pixel dimensions. Resizing a
window resizes the layer and reports `ErrorCode::OutOfDate` from `beginFrame()` while the surface lags
behind the window, matching the other platforms. Keyboard and mouse events come through SDL3 as on
desktop; trackpad gestures are out of scope (see `docs/metal.md`).

## Filesystem

- All paths are UTF-8 on every platform, including Windows (the implementation converts; do not pass locale-encoded paths).
- `readFileBytes(path, outBuffer)` fills a caller-owned `std::pmr::vector<u8>` — construct it with an `AllocatorResource` to allocate through an engine `Allocator`. (Returning the buffer by value would dangle: the resource wrapper would die at the end of the call.) `readFileText()` is the convenience form for text/tools.
- Writes create missing parent directories. Reads of missing files fail with `ErrorCode::NotFound`, distinct from other IO errors.
- `writableDataDirectory()` returns SDL's Android internal storage path on Android and the executable
  directory on desktop; use it for save data instead of `currentDirectory()`.
- `readAssetBytes(path)` reads a file bundled with the application. On Android it reads from the APK's
  `assets/` through `SDL_IOFromFile()`; on desktop it searches `<executable>/assets`, `<executable>`,
  `<cwd>/assets`, `<cwd>`, then the path as-is. This is how the Android cube sample loads its SPIR-V
  shaders from `assets/shaders/`.

## Headless testing

CI has no display. SDL's dummy video driver is used for the platform tests (`SDL_VIDEODRIVER=dummy` is set on the `spes_platform` CTest in `engine/platform/CMakeLists.txt`), and window tests create hidden windows. For manual headless runs (e.g. WSL without X/Wayland), set `SDL_VIDEODRIVER=dummy` in your shell before running `spes_platform_tests`. Window-creation tests skip-with-warning when no driver is available and none was forced.

## SDL3 dependency

SDL3 is **fetched at configure time**, not vendored: an exact release tarball verified by SHA-256 hash (`engine/platform/CMakeLists.txt`). Consequences:

- Configuring requires network access on first build (the tarball is cached under the build directory afterwards).
- SDL is built static and trimmed (audio/render/gamepad/etc. OFF) on desktop to keep builds fast; the link
  needs no deployed DLL. On Android SDL3 is built **shared** (`libSDL3.so`) because `SDLActivity` loads it
  through `System.loadLibrary()` before starting `SDL_main`.

To update SDL3: download the new `SDL3-<version>.tar.gz` from <https://github.com/libsdl-org/SDL/releases>, update `SDL3_VERSION` and `SDL3_HASH` in `engine/platform/CMakeLists.txt`, and adjust this file. License: zlib (see `third_party/README.md`).

On Linux, SDL3's configure hard-fails when its X11/Wayland development libraries are only partially installed. Install the full set first (Debian/Ubuntu):

```
sudo apt-get install libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxtst-dev libwayland-dev libxkbcommon-dev libegl-dev libgl-dev
```

CI installs the same list (see `SDL_LINUX_DEPS` in `.github/workflows/ci.yml`). Windows needs no extra packages.
