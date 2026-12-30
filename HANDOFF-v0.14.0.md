# Handoff: Spes Engine v0.14.0 (Android)

You are taking over development of **Spes Engine**, an open-source (Apache-2.0), cross-platform C++20 game engine aiming at UE5-class realistic rendering without UE's weight. This brief says what the release must contain, which rules the repo enforces, and how much verification is expected. Read all of it first.

**Usage budget matters.** Earlier releases used most of the owner's usage limit on excessive testing. Follow the **lean verification policy in section 3**; it overrides any urge to be exhaustive.

**Position in the roadmap.** Third release of **Milestone 2** (`README.md`). It brings the engine to Android. The Vulkan backend already exists, so most of this release is platform and build work, not rendering work.

**Hardware caveat.** No Android device or emulator is available to the test machines. This release is **done when it builds in CI and the Android sample builds as an APK**, with the on-device behavior explicitly reported as untested unless the owner runs it. Do not claim device verification you did not do.

If the repo differs from this brief, **trust the repo** and read a header before using a function.

---

## 1. Starting point

Expect v0.13.0 to be merged. Relevant pieces:

| Module | What you need to know |
|---|---|
| `engine/core` | `Result<T>`, allocators, `std::pmr`, logging, `SPES_ASSERT`, SHA-256, job system. `platform.h` already detects `SPES_PLATFORM_ANDROID` (checked before Linux) |
| `engine/math` | `Vec`, `Mat`, `Quat`, projections |
| `engine/platform` | SDL3 window, input (`Event`, `InputState`), clock, filesystem. Currently desktop-oriented: no touch input, no lifecycle events |
| `engine/rhi`, `engine/rhi_vulkan` | Vulkan 1.3 backend. Surface creation is in `vulkan_surface.cpp`, which handles Win32, Xlib, and Wayland today. **Android is missing** |
| `engine/render`, `engine/scene`, `engine/runtime`, `editor` | rendering, ECS, gameplay hot reload, editor |
| `samples/*` | desktop samples only so far |
| `tests/gpu`, CI | desktop GPU tests on lavapipe |

**Read first:** `README.md` (Milestone 2 plan), `docs/platform.md`, `docs/rhi.md`, `docs/versioning.md`, `third_party/README.md`, `cmake/SpesSlang.cmake`, and `.github/workflows/ci.yml`.

## 2. Rules the repository enforces (CI fails otherwise)

- **Language/style:** C++20, **no exceptions, no RTTI** in engine code. `Result<T>` for recoverable errors, `SPES_ASSERT` for programming errors. Naming, layout, and namespaces as in the existing modules.
- **Formatting:** `clang-format` **23.1.8**, dry-run over the tree except `third_party`.
- **clang-tidy:** `.clang-tidy`, warnings as errors, over `engine/**/*.cpp`.
- **Warnings:** `-Werror` in CI.
- **Layering:** `tools/check_layering.py`. Android-specific code goes in the platform layer and in `rhi_vulkan` (surface only). Nothing above `platform` may include Android headers.
- **Platform headers leak macros** (`ANativeWindow`, `android/log.h`, etc.). Keep them in the Android-specific `.cpp` files, not in headers used elsewhere.
- **Dependencies:** permissive licenses, exact versions + SHA-256 hashes. **No new C or C++ dependency is expected.** The Android NDK and SDK are toolchain requirements, not dependencies; record their versions in the docs and in CI.
- **Versioning/commits** (`docs/versioning.md`): bump `project(SpesEngine VERSION ...)` to **0.14.0**. Commit title `v0.14.0`; description with `Added ...` and `Fixed ...`. Commits carry `Signed-off-by:`.
- **Docs:** `docs/platform.md` (Android lifecycle and input), `docs/rhi.md` (Android surface), `docs/android.md` (build instructions), `README.md` (tick the 0.14.0 items).

## 3. Verification: LEAN policy (important)

Local verification is a quick sanity check; **GitHub Actions is the real test matrix**. Do this and only this:

1. **One** configuration: `linux-gcc-debug` with `-DSPES_WARNINGS_AS_ERRORS=ON`. Build, then `SPES_REQUIRE_GPU=1 ctest --preset linux-gcc-debug` with quiet output. The Android code must not break the desktop build.
2. For the Android target, a **cross-compile check** is enough: configure and build the engine libraries with the NDK toolchain (`android.toolchain.cmake`), or confirm CI does it. Do not install and run an emulator.
3. Run `clang-format` on files you touched and `python3 tools/check_layering.py`. Run `clang-tidy` only on `.cpp` files you added or changed.
4. **Do not:** run the full matrix, loop tests, rebuild the package from scratch, or read large files in full when `grep` will do.
5. If CI later reports a failure, the owner pastes the log: fix only what it shows.

**Delivery:** a zip with only new/changed files (paths relative to the repo root), the list of files to delete, and the commit title + description. State explicitly: the desktop test result, whether the NDK build ran (locally or only in CI), and that the APK was **not run on a device**.

## 4. Lessons already learned

1. **Platform headers leak macros**; isolate them to platform-specific files.
2. **Feature bits and extensions must be checked at device selection**, not at pipeline creation.
3. **Build with warnings-as-errors before running anything.**
4. **Vulkan struct init:** `makeInfo<VkFoo>(...)`.
5. **Read the header of any function before using it.**

---

# 5. Release v0.14.0: Android

## Goal

The engine and the cube sample run on Android through the existing Vulkan backend. The release delivers:
1. An Android **surface** path in the Vulkan backend (`ANativeWindow`).
2. **SDL3 Android integration** and the lifecycle and input the sample needs.
3. An **Android sample project** (Gradle, NDK) that builds an APK containing the cube sample.
4. **CI** that builds the engine and the APK on every push.

## Decisions (already made; do not re-open without reason)

- **Graphics: Vulkan only.** Android is Vulkan 1.1+ on most devices; the engine requires Vulkan 1.3. **Target devices must expose Vulkan 1.3** (check at runtime, as on desktop). If a device lacks it, the app shows a clear error instead of crashing. Document the minimum (Vulkan 1.3 with dynamic rendering and synchronization2). Devices without it are out of scope.
- **Windowing: SDL3.** SDL3 provides the Android activity and event loop. The engine's `platform` layer wraps it as on desktop; Android-specific events are added to the same `Event` type.
- **Surface:** `VK_KHR_android_surface` with `ANativeWindow`. The `NativeWindowKind` enum gains `Android` (with `window` = `ANativeWindow*`). `vulkan_surface.cpp` gets an Android case, behind `VK_USE_PLATFORM_ANDROID_KHR`.
- **Build:** the engine builds with the NDK's CMake toolchain (`android.toolchain.cmake`), ABI `arm64-v8a` only for this release. `x86_64` (emulator) is not built, since nothing tests it.
- **Shaders:** Slang compiles to SPIR-V the same way. Slang's host binary must run on the CI host (Linux x86-64), which it does, so no change is needed.
- **Vulkan loader on Android:** volk loads the system's `libvulkan.so` at runtime, as on desktop. No Vulkan SDK is bundled.
- **Packaging:** a Gradle project under `platforms/android/` with the SDL3 Android activity and the engine as a native library. The sample is the cube sample (`samples/cube`), built as a shared library for Android.

## Work items, in dependency order

### A. Platform layer (module `platform`)

1. Android lifecycle events: `Paused`, `Resumed`, `SurfaceCreated`, `SurfaceDestroyed`, and `LowMemory` added to `EventType`. The swapchain must be recreated when the surface is destroyed and recreated; the frame loop already handles `OutOfDate`, so route surface loss to that path.
2. **Touch input:** finger down, up, and move events with an ID and normalized coordinates, mapped to the existing mouse-style events where a touch should act like a mouse (for the fly camera, touch drag = look, a virtual stick or the on-screen tap = move is **out of scope for this release**; the sample uses a fixed orbit camera on Android, see E).
3. `Window::nativeHandle()` returns `NativeWindowKind::Android` with the `ANativeWindow*` on Android (through SDL's window properties).
4. Filesystem: assets live in the APK. On Android, reading an asset from the APK goes through SDL's `SDL_RWops` or the Android asset manager. Add a platform function that reads a bundled file. Writing goes to the app's internal storage path SDL provides.
5. Tests: the event mapping and the native-handle kind are testable on desktop with synthetic events. No Android device is needed for these.

### B. RHI and Vulkan backend (modules `rhi`, `rhi_vulkan`)

1. `NativeWindowKind::Android` and `NativeWindow` fields as above.
2. `vulkan_surface.cpp`: an Android case creating `VkAndroidSurfaceCreateInfoKHR`. Keep it isolated from desktop code.
3. Instance extensions: `VK_KHR_android_surface` is enabled when the loader exposes it and the platform is Android. The existing `VK_KHR_surface` logic stays.
4. Swapchain format preference (sRGB 8-bit) already exists. On Android the swapchain often supports only `RGBA8` sRGB or `BGRA8`; the existing preference list covers both. Verify in code, do not assume.
5. Device feature check: nothing new beyond Vulkan 1.3. Report the minimum requirement at selection time with a clear `Unsupported` error.

### C. Android sample project (`platforms/android/`, `samples/cube`)

1. A Gradle project with the SDL3 Android activity (taken from the SDL3 release at the pinned version, with its hash recorded), a CMake external native build pointing at the engine, and a `MainActivity`.
2. The cube sample builds as a shared library `libspes_cube.so` for `arm64-v8a`, using the platform's entry point.
3. Assets (the procedural checkerboard and any glTF used by the sample) are packaged in the APK's assets directory; the sample reads them through the platform asset function from A.4.
4. The sample on Android uses a **fixed orbit camera** (no input required). The controls on desktop stay as they are.
5. The app's minimum SDK is API 29 (Android 10), the first version with the Vulkan features the engine needs on most devices. Document this.

### D. CI (`.github/workflows/ci.yml`)

1. New job **Android**: installs the NDK (pinned version, recorded in the workflow), the SDK, Gradle, and builds `platforms/android/` to an APK (`assembleDebug`). The engine's Android cross-compile is part of this build.
2. The job **does not run the APK**. It uploads the APK as an artifact so the owner can install it.
3. The desktop jobs must still pass unchanged.

### E. Docs

- `docs/android.md`: requirements (Vulkan 1.3 device, API 29+), the NDK and SDK versions, how to build the APK locally, how to install it, the controls (fixed camera on Android), and what is not supported (x86_64, iOS, devices without Vulkan 1.3).
- `docs/platform.md`: Android lifecycle, surface loss, touch events, asset reading.
- `docs/rhi.md`: the Android surface.
- `README.md`: tick the 0.14.0 items; state that **on-device behavior is untested unless the owner tested it**.
- `third_party/README.md`: the SDL3 Android activity files and the NDK version.
- Version **0.14.0**.

### F. Tests (keep this set small)

1. **Desktop, `platform`:** the touch-to-mouse mapping; lifecycle events are delivered in order (synthetic); the `Android` native-handle kind is produced from a synthetic property set.
2. **Desktop, `rhi_vulkan`:** the Android surface code compiles under the Android define (a compile-only check in CI, not a run).
3. **CI:** the APK builds. That is the test.

Do **not** write GPU tests for Android; no device is available.

## Out of scope for v0.14.0

On-device testing by the test machines (the owner may test); x86_64 and other ABIs; iOS; touch controls for the fly camera (virtual sticks); Android Studio project import (the Gradle project is enough); Play Store packaging, signing, and release builds (debug APK only); Vulkan 1.1 and 1.2 devices; Metal (0.15.0).

## Definition of done

- Quick local check passes (section 3): desktop build and tests green, with zero validation errors on lavapipe.
- CI builds the engine for Android and produces an APK artifact.
- Docs, README (0.14.0 items ticked, on-device status stated honestly), and version updated.
- Delivered as a zip of new/changed files, the list of files to delete, and the commit title + description.
- The delivery message states: the desktop test result, that the NDK build was run in CI or locally (which one), and that the APK **was not run on a device** unless the owner confirms otherwise.
