# Third-party dependencies

Every dependency must be permissively licensed and pinned to an exact version
(see `CONTRIBUTING.md`). Currently:

| Dependency | How | Version | License |
|---|---|---|---|
| doctest | Vendored in `doctest/` (single header used by unit tests) | see `doctest/doctest.h` header | MIT |
| SDL3 | Fetched at configure time by `engine/platform/CMakeLists.txt` (exact tarball URL + `SHA256=` hash, static on desktop / shared on Android) | 3.4.22 (pinned in the platform CMake file; update there) | zlib |
| Vulkan-Headers | Fetched at configure time by `engine/rhi_vulkan/CMakeLists.txt` (exact tarball URL + `SHA256=` hash) | `vulkan-sdk-1.4.370.0` | Apache-2.0 / MIT (per upstream) |
| volk | Fetched at configure time by `engine/rhi_vulkan/CMakeLists.txt` (exact tarball URL + `SHA256=` hash) | 1.4.350 | MIT |
| Vulkan Memory Allocator | Fetched at configure time by `engine/rhi_vulkan/CMakeLists.txt` (exact tarball URL + `SHA256=` hash; our `src/vma_impl.cpp` compiles it) | v3.5.0 | MIT |
| Slang (`slangc`) | Downloaded at configure time by `cmake/SpesSlang.cmake` (exact release URL + `SHA256=` hash). A build tool only: it compiles shaders and is never shipped. | v2026.24.2 | Apache-2.0 WITH LLVM-exception |
| cgltf | Vendored in `engine/assets/third_party/cgltf.h` (single header, compiled by `src/cgltf_impl.cpp`) | 1.15 | MIT |
| stb_image | Vendored in `engine/assets/third_party/stb_image.h` (single header, compiled by `src/stb_image_impl.cpp`) | v2.34 | Public domain / MIT |
| Dear ImGui | Fetched at configure time by `engine/editor/CMakeLists.txt` (exact tarball URL + `SHA256=` hash, compiled in its own warnings-off static library) | 1.92.4 | MIT |

SDL3 is not committed to this repository; CMake downloads and hash-verifies
`SDL3-3.4.22.tar.gz` on first configure. Its license text ships inside that
tarball (`SDL3-3.4.22/LICENSE.txt`).

### SDL3 Android activity and build toolchain

`platforms/android/app/src/main/java/org/libsdl/app/` contains the Java activity and JNI support classes
taken verbatim from the pinned SDL3 3.4.22 release (`SDL3-3.4.22.tar.gz`, `android-project/app/src/main/java`,
SHA-256 `60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427`, zlib license). The Gradle
wrapper (`platforms/android/gradle/`, `gradlew`, `gradlew.bat`) and launcher icons under
`platforms/android/app/src/main/res/` likewise come from that archive (Gradle 8.12, AGP 8.9.1).
`platforms/android/app/src/main/java/com/spesengine/cube/MainActivity.java` is ours: it subclasses
`SDLActivity` and loads `libSDL3.so` and `libspes_cube.so`.

Android SDK/NDK are toolchain requirements, not engine dependencies. Pinned versions (also recorded in
`docs/android.md` and `.github/workflows/ci.yml`): Android NDK `28.2.13676358`, Android SDK platform 35,
build-tools `35.0.0`, CMake `3.31.5`, Gradle 8.12.

Vulkan-Headers and volk are also fetched (not vendored) and hash-verified at
configure time; see `engine/rhi_vulkan/CMakeLists.txt` for pinned versions and
hashes. The Vulkan *loader* is not linked at build time — volk loads it at runtime.

## Slang

`cmake/SpesSlang.cmake` downloads the pinned release for Linux x86-64, Windows x86-64 and macOS x86-64/arm64
hosts and verifies its SHA-256. To use your own build, pass `-DSPES_SLANGC=/path/to/slangc` (or set the
`SPES_SLANGC` environment variable); `-DSPES_FETCH_SLANG=OFF` disables the download and falls back to
`slangc` on `PATH`. CI passes `-DSPES_REQUIRE_SLANG=ON` so a missing compiler is a configure error instead
of silently skipped shader tests. To update the pinned release, change the version and all four hashes in
`cmake/SpesSlang.cmake`.

**Metal:** no new third-party dependency in v0.15.0. Metal, Foundation, AppKit and QuartzCore are Apple
system frameworks; MoltenVK is not used.

## glTF and image decoding

`cgltf` and `stb_image` are vendored single-header C libraries used only by `engine/assets` for glTF
parsing and PNG/JPEG decoding. Their SHA-256 hashes are pinned here so updates are auditable:

| File | Version | SHA-256 |
|---|---|---|
| `engine/assets/third_party/cgltf.h` | 1.15 | `e378a21c084bf1f288bb799de827bb26906efb024255f1ecf1705ea13f11c6ec` |
| `engine/assets/third_party/stb_image.h` | v2.34 | `dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020` |

Each is compiled in its own translation unit with compiler warnings disabled (like `vma_impl.cpp`),
so upstream C code does not fail our strict warning flags.

## Dear ImGui

`engine/editor/CMakeLists.txt` downloads `imgui-1.92.4.tar.gz` and verifies its SHA-256
(`0e175d4d941112532549b418ced0bd546abe9024ecb9b5f431f8a67a2197b0ba`). Only `imgui.cpp`,
`imgui_draw.cpp`, `imgui_tables.cpp` and `imgui_widgets.cpp` are built, as `spes_imgui_lib` with
warnings disabled. Its license ships in the upstream archive (`LICENSE.txt`). The editor renders
ImGui draw data through `engine/editor/src/imgui_renderer.cpp` on the engine RHI; no ImGui Vulkan
backend is used.
