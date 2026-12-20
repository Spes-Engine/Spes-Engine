# Handoff: Spes Engine v0.6.0 (render graph) and v0.7.0 (textured mesh + camera)

You are taking over development of **Spes Engine**, an open-source (Apache-2.0), cross-platform C++20 game engine that aims at UE5-class realistic rendering without UE's weight. This document tells you what exists, the rules the repo enforces, what to build, and what "done" means. Read all of it before writing code.

Two releases are described. Do them **in order**, as separate deliverables (v0.6.0 first, then v0.7.0), each with its own commit message and zip.

---

## 1. Where the project stands (v0.5.0)

The repo is at **v0.5.0**. Phase A (foundation) and Phase B1/B2 (RHI, Vulkan backend, swapchain) are done:

| Module | Contents |
|---|---|
| `engine/core` | logging, assertions, `Result<T>`/`Error`, allocators (`Allocator`, `TrackingAllocator`, `LinearAllocator`, `defaultAllocator()`), `AllocatorResource` (std::pmr adapter), hashing, string utils, job system |
| `engine/math` | `Vec2/3/4`, `Mat3/4`, `Quat`, `lookAt`, `perspectiveReverseZ` (SSE2 paths with scalar fallback) |
| `engine/platform` | SDL3-based window, input (`Event`, `InputState` with mouse deltas), timing (`nowMonotonicSeconds`), filesystem, `Window::pixelWidth/Height`, `Window::nativeHandle()` |
| `engine/rhi` | API-agnostic interface: `Device`, `CommandList`, generational handles, `ResourceState`, `GraphicsPipelineDesc`, `RenderPassDesc`, swapchain + frame loop API, `HandlePool` |
| `engine/rhi_vulkan` | Vulkan 1.3 backend (volk + VMA vendored in `third_party/`), dynamic rendering, synchronization2, swapchain with 2 frames in flight, deferred destruction, validation layer support |
| `samples/triangle` | window + swapchain + triangle, with a smoke test |

**Read these docs first:** `README.md` (conventions, roadmap), `docs/rhi.md` (the RHI model and frame loop), `docs/core-conventions.md`, `docs/platform.md`, `docs/versioning.md`, `third_party/README.md`, `CONTRIBUTING.md`.

Key conventions (details in the README):
- Right-handed, Y-up, camera looks down -Z. Column-major matrices, column vectors (`M * v`). Reverse-Z with an infinite far plane: depth 1 = near, 0 = far; clear depth 0; depth compare `GreaterEqual`. Vulkan clip space has +Y down; `perspectiveReverseZ` already flips Y. Front faces are counter-clockwise (as seen by the viewer).
- Shaders are Slang, compiled to SPIR-V at build time with `spes_compile_slang()` (`cmake/SpesSlang.cmake`). Vertex entry `vsMain`, fragment entry `fsMain`, in one file.
- The RHI tracks each resource's `ResourceState` itself; recording `transition(resource, state)` emits the barrier. Command lists must be submitted in the order they were recorded. A list with recording errors is rolled back and never run.

## 2. Rules the repository enforces (CI fails otherwise)

- **Language/style:** C++20. **No exceptions, no RTTI** in engine code (tests may use them). Recoverable errors use `Result<T>` (`spes/core/result.h`); programming errors use `SPES_ASSERT`. Naming: `PascalCase` types, `camelCase` functions/variables, `m_` member prefix, `kPascalCase` constants, `snake_case` files, namespace `spes` (and `spes::rhi`, etc.).
- **Memory:** no raw `new`/`delete`/`malloc` in engine code. Use engine `Allocator`s and `std::pmr` containers backed by `AllocatorResource`. Containers policy: `docs/core-conventions.md`.
- **Formatting:** `clang-format` **23.1.8** (pinned in CI: `pip install clang-format==23.1.8`). Run `find engine samples tests tools -name '*.h' -o -name '*.cpp' | xargs clang-format -i`. CI runs `--dry-run -Werror`.
- **Static analysis:** `clang-tidy` (config in `.clang-tidy`) runs over `engine/**/*.cpp` with warnings as errors, using the `linux-clang-debug` build's compile commands.
- **Warnings:** all targets build with `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion` (+ MSVC `/W4`), and **CI adds `-Werror`** (`-DSPES_WARNINGS_AS_ERRORS=ON`).
- **Layering:** `tools/check_layering.py` fails if a module includes a header from a module it may not depend on. The allowed map is in that file. Notably `render` may depend only on `core, math, rhi, assets` (not `platform`, not `rhi_vulkan`); `rhi_vulkan` on `core, math, rhi`. New directories under `engine/` must be registered there.
- **Tests:** doctest (vendored). Each module has `tests/` and registers them via `spes_add_module_tests()`. GPU tests skip themselves when no Vulkan device exists, unless `SPES_REQUIRE_GPU=1` (CI sets it and installs a software driver), in which case a missing device is a failure.
- **Dependencies:** permissive licenses only; vendored or fetched with an exact version + hash; documented in `third_party/README.md`. Do not add a dependency unless it is clearly needed.
- **Versioning/commits** (`docs/versioning.md`): `0.MINOR.PATCH`; `1.0.0` is reserved for the first release. Bump `project(SpesEngine VERSION x.y.z)` in the root `CMakeLists.txt`. The commit title is the version (e.g. `v0.6.0`); the description is a few lines: `Added ...` and `Fixed ...` paragraphs (see the examples in `docs/versioning.md`). Commits carry a `Signed-off-by:` line (DCO).
- **Docs:** update the relevant `docs/*.md`, and tick the roadmap boxes in `README.md` (Milestone 1, Phase B).

## 3. How to build and verify (do all of this before delivering)

Linux packages for a clean machine (Ubuntu/Debian names):

```
sudo apt install build-essential cmake ninja-build git clang clang-tidy \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxtst-dev \
  libwayland-dev libxkbcommon-dev libegl-dev libgl-dev \
  mesa-vulkan-drivers libvulkan1 vulkan-validationlayers xvfb xauth
pip install clang-format==23.1.8
```

Presets: `linux-gcc-debug`, `linux-gcc-release`, `linux-clang-debug`, `linux-clang-release`, `linux-gcc-asan` (ASan+UBSan), `linux-gcc-tsan`, and `windows-msvc`. For each:

```
cmake --preset <preset> -DSPES_WARNINGS_AS_ERRORS=ON
cmake --build --preset <preset>
SPES_REQUIRE_GPU=1 ctest --preset <preset>
```

Also run: `python3 tools/check_layering.py`, the `clang-format` dry run, and `clang-tidy -p build/linux-clang-debug --warnings-as-errors='*' <files>` on every `.cpp` under `engine/`.

The first configure downloads SDL3 and the Slang compiler (hash-verified). The GPU tests run on **Mesa lavapipe**, a software Vulkan driver, with the Khronos validation layer enabled: **validation errors must be zero** (`Device::diagnosticErrorCount()`; tests assert it). Samples run headlessly with `xvfb-run -a <exe> --frames=90 --validation`. To look at output, run a sample in `xvfb-run`, capture with `xwd -root -silent`, and convert to PNG (a ~20-line Python parser, or ImageMagick).

You cannot test Windows/MSVC or a real GPU from Linux. Write portable code, avoid platform assumptions, and state in your delivery what was not tested.

**Delivery format:** a zip containing only the new and changed files (paths relative to the repo root), plus the commit title and description. Verify the zip by applying it to a clean copy of the previous release, building, and running the tests.

## 4. Lessons already learned (avoid these traps)

1. **Vulkan structs:** `VkFoo info{VK_STRUCTURE_TYPE_X};` triggers `-Wmissing-field-initializers` under `-Werror`. Use the `makeInfo<VkFoo>(VK_STRUCTURE_TYPE_X)` helper in `engine/rhi_vulkan/src/vulkan_internal.h`.
2. **Platform headers leak macros.** X11 defines `None`, `Always`, `Bool`, ...; Windows headers define `min`/`max`. Window-system code lives only in `engine/rhi_vulkan/src/vulkan_surface.cpp`, which includes RHI headers first. Do not include `volk.h`/`vulkan.h` with platform macros anywhere else.
3. **clang-tidy `bugprone-unchecked-optional-access`:** check `std::optional` in the same function that dereferences it (see `handle_pool.h`).
4. **GCC release:** `strncpy` into a fixed buffer triggers `-Wstringop-truncation`; use `snprintf`.
5. **Sanitizers + software GPU:** LeakSanitizer reports leaks from the software driver's threads; GPU test targets and the sample smoke test set `ASAN_OPTIONS=detect_leaks=0` through `set_tests_properties`. UBSan's `vptr` check is disabled because the engine builds without RTTI. Keep both.
6. **Flag enums** use the `EnableFlags<T>` trait in `rhi/types.h` (no macros). Enum underlying types should be as small as fits (`u8`).
7. **Frames in flight:** keep one command list per frame slot and index it with `Device::frameSlot()`. `endFrame()` moves the backbuffer to `Present`; do not call `end()` on that list yourself.
8. **State tracking:** if you add new ways to change a resource's state, record them in the command list's undo log so a discarded list rolls them back (`VulkanCommandList::m_undo`).
9. **Test helpers:** `GpuFixture` and `require()` in `engine/rhi_vulkan/tests/test_vulkan_device.cpp` show the skip-without-GPU pattern, and how to read pixels back from a texture.
10. **Shaders:** `SV_VertexID` makes Slang emit `DrawParameters`; the device already enables `shaderDrawParameters`. Entry point names are preserved in the SPIR-V.
11. **`clang-format` also reformats `switch`** case labels per `.clang-format`; just run the tool instead of hand-formatting.

---

# 5. Release v0.6.0: render graph v1

## Goal

A small **render graph**: passes declare which resources they read and write, and the graph decides execution, culls unused work, inserts the resource-state transitions, and manages transient textures. Interactive rendering code should stop calling `transition()` by hand.

## Scope

New module **`engine/render`** (library `spes::render`, depends on `spes::core`, `spes::math`, `spes::rhi` only). Register it in `engine/CMakeLists.txt` (it is already in the layering map).

### Required behavior

1. **Resources.** Typed graph resource ids (`GraphTexture`, `GraphBuffer`, distinct types like the RHI handles).
   - `importTexture(name, rhi::TextureHandle, finalState)` and `importBuffer(name, rhi::BufferHandle, finalState)` for resources the caller owns (the swapchain backbuffer, readback buffers). `finalState` is the state the graph leaves them in at the end (for the backbuffer use `RenderTarget`, because `endFrame()` does the `Present` transition).
   - `createTexture(name, rhi::TextureDesc)` for **transient** textures owned by the graph.
2. **Passes.** `addPass(name, setup, execute)`: the setup callback declares accesses through a builder (`read(res, state)`, `write(res, state)`, `readWrite`, `markSideEffect()` for passes that must never be culled). The execute callback receives a context with the `rhi::CommandList&` and `texture(GraphTexture)`/`buffer(GraphBuffer)` accessors that return the real RHI handles. Default states: `read` = `ShaderRead`, `write` = `RenderTarget` (depth: pass `DepthWrite` / `DepthRead` explicitly).
3. **Compile step.** `compile()` returns `Result<void>`:
   - Validates: reading a transient that no earlier pass writes is an error; accessing an invalid or foreign id is an error; a resource used in two incompatible ways in one pass is an error.
   - **Culls** passes whose outputs are never used: a pass survives if it is marked as a side effect, or writes an imported resource, or writes something a surviving pass reads. Transient textures not used by surviving passes are never allocated.
   - Execution order is declaration order (v1 does not reorder), but dependencies are validated against it.
   - Computes each transient's **lifetime** (first and last surviving pass using it).
4. **Transient resources.** Textures are allocated when the graph executes and recycled: a pool keyed by (width, height, format, usage). Within one frame, transients with identical descriptions and non-overlapping lifetimes **reuse the same texture**. Across frames, pooled textures are reused; entries unused for 3 frames are destroyed (so a window resize frees the old sizes). Real memory aliasing is explicitly *not* required.
5. **Execution.** `execute(CommandList&)` runs the surviving passes in order. Before each pass it calls `commands.transition(...)` for every declared access (the RHI skips redundant ones), and after the last pass it transitions imported resources to their `finalState`. Execute callbacks call `commands.beginRendering()` etc. themselves.
6. **No steady-state heap allocation if you can avoid it:** per-frame data (pass records, closures) in a per-frame `LinearAllocator`/pmr arena that is reset every frame. If you store callbacks in `std::function`, document why; prefer a small arena-backed callable type.
7. **Debug output:** `RenderGraph::dump()` (or similar) writes a readable description: passes in order, which were culled and why, each resource's lifetime, and the transitions per pass. Tests use it, and it goes in the docs.
8. **Frame usage:** `beginFrame()` resets declarations (keeps the pool); then add passes, `compile()`, `execute()`.

### API sketch (adjust as you see fit, but keep it small and documented)

```cpp
RenderGraph graph(device);
graph.beginFrame();
GraphTexture backbuffer = graph.importTexture("backbuffer", bb, rhi::ResourceState::RenderTarget);
graph.addPass("triangle",
    [&](PassBuilder& pass) { pass.write(backbuffer); },
    [&](PassContext& context) {
        rhi::RenderPassDesc desc; /* ... */
        context.commands.beginRendering(desc);
        /* bind pipeline, draw */
        context.commands.endRendering();
    });
if (Result<void> r = graph.compile(); !r) { /* log */ }
graph.execute(commands);
```

### Tests (all required)

- **No GPU needed:** write a `RecordingCommandList` test double that implements `rhi::CommandList` and logs calls, so compile/transition logic is tested on any machine. Cover: declaration order, culling (unused pass, transitively unused pass, side-effect pass kept), validation errors, lifetimes, transient reuse within a frame, transitions emitted per pass and the final transitions, pool trimming after 3 unused frames, and `dump()` output for a small graph.
- **GPU test (lavapipe):** a two-pass graph: pass 1 renders the triangle shader into a *transient* RGBA8 texture; pass 2 copies it into an imported readback buffer. Read the pixels back and verify them (corner = clear color, near the top vertex red-dominant, as in `test_vulkan_device.cpp`). Validation errors must be zero.
- A resize-style test: run the graph with one size, then another, and check the pool released the old textures after 3 frames.

### Sample

Port `samples/triangle` to use the render graph (backbuffer imported each frame, one pass). The smoke test must still pass, including the mid-run window resize.

### Docs and housekeeping

`docs/render-graph.md` (concepts, API, the `dump()` format, limitations), update `docs/rhi.md` where it mentions manual transitions, tick "Render graph v1" in the README, bump the version to **0.6.0**.

### Out of scope for 0.6.0

Pass reordering, real memory aliasing, async compute, multi-threaded recording, buffer transients (imported buffers only), automatic MSAA resolve.

---

# 6. Release v0.7.0: textured mesh, depth, and camera

## Goal

A spinning **textured cube with depth testing**, lit by one directional light, seen through a **fly camera**, rendered through the render graph. This finishes Phase B.

## Required work, in dependency order

### A. RHI: samplers and texture sampling

Choose **bindless** (the README's stated direction): one global descriptor set with unsized arrays of sampled textures and samplers (Vulkan 1.2 descriptor indexing).
- **Verified facts** (on lavapipe; real drivers on desktop are similar): `runtimeDescriptorArray`, `descriptorBindingPartiallyBound`, `descriptorBindingSampledImageUpdateAfterBind`, and `shaderSampledImageArrayNonUniformIndexing` are supported. Slang compiles this shape (tested):
  ```slang
  [[vk::binding(0, 0)]] Texture2D g_textures[];
  [[vk::binding(1, 0)]] SamplerState g_samplers[];
  // ... g_textures[NonUniformResourceIndex(index)].Sample(g_samplers[NonUniformResourceIndex(samplerIndex)], uv)
  ```
  (It emits `RuntimeDescriptorArray` and `SampledImageArrayNonUniformIndexing`. Newer Slang also offers `DescriptorHandle<T>`; you may use it if it works cleanly.)
- Device selection must require these features; add them to the feature chain in `vulkan_device.cpp` (they are core in Vulkan 1.2, in `VkPhysicalDeviceVulkan12Features`).
- API additions (RHI): `SamplerDesc` (min/mag/mip filter, address mode U/V, max anisotropy, optional LOD range), `SamplerHandle` + `createSampler`/`destroySampler`, and `u32 Device::bindlessIndex(TextureHandle)` / `bindlessIndex(SamplerHandle)`. A texture with `TextureUsage::Sampled` gets a slot in the global array when created and releases it when destroyed (respect deferred destruction: do not reuse a slot while frames in flight may still read it). The pipeline layout gains the global set at set 0; bind it once per command list or per pipeline bind.
- Sampled textures must be in `ResourceState::ShaderRead` when drawn.
- If bindless turns out not to work, fall back to per-draw descriptor sets and write down why in `docs/rhi.md`.

### B. RHI: mipmaps and uploads

- `TextureDesc::mipLevels` (default 1) and a helper to compute the full mip count.
- `CommandList::generateMips(TextureHandle)` using `vkCmdBlitImage` (verify the format supports linear blits; fail with an error if not). Keep whole-texture state tracking: the function manages the per-mip layouts internally and leaves the texture in the state you document.
- `copyBufferToTexture` must still work for level 0 (extend with a mip level parameter only if you need it).

### C. Depth buffer

- `D32Float` depth through the render graph: a transient depth texture matching the backbuffer size, state `DepthWrite`, clear depth `0.0`, pipeline `depthTest = true`, `depthWrite = true`, `depthCompare = GreaterEqual` (reverse-Z).
- Tests must prove depth works (see below).

### D. Mesh and upload helpers (module `render`)

- `Vertex { Vec3 position; Vec3 normal; Vec2 uv; }` (32 bytes) and a matching vertex layout description.
- CPU-side `MeshData` (vertices + 32-bit indices, in `std::pmr` vectors) and generators: `createCubeMeshData()` (24 vertices, 36 indices, per-face normals and UVs) and `createPlaneMeshData(...)`.
- GPU `Mesh` (vertex buffer, index buffer, index count) and an **upload helper**: create `GpuOnly` buffers/textures from CPU data through a staging `Upload` buffer and a blocking `submit()`. This is for load time; document that.
- Procedural **checkerboard** texture generator (e.g. 256x256 RGBA8, sRGB format, with mipmaps) so no image-file loading is needed yet (glTF/image import is Phase C).
- CPU unit tests: cube counts, unit-length normals, UVs within [0,1], and **winding**: for every triangle the geometric normal (from the vertices, counter-clockwise) points the same way as the stored normal, so back-face culling is correct.

### E. Camera (module `render`, pure math)

`Camera` with position, yaw, pitch, vertical FOV, near plane; functions for the view matrix (`lookAt`), projection (`perspectiveReverseZ`), and forward/right vectors. Tests: a known world point projects to the expected NDC position; points at the near plane map to depth 1 and far points toward 0; yaw/pitch produce the expected forward vector. (`render` must not depend on `platform`, so the **fly controller** lives in the sample, using `InputState`.)

### F. Shader and pipeline

`samples/cube/shaders/mesh.slang`: vertex stage transforms by a model-view-projection matrix and passes uv/normal; fragment samples the bound texture by bindless index and applies simple Lambert lighting with a fixed directional light. Per-draw constants go through **push constants** (guaranteed minimum 128 bytes; `kMaxPushConstantBytes` is 128): e.g. a 64-byte MVP, the model's 3x3 normal rotation packed compactly, and the texture/sampler indices. If it does not fit, compute lighting in view space or send a smaller set, or add a buffer-device-address constants pointer (supported by the device) and document the choice.

### G. Sample and tests

- `samples/cube`: spinning textured cube, depth, fly camera, resize-safe (the depth texture follows the backbuffer size through the graph). Controls: WASD move, hold the right mouse button and drag to look (the platform layer has mouse deltas but no relative-mouse mode yet; add one to `engine/platform` only if you need it, with tests), Esc quits. Mouse look must not drift when the window loses focus.
- `--frames=N` runs a deterministic orbiting camera (no input), resizes the window halfway, and exits; plus `--screenshot=PATH` writing a PPM of the final frame (the backbuffer supports `CopySource`).
- Register a smoke test like `samples/triangle` (xvfb, exit code 77 = skip, `ASAN_OPTIONS=detect_leaks=0`).
- **GPU tests (lavapipe):** render the cube offscreen with a fixed camera into a transient RGBA8 target + depth, read back, and assert: the background pixel equals the clear color; a pixel on a known cube face equals the expected lit checker color (within a tolerance); and with **two overlapping quads drawn in both orders**, the nearer one always wins (this proves reverse-Z depth). Also test sampling with mips (a minified checkerboard approaches the average color). Validation errors zero.

### H. Docs and housekeeping

Update `docs/rhi.md` (samplers, bindless, mips), `docs/render-graph.md` (depth usage), a short `docs/rendering.md` if useful, tick the Phase B items in the README, bump the version to **0.7.0**, and add any new third-party items to `third_party/README.md` (none expected).

### Out of scope for 0.7.0

glTF/image loading and an asset database (Phase C), PBR/IBL/shadows (Phase D), MSAA, multiple queues, async uploads, the Metal backend, uniform-buffer abstractions beyond what you need.

---

## 7. Definition of done (each release)

- Clean build and **all tests pass** in all presets: GCC and Clang Debug/Release, ASan+UBSan, TSan, with `SPES_REQUIRE_GPU=1` so GPU tests really run; **zero validation errors**.
- Format, layering, and clang-tidy checks pass.
- Docs, README roadmap, and version updated.
- Delivered as a zip of changed/new files + commit title and description, verified by applying it to a clean copy of the previous release.
- The delivery message lists what was *not* verified (Windows/MSVC, real GPUs, Wayland) and any deviations from this brief with the reason.
