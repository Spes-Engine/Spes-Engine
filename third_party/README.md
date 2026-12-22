# Third-party dependencies

Every dependency must be permissively licensed and pinned to an exact version
(see `CONTRIBUTING.md`). Currently:

| Dependency | How | Version | License |
|---|---|---|---|
| doctest | Vendored in `doctest/` (single header used by unit tests) | see `doctest/doctest.h` header | MIT |
| SDL3 | Fetched at configure time by `engine/platform/CMakeLists.txt` (exact tarball URL + `SHA256=` hash, built static) | 3.4.22 (pinned in the platform CMake file; update there) | zlib |
| Vulkan-Headers | Fetched at configure time by `engine/rhi_vulkan/CMakeLists.txt` (exact tarball URL + `SHA256=` hash) | `vulkan-sdk-1.4.370.0` | Apache-2.0 / MIT (per upstream) |
| volk | Fetched at configure time by `engine/rhi_vulkan/CMakeLists.txt` (exact tarball URL + `SHA256=` hash) | 1.4.350 | MIT |
| Vulkan Memory Allocator | Fetched at configure time by `engine/rhi_vulkan/CMakeLists.txt` (exact tarball URL + `SHA256=` hash; our `src/vma_impl.cpp` compiles it) | v3.5.0 | MIT |
| Slang (`slangc`) | Downloaded at configure time by `cmake/SpesSlang.cmake` (exact release URL + `SHA256=` hash). A build tool only: it compiles shaders and is never shipped. | v2026.24.2 | Apache-2.0 WITH LLVM-exception |

SDL3 is not committed to this repository; CMake downloads and hash-verifies
`SDL3-3.4.22.tar.gz` on first configure. Its license text ships inside that
tarball (`SDL3-3.4.22/LICENSE.txt`).

Vulkan-Headers and volk are also fetched (not vendored) and hash-verified at
configure time; see `engine/rhi_vulkan/CMakeLists.txt` for pinned versions and
hashes. The Vulkan *loader* is not linked at build time — volk loads it at runtime.

## Slang

`cmake/SpesSlang.cmake` downloads the pinned release for Linux x86-64 and Windows x86-64 hosts and verifies its
SHA-256. To use your own build, pass `-DSPES_SLANGC=/path/to/slangc` (or set the `SPES_SLANGC` environment
variable); `-DSPES_FETCH_SLANG=OFF` disables the download and falls back to `slangc` on `PATH`. CI passes
`-DSPES_REQUIRE_SLANG=ON` so a missing compiler is a configure error instead of silently skipped shader
tests. To update the pinned release, change the version and both hashes in `cmake/SpesSlang.cmake`.
