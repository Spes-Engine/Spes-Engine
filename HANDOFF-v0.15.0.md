# Handoff: Spes Engine v0.15.0 (macOS and the Metal backend)

You are taking over development of **Spes Engine**, an open-source (Apache-2.0), cross-platform C++20 game engine aiming at UE5-class realistic rendering without UE's weight. This brief says what the release must contain, which rules the repo enforces, and how much verification is expected. Read all of it first.

**Usage budget matters.** Earlier releases used most of the owner's usage limit on excessive testing. Follow the **lean verification policy in section 3**; it overrides any urge to be exhaustive.

**Position in the roadmap.** Fourth and last release of **Milestone 2** (`README.md`). It adds a **second graphics backend**, which is the largest structural change in the roadmap so far. It is the riskiest release in M2 and is written as such.

**Hardware caveat.** No Mac is available to the test machines. This release is done when:
- the **macOS build** compiles in CI, and
- the **Metal backend passes whatever tests the CI macOS runner can run**, with the on-hardware result reported as untested unless the owner runs it on a Mac.

Do not claim Metal rendering is correct on real hardware unless someone ran it there. If the owner has a Mac, the delivery should include a checklist for them to run (section 5.G).

If the repo differs from this brief, **trust the repo** and read a header before using a function.

---

## 1. Starting point

Expect v0.14.0 to be merged. Relevant pieces:

| Module | What you need to know |
|---|---|
| `engine/core` | `Result<T>`, allocators, `std::pmr`, logging, `SPES_ASSERT`, `platform.h` (detects `SPES_PLATFORM_MACOS` and `SPES_PLATFORM_IOS`) |
| `engine/platform` | SDL3 window, input, clock, filesystem, Android lifecycle and touch (0.14.0). `Window::nativeHandle()` |
| `engine/rhi` | the API-agnostic interface: `Device`, `CommandList`, handles, `ResourceState`, pipeline and pass descriptors, compute, indirect draws, mesh pipelines (0.12.0 and 0.13.0), swapchain frame loop |
| `engine/rhi_vulkan` | the Vulkan 1.3 backend. **The reference implementation** for every RHI behavior. Bindless set 0 (bindings 0 to 4), undo log, deferred destruction |
| `engine/render`, `engine/scene`, `engine/runtime`, `editor` | rendering, ECS, gameplay hot reload, editor |
| `samples/*` | `triangle`, `cube`, `model`, `pbr`, `editor` |
| `tests/gpu`, CI | desktop GPU tests on lavapipe; Android APK build (0.14.0) |

**Read first:** `README.md` (Milestone 2 plan), `docs/rhi.md`, `docs/platform.md`, `docs/rendering.md`, `docs/versioning.md`, `third_party/README.md`, `cmake/SpesSlang.cmake`, and `.github/workflows/ci.yml`. Read `engine/rhi_vulkan/src/vulkan_device.cpp` and `vulkan_commands.cpp` as the reference for how the RHI is meant to behave.

## 2. Rules the repository enforces (CI fails otherwise)

- **Language/style:** C++20, **no exceptions, no RTTI** in engine code. Objective-C and Objective-C++ are the exception: they can only appear in `.mm` files inside the Metal backend and the macOS platform code, and must be compiled with ARC (see 5.A). Naming and layout as in the existing modules.
- **Formatting:** `clang-format` **23.1.8** on C++ files. CI dry-runs the C++ tree except `third_party`. (`.mm` files are formatted with the same tool; check the `.clang-format` language mode works on them, or exclude them with a documented reason.)
- **clang-tidy:** `.clang-tidy`, warnings as errors, over `engine/**/*.cpp`. The `.mm` files are not checked by clang-tidy; say so in the docs.
- **Warnings:** `-Werror` in CI.
- **Layering:** `tools/check_layering.py`. Metal code lives in `engine/rhi_metal/` (new module, depends on `core`, `math`, `rhi`). Nothing above `rhi` may include Metal headers. `rhi` stays API-agnostic.
- **Dependencies:** permissive licenses, exact versions + SHA-256 hashes, documented in `third_party/README.md`. **No MoltenVK.** Metal is a system framework and needs no dependency. Slang runs on the CI host and compiles to Metal Shading Language (MSL) for the Metal backend (see 5.C).
- **Versioning/commits** (`docs/versioning.md`): bump `project(SpesEngine VERSION ...)` to **0.15.0**. Commit title `v0.15.0`; description with `Added ...` and `Fixed ...`. Commits carry `Signed-off-by:`.
- **Docs:** `docs/metal.md`, `docs/rhi.md` (the backend contract and what differs from Vulkan), `docs/platform.md` (macOS), `README.md` (tick the 0.15.0 items, state hardware status).

## 3. Verification: LEAN policy (important)

Local verification is a quick sanity check; **GitHub Actions is the real test matrix**. Do this and only this:

1. **One** configuration: `linux-gcc-debug` with `-DSPES_WARNINGS_AS_ERRORS=ON`, then `SPES_REQUIRE_GPU=1 ctest --preset linux-gcc-debug` with quiet output. **The Metal code must not change the Linux build or the desktop Vulkan tests.**
2. Run `clang-format` on touched C++ files and `python3 tools/check_layering.py`. Run `clang-tidy` only on `.cpp` files you added or changed.
3. **The macOS build is verified by CI, not locally.** Do not try to cross-compile Metal code on Linux; it cannot be done.
4. **Do not:** run the full matrix, loop tests, rebuild the package from scratch, or read large files in full when `grep` will do.
5. If CI later reports a failure, the owner pastes the log: fix only what it shows.

**Delivery:** a zip with only new/changed files (paths relative to the repo root), the list of files to delete, and the commit title + description. State explicitly: the Linux test result; that the macOS build is **unverified until CI runs it**; and that the Metal backend **was not run on a Mac**.

## 4. Lessons already learned

1. **Vulkan is the reference.** When Metal and Vulkan disagree on a behavior the RHI promises, Vulkan defines the contract, and the RHI docs define the contract for both.
2. **Platform headers and Objective-C leak into everything.** Keep them out of general code; the Metal backend's public interface is C++ only.
3. **Feature bits and capabilities are checked at device selection**, not at pipeline creation.
4. **Build with warnings-as-errors before running anything.**
5. **Read the header of any function before using it.**

---

# 5. Release v0.15.0: macOS and the Metal backend

## Goal

The engine runs on macOS (Apple Silicon and Intel Macs with Metal 3 support) through a **new Metal backend** that implements the same RHI as `rhi_vulkan`. The cube and PBR samples render on macOS. The Vulkan backend stays the reference, and both backends must pass the same RHI-level tests where the test runner allows.

## Decisions (already made; do not re-open without reason)

- **Metal 3 minimum.** Devices without Metal 3 (roughly, pre-2019 Macs and Intel GPUs without Metal 3 support) are out of scope and produce an `Unsupported` error at device creation. Document the list.
- **Bindless via argument buffers.** Metal has no descriptor sets. The RHI's bindless model (set 0 with arrays of 2D textures, samplers, cube textures, and storage buffers) maps to **one argument buffer** that holds arrays of resource references, with `useResource` for residency. The Metal backend keeps the same binding numbers as Vulkan so the shaders use one convention. Document any binding that needs a different index.
- **Shaders: Slang to MSL.** Slang compiles the shared shaders to Metal Shading Language (`slangc -target metal`). The Metal backend consumes MSL source or a `MTLLibrary` built from it. The same `.slang` files that compile to SPIR-V on Linux compile to MSL on macOS. Where Slang cannot translate a construct, the shader gets a documented `#ifdef` (the only allowed per-API shader branch).
- **Swapchain: `CAMetalLayer`.** The window's native handle on macOS is the `NSView`/`NSWindow`; the backend attaches a `CAMetalLayer` to it. Presentation uses `MTLCommandBuffer.present`. The frame loop API stays the same: `beginFrame`, `endFrame`, `frameSlot`, `framesInFlight` (2).
- **Compute, indirect draws, and mesh shaders:** Metal has compute, `drawIndexedPrimitives` with indirect buffers (`drawIndexedPrimitives(indirectBuffer:)`), and **mesh shaders** (`MTLMeshRenderPipelineDescriptor`, Metal 3). Map them to the RHI's compute, indirect, and mesh pipelines. If a feature is missing on a device, the RHI reports it as unsupported and the fallback from 0.13.0 is used.
- **Synchronization:** `MTLEvent` or `MTLFence` per frame slot stands in for the Vulkan fences and semaphores. Resource state transitions from the RHI are **not** barriers in Metal (Metal tracks hazards itself for most resources); the backend may ignore transitions that have no Metal equivalent, but must keep the same validation errors for invalid transitions (the RHI's checks run before the backend).
- **ARC:** the Metal backend is compiled with ARC. Objective-C objects are held inside `.mm` implementation files and never appear in the C++ headers.
- **Deferred destruction:** the same contract as Vulkan. A destroyed resource is freed only after the frames that may use it are complete.

## Work items, in dependency order

### A. Build and platform (CMake, module `platform`)

1. CMake: `engine/rhi_metal/` is built only on Apple platforms (`if(APPLE)`), with the Metal and Foundation frameworks linked. The module compiles `.mm` sources with ARC (`-fobjc-arc`).
2. `platform`: macOS native handles. `Window::nativeHandle()` returns `NativeWindowKind::Cocoa` with the `NSWindow` or `NSView` pointer (through SDL's properties). Add the `Cocoa` kind to `NativeWindowKind` in `rhi`. Retina scaling: `pixelWidth()` and `pixelHeight()` already exist; confirm they report backing-store pixels on macOS.
3. macOS input and events: keyboard and mouse work through SDL3 as on desktop. Trackpad gestures are out of scope.

### B. The Metal backend (module `rhi_metal`)

1. Implements the **same** `rhi::Device` and `rhi::CommandList` interfaces that `rhi_vulkan` implements. The public header is `engine/rhi_metal/include/spes/rhi_metal/metal_device.h`, a C++ header with `Result<std::unique_ptr<rhi::Device>> createMetalDevice(const MetalDeviceDesc&)`, mirroring the Vulkan factory.
2. Resources: buffers (`MTLBuffer` with storage modes that match `MemoryType`: `Shared` for upload and readback, `Private` for GPU-only), textures (`MTLTexture`, including cube, arrays, and mipmaps), samplers (`MTLSamplerState`), shaders (`MTLLibrary` from MSL), pipelines (`MTLRenderPipelineState`, `MTLComputePipelineState`, `MTLMeshRenderPipelineState`).
3. Command lists: `MTLCommandBuffer` with a render or compute command encoder per pass. The RHI's `beginRendering` maps to a render pass descriptor, and `endRendering` ends the encoder.
4. Bindless: one argument buffer built from the bindless slots, updated when slots change, with residency declared by `useResource` for every resource the frame touches.
5. Frame loop and deferred destruction as described above.
6. **Validation:** the RHI's own validation (invalid handles, invalid states, invalid usage) runs in the common layer before the backend, so the Metal backend does not duplicate it. Metal's API validation (`MTL_DEBUG_LAYER`) is enabled in debug builds and its messages are logged through the engine's log.

### C. Shaders on macOS

1. `spes_compile_slang()` gets a Metal target when building on macOS: the same source files compile to `.metallib` or MSL source. The shader cache key includes the target.
2. Shader entry-point and binding conventions are the same as Vulkan. Document each difference in `docs/shaders.md`.
3. The shared shaders (`triangle`, `cube`, `pbr`, `cull`, `meshlet`) must compile to Metal. If one does not, the fix is in the shader or a documented `#ifdef`, not a separate shader file.

### D. Samples and tests

1. The cube and PBR samples build and run on macOS (through the same `main.cpp`, with the backend chosen at startup by platform: Vulkan on Linux and Windows, Metal on macOS). `--backend=vulkan|metal` overrides the default where both are available (macOS can run MoltenVK only if it were installed, which it is not, so `vulkan` on macOS is unsupported and reports an error).
2. **CI (macOS runner):** build the engine, run the **CPU tests** (`spes_core`, `spes_math`, `spes_platform`, `spes_render` CPU tests, `spes_assets`, `spes_shader`), and run the GPU tests for the Metal backend **if the macOS runner exposes a Metal device** (GitHub-hosted macOS runners generally do). If the runner has no Metal device, the GPU tests skip with a logged reason, and the release notes say so.
3. The Metal GPU tests reuse the **same test sources** as the Vulkan GPU tests (`tests/gpu`), selected by backend. Writing Metal-specific GPU tests is not allowed; if a test only works on Vulkan, the Metal backend is the thing to fix, or the test is marked backend-specific with a reason.

### E. Platform hardening (macOS)

Retina scaling, the Cocoa window lifecycle (minimize, full screen, close), and the resize path must produce the same `OutOfDate` behavior as the other platforms. Test this on the CI macOS runner only if the runner can create a window; otherwise state it is untested.

### F. Docs

- `docs/metal.md`: requirements (macOS with Metal 3), the argument buffer binding model, the mapping from RHI concepts to Metal, the synchronization model, what is ignored (transitions), the validation setup, and the device list that is unsupported.
- `docs/rhi.md`: the backend contract, the features that must match across backends, and the RHI behaviors the Metal backend implements differently.
- `docs/shaders.md`: the Metal target and any `#ifdef` differences.
- `docs/platform.md`: macOS native handles and Retina scaling.
- `README.md`: tick the 0.15.0 items; state the hardware status plainly.
- `third_party/README.md`: no new dependency expected; record if any is added.
- Version **0.15.0**.

### G. Owner checklist (for a Mac)

The delivery includes this list for the owner to run on a Mac, since the release is not verified without it:

1. Clone the repo and configure with `cmake --preset macos-metal-debug` (or the equivalent preset added in this release).
2. Build and run `ctest`. Record which GPU tests ran and which skipped, and why.
3. Run `spes_sample_triangle` and `spes_sample_cube`. Check that the triangle shows and resizing the window recreates the swapchain.
4. Run `spes_sample_pbr --meshlets=auto`. Check the spheres and the shadow under the sun.
5. Report any Metal validation messages from the log.

### H. Tests

- **CPU (runs everywhere):** existing CPU tests unchanged. The `NativeWindowKind::Cocoa` mapping from a synthetic property set.
- **GPU, Metal (macOS runner with a Metal device only):** the existing GPU tests from `tests/gpu` on the Metal backend: compute round trip, indirect draw, culling equivalence, meshlet fallback, PBR white furnace, and the shadow test. Zero Metal validation errors.
- **Linux:** the Vulkan path is unchanged; the Linux CI jobs are the regression check.

## Out of scope for v0.15.0

iOS and iPadOS (a later release; the Metal code is written so iOS can reuse it); MoltenVK; Metal 2 and older devices; Intel Macs without Metal 3 support; trackpad gestures; ray tracing through Metal's ray tracing API (hardware RT is future work); the Android and other platform work already done in 0.14.0; any change to the material or lighting model.

## Definition of done

- The Linux build and the Vulkan GPU tests are unchanged and green on lavapipe, with zero validation errors.
- The macOS CI job builds the engine and runs the CPU tests. The Metal GPU tests run where the runner supports them and skip with a reason otherwise.
- Docs, README (0.15.0 ticked, hardware status stated), and version updated.
- Delivered as a zip of new/changed files, the list of files to delete, the commit title + description, and the owner checklist from section 5.G.
- The delivery message states plainly: the macOS build result (CI, which run), which GPU tests ran on Metal and which skipped, and that **the Metal backend has not been run on a Mac by anyone unless the owner confirms it.**
