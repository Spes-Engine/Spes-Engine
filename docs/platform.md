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
- Not yet in v1: text input, gamepad (SDL_JOYSTICK/SDL_HIDAPI are built OFF — enable in `engine/platform/CMakeLists.txt` when needed), and native window handles for the RHI (Phase B will expose what Vulkan surface creation needs).

### Pixel size and native handles

`Window::width()` / `height()` are in window units; `pixelWidth()` / `pixelHeight()` give the drawable size in
pixels, which differs on high-DPI displays. Use the pixel size for swapchains and render targets.

`Window::nativeHandle()` returns the operating system's own handles (`NativeWindowHandle`: Win32 `HWND`
and `HINSTANCE`, X11 `Display*` and window id, or Wayland `wl_display*` and `wl_surface*`), which a graphics
API needs to create a surface. The type is `Unknown` where no native handle exists (for example SDL's dummy
video driver). The RHI deliberately does not depend on the platform layer, so the application converts
`NativeWindowHandle` to `rhi::NativeWindow` (see `samples/triangle/main.cpp`).

## Filesystem

- All paths are UTF-8 on every platform, including Windows (the implementation converts; do not pass locale-encoded paths).
- `readFileBytes(path, outBuffer)` fills a caller-owned `std::pmr::vector<u8>` — construct it with an `AllocatorResource` to allocate through an engine `Allocator`. (Returning the buffer by value would dangle: the resource wrapper would die at the end of the call.) `readFileText()` is the convenience form for text/tools.
- Writes create missing parent directories. Reads of missing files fail with `ErrorCode::NotFound`, distinct from other IO errors.

## Headless testing

CI has no display. SDL's dummy video driver is used for the platform tests (`SDL_VIDEODRIVER=dummy` is set on the `spes_platform` CTest in `engine/platform/CMakeLists.txt`), and window tests create hidden windows. For manual headless runs (e.g. WSL without X/Wayland), set `SDL_VIDEODRIVER=dummy` in your shell before running `spes_platform_tests`. Window-creation tests skip-with-warning when no driver is available and none was forced.

## SDL3 dependency

SDL3 is **fetched at configure time**, not vendored: an exact release tarball verified by SHA-256 hash (`engine/platform/CMakeLists.txt`). Consequences:

- Configuring requires network access on first build (the tarball is cached under the build directory afterwards).
- SDL is built static and trimmed (audio/render/gamepad/etc. OFF) to keep builds fast; the link needs no deployed DLL.

To update SDL3: download the new `SDL3-<version>.tar.gz` from <https://github.com/libsdl-org/SDL/releases>, update `SDL3_VERSION` and `SDL3_HASH` in `engine/platform/CMakeLists.txt`, and adjust this file. License: zlib (see `third_party/README.md`).

On Linux, SDL3's configure hard-fails when its X11/Wayland development libraries are only partially installed. Install the full set first (Debian/Ubuntu):

```
sudo apt-get install libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxtst-dev libwayland-dev libxkbcommon-dev libegl-dev libgl-dev
```

CI installs the same list (see `SDL_LINUX_DEPS` in `.github/workflows/ci.yml`). Windows needs no extra packages.
