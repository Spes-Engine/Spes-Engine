# Android

Spes Engine v0.14.0 brings Android support through the existing Vulkan backend and the SDL3 platform
layer. The cube sample (`samples/cube`) is packaged as a debug APK using Gradle and the Android NDK.

## Requirements

| Requirement | Version |
|---|---|
| Android device | API 29 (Android 10) or newer, `arm64-v8a` |
| Vulkan | **1.3**, with `dynamicRendering` and `synchronization2` (plus the features listed in `docs/rhi.md`) |
| Android SDK | platform `android-35`, build-tools `35.0.0`, CMake `3.31.5` |
| Android NDK | `28.2.13676358` |
| Java (for Gradle) | 17 |
| Gradle | 8.12 (wrapper in `platforms/android/gradle/wrapper/`) |
| Android Gradle Plugin | 8.9.1 |

Devices without Vulkan 1.3 are out of scope. Device selection returns `ErrorCode::Unsupported` with a
message naming Vulkan 1.3, dynamic rendering and synchronization2, instead of crashing. The Vulkan
loader (`libvulkan.so`) is loaded at runtime by volk; no Vulkan SDK is bundled.

Only `arm64-v8a` is built. `x86_64` (emulator), other ABIs, and iOS are not supported.

## Building the APK locally

Set `ANDROID_HOME` (or `ANDROID_SDK_ROOT`) to your Android SDK installation and install the components
above with `sdkmanager`:

```
sdkmanager --install "platforms;android-35" "build-tools;35.0.0" "ndk;28.2.13676358" "cmake;3.31.5"
cd platforms/android
./gradlew assembleDebug      # Windows: gradlew.bat assembleDebug
```

The Gradle external native build invokes `platforms/android/app/src/main/cpp/CMakeLists.txt`, which adds
the engine's root `CMakeLists.txt` with the NDK toolchain (`android.toolchain.cmake`). It builds
`libSDL3.so`, the engine static libraries, and `libspes_cube.so` (`samples/cube` compiled as a shared
library with `SDL_main` exported). Slang's host `slangc` binary compiles the cube and cull shaders to
SPIR-V on the build host; they are copied into `app/src/main/assets/shaders/` and packaged into the APK.

Output: `platforms/android/app/build/outputs/apk/debug/app-debug.apk`.

CI builds this APK on every push and uploads it as the `spes-cube-android-debug` artifact. **CI does
not run the APK.**

## Installing

```
adb install -r platforms/android/app/build/outputs/apk/debug/app-debug.apk
```

## Controls and behavior

The Android cube sample uses a **fixed orbit camera**; no touch controls are required. Touch events are
still reported by the platform layer (see `docs/platform.md`), but fly-camera touch controls (virtual
sticks / on-screen tap to move) are out of scope for v0.14.0. Desktop controls are unchanged.

## Not supported

- x86_64 and ABIs other than `arm64-v8a`
- Android emulator builds
- Devices without Vulkan 1.3
- iOS and Metal (see the 0.15.0 roadmap item)
- Release/signed APKs and Play Store packaging (debug APK only)

## Verification status

CI builds the engine for Android and produces the debug APK. **On-device behavior is untested by the
test machines**; only the owner can confirm it by installing the APK on a Vulkan 1.3 Android device.
