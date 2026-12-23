# Handoff: Spes Engine v0.7.0 (textured mesh, depth, camera)

You are taking over development of **Spes Engine**, an open-source (Apache-2.0), cross-platform C++20 game engine aiming at UE5-class realistic rendering without UE's weight. This brief says what exists, which rules the repo enforces, what to build, and how much verification is expected. Read all of it first.

**Usage budget matters.** The previous release consumed most of the owner's usage limit because of excessive testing. Follow the **lean verification policy in section 3**; it overrides any urge to be exhaustive.

---

## 1. Where the project stands (v0.6.0)

| Module | Contents |
|---|---|
| `engine/core` | logging, assertions, `Result<T>`/`Error`, allocators (`Allocator`, `LinearAllocator`, `defaultAllocator()`, `AllocatorResource` for `std::pmr`), hashing, strings, job system |
| `engine/math` | `Vec2/3/4`, `Mat3/4`, `Quat`, `lookAt`, `perspectiveReverseZ` |
| `engine/platform` | SDL3 window, input (`Event`, `InputState` with mouse deltas, no relative-mouse mode yet), monotonic clock, `Window::pixelWidth/Height`, `Window::nativeHandle()` |
| `engine/rhi` | API-agnostic `Device` / `CommandList`, generational handles, `ResourceState`, pipeline/pass descriptors, swapchain + frame loop (`beginFrame`/`endFrame`, `frameSlot()`), `HandlePool` |
| `engine/rhi_vulkan` | Vulkan 1.3 backend (namespace **`spes::rhi_vulkan`**, e.g. `rhi_vulkan::createVulkanDevice`), dynamic rendering, synchronization2, deferred destruction. Vulkan headers, volk and VMA are **fetched at configure time with pinned hashes** (not vendored) |
| `engine/render` | **render graph**: imported/transient resources, culling, automatic transitions, transient texture pool, `dump()`; `ArenaFunction` |
| `engine/shader` + `tools/shaderc` | Slang compile/cache/minimal reflection/hot-reload building block (not yet wired into the renderer) |
| `samples/triangle` | window + swapchain + render graph + triangle (`--frames=N --validation --dump-graph`), with a smoke test |
| `tests/gpu` | GPU integration tests that combine modules (render graph on a real device); `gpu_test_support.h` has the shared fixture and helpers |

**Read first:** `README.md` (conventions, roadmap), `docs/rhi.md`, `docs/render-graph.md`, `docs/core-conventions.md`, `docs/shaders.md`, `docs/versioning.md`, `third_party/README.md`.

Key conventions:
- Right-handed, Y-up, camera looks down -Z. Column-major matrices, column vectors (`M * v`). **Reverse-Z with an infinite far plane:** depth 1 = near, 0 = far, clear depth 0, depth compare `GreaterEqual`. Vulkan clip space has +Y down; `perspectiveReverseZ` already flips Y. Front faces are counter-clockwise as seen by the viewer.
- Shaders are Slang, compiled to SPIR-V at build time with `spes_compile_slang()`. Entry points `vsMain` / `fsMain` (attribute-driven, one file).
- The RHI tracks each resource's `ResourceState`; the **render graph** emits transitions. Rendering code should not call `transition()` by hand. Command lists must be submitted in the order recorded; a list with recording errors is rolled back and never runs.
- Frame loop: one command list per frame slot (`device.frameSlot()`); `endFrame()` moves the backbuffer to `Present` itself (the graph imports the backbuffer with final state `RenderTarget`).
- Render graph quick reference: `graph.beginFrame()`, `importTexture(name, handle, finalState)`, `createTexture(name, desc)` (transient), `addPass(name, setup, execute)` where setup calls `pass.read/write/readWrite(resource, state)` and execute uses `context.commands`, `context.texture(id)`. Then `compile()`, `execute(commands)`. Depth is a transient texture written with `ResourceState::DepthWrite`.

## 2. Rules the repository enforces (CI fails otherwise)

- **Language/style:** C++20, **no exceptions, no RTTI** in engine code (tests may use them). Recoverable errors: `Result<T>`; programming errors: `SPES_ASSERT`. Naming: `PascalCase` types, `camelCase` functions/variables, `m_` members, `kPascalCase` constants, `snake_case` files, namespace per module (`spes`, `spes::rhi`, ...).
- **Memory:** no raw `new`/`delete`/`malloc` in engine code; use engine `Allocator`s and `std::pmr` containers (`docs/core-conventions.md`).
- **Formatting:** `clang-format` **23.1.8** (`pip install clang-format==23.1.8`). Run it on files you touch; CI dry-runs the whole tree.
- **clang-tidy:** `.clang-tidy`, warnings as errors, over `engine/**/*.cpp`.
- **Warnings:** `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion` (+ MSVC `/W4`), and CI adds `-Werror`.
- **Layering:** `tools/check_layering.py` fails if a module includes a header from a module it may not depend on (map in that file). `render` must not depend on `platform` or `rhi_vulkan`; `rhi_vulkan` only on `core, math, rhi`. Tests under `engine/` are scanned too; cross-module GPU tests go in `tests/gpu`.
- **Tests:** doctest (vendored). GPU tests skip without a device unless `SPES_REQUIRE_GPU=1` (CI sets it).
- **Dependencies:** permissive licenses, exact versions + hashes, documented in `third_party/README.md`. Don't add one unless clearly needed.
- **Versioning/commits** (`docs/versioning.md`): bump `project(SpesEngine VERSION ...)` to **0.7.0** in the root `CMakeLists.txt`. Commit title is the version (`v0.7.0`); the description has an `Added ...` and a `Fixed ...` paragraph. Commits carry `Signed-off-by:`.
- **Docs:** update the relevant `docs/*.md` and tick the roadmap boxes in `README.md` (Phase B).

## 3. Verification: LEAN policy (important)

Local verification is a quick sanity check; **GitHub Actions is the real test matrix** (GCC, Clang, ASan/UBSan, TSan, MSVC). Do this and only this:

1. **One** configuration: `linux-gcc-debug` with `-DSPES_WARNINGS_AS_ERRORS=ON`. Build, then run `ctest` for the modules you touched plus the sample smoke test, with `SPES_REQUIRE_GPU=1`. Keep output quiet (filter to errors and the summary line).
2. Run `clang-format` on the files you touched and `python3 tools/check_layering.py` (both are cheap). Run `clang-tidy` only on the `.cpp` files you added or changed.
3. Your GPU code must produce **zero validation errors** (tests assert `Device::diagnosticErrorCount() == 0`).
4. **Do not:** run the full compiler/sanitizer matrix, loop tests to hunt flakes, rebuild the package from scratch to prove it, take screenshots beyond **one** visual check of the final sample, or read large files in full when a `grep` will do.
5. If CI later reports a failure, the owner will paste the log: fix only what it shows.
6. **Write fewer, sharper tests** (listed below). No exhaustive suites.

The GPU tests run on Mesa lavapipe (software Vulkan, installed via `mesa-vulkan-drivers libvulkan1 vulkan-validationlayers`); samples run headlessly with `xvfb-run -a`. Linux build packages: see `README.md`. You cannot test Windows/MSVC, Wayland, or real GPUs; write portable code and say what you did not verify.

**Delivery:** a zip with only new/changed files (paths relative to the repo root), the list of files to delete (a zip cannot express deletions), and the commit title + description.

## 4. Lessons already learned (avoid these traps)

1. **Vulkan structs:** `VkFoo info{VK_STRUCTURE_TYPE_X};` triggers `-Wmissing-field-initializers` under `-Werror`; use `makeInfo<VkFoo>(...)` from `engine/rhi_vulkan/src/vulkan_internal.h`.
2. **Platform headers leak macros** (X11 `None`, `Always`; Windows `min`/`max`). Window-system code lives only in `vulkan_surface.cpp`. Don't include `volk.h` with platform macros elsewhere.
3. **clang-tidy `bugprone-unchecked-optional-access`:** check `std::optional` in the same function that dereferences it.
4. **GCC release:** ignored `warn_unused_result` functions (`write`, ...) fail the build; `strncpy` into fixed buffers triggers `-Wstringop-truncation` (use `snprintf`).
5. **Sanitizers + software GPU:** GPU tests set `ASAN_OPTIONS=detect_leaks=0` and `TSAN_OPTIONS=suppressions=tests/tsan.supp` through `set_tests_properties`; copy that for new GPU test targets. UBSan's `vptr` check is off because the engine has no RTTI.
6. **Flag enums** use `EnableFlags<T>` in `rhi/types.h` (no macros); enum underlying types as small as fits.
7. **State tracking:** if you add new ways to change a resource's state in the Vulkan command list, record them in its undo log (`m_undo`).
8. **Slang** is provisioned by `cmake/SpesSlang.cmake` (`SPES_SLANGC` override). `SV_VertexID` needs `shaderDrawParameters` (already enabled). Bindless arrays compile (see below).
9. **`clang-format`** reformats `switch` labels per `.clang-format`; just run it.
10. Before using any function in the repo, read its header: another contributor changed some APIs (for example `HandlePool::add` is variadic and `remove` returns `bool`).

---

# 5. Release v0.7.0: textured mesh, depth, and camera

## Goal

A spinning **textured cube with depth testing**, lit by one directional light, viewed through a **fly camera**, drawn through the render graph. This finishes Phase B.

## Work items, in dependency order

### A. RHI: samplers and texture sampling

Choose **bindless**: one global descriptor set with unsized arrays of sampled textures and samplers (Vulkan 1.2 descriptor indexing).
- **Verified:** lavapipe supports `runtimeDescriptorArray`, `descriptorBindingPartiallyBound`, `descriptorBindingSampledImageUpdateAfterBind`, `shaderSampledImageArrayNonUniformIndexing`. Slang compiles this shape (tested):
  ```slang
  [[vk::binding(0, 0)]] Texture2D g_textures[];
  [[vk::binding(1, 0)]] SamplerState g_samplers[];
  // g_textures[NonUniformResourceIndex(i)].Sample(g_samplers[NonUniformResourceIndex(s)], uv)
  ```
  (Slang's `DescriptorHandle<T>` is an alternative if it works cleanly.)
- Device selection must require these features (they are in `VkPhysicalDeviceVulkan12Features`).
- API: `SamplerDesc` (filters, address mode, max anisotropy), `SamplerHandle` with `createSampler`/`destroySampler`, and `u32 Device::bindlessIndex(TextureHandle)` / `bindlessIndex(SamplerHandle)`. A texture with `TextureUsage::Sampled` gets a slot in the global array when created and gives it back when destroyed (respect deferred destruction: don't reuse a slot while in-flight frames may read it). The pipeline layout gains the global set at set 0.
- Sampled textures must be in `ResourceState::ShaderRead` when drawn (the graph's `read()` default).
- If bindless doesn't work, fall back to per-draw descriptor sets and document why in `docs/rhi.md`.

### B. RHI: mipmaps

- `TextureDesc::mipLevels` (default 1) plus a helper for the full mip count.
- `CommandList::generateMips(TextureHandle)` using `vkCmdBlitImage` (fail with an error if the format can't be linearly blitted). Keep whole-texture state tracking; manage per-mip layouts internally and document the state left behind.

### C. Depth

`D32Float` depth through the render graph: a transient depth texture matching the backbuffer, state `DepthWrite`, clear depth `0.0`, pipeline `depthTest = true`, `depthWrite = true`, `depthCompare = GreaterEqual`.

### D. Mesh and uploads (module `render`)

- `Vertex { Vec3 position; Vec3 normal; Vec2 uv; }` (32 bytes) with its vertex layout.
- CPU `MeshData` (vertices + 32-bit indices, `std::pmr` vectors) with `createCubeMeshData()` (24 vertices, 36 indices, per-face normals/UVs) and `createPlaneMeshData(...)`.
- GPU `Mesh` (vertex/index buffers, index count) and an **upload helper**: create `GpuOnly` buffers/textures from CPU data through a staging `Upload` buffer and a blocking `submit()` (load-time only; document it).
- A procedural **checkerboard** texture generator (e.g. 256x256 RGBA8 sRGB with mips). Image-file loading is Phase C, not now.

### E. Camera (module `render`, pure math)

`Camera` (position, yaw, pitch, vertical FOV, near plane) with view matrix (`lookAt`), projection (`perspectiveReverseZ`), forward/right vectors. `render` must not depend on `platform`, so the **fly controller** lives in the sample (using `InputState`).

### F. Shader and pipeline

`samples/cube/shaders/mesh.slang`: transform by an MVP matrix, pass uv/normal, sample the texture by bindless index, apply Lambert lighting with a fixed directional light. Per-draw constants go through **push constants** (`kMaxPushConstantBytes` is 128): e.g. a 64-byte MVP, a compact normal rotation, texture/sampler indices. If it doesn't fit, simplify (e.g. light in view space) or use a buffer-device-address pointer, and document the choice.

### G. Sample

`samples/cube`: spinning textured cube, depth, fly camera, resize-safe (the depth transient follows the backbuffer size via the graph). Controls: WASD move, hold the right mouse button and drag to look (add a relative-mouse mode to `engine/platform` only if needed, with a small test), Esc quits. `--frames=N` runs a deterministic orbiting camera (no input), resizes the window halfway, and exits; register a smoke test like `samples/triangle` (xvfb, exit code 77 = skip, same `ASAN_OPTIONS`/`TSAN_OPTIONS` env).

### H. Tests (keep this set small)

1. **CPU, `render`:** cube geometry (counts, unit normals, UVs in [0,1], and **winding**: each triangle's geometric normal agrees with the stored normal) and camera math (a known point projects to the expected NDC; near plane maps to depth 1, far points toward 0).
2. **One GPU test file in `tests/gpu`:** render the cube offscreen with a fixed camera through the graph (transient color + depth), read back, and assert: background pixel = clear color; a pixel on a known cube face ≈ the expected lit checker color; with **two overlapping quads drawn in both orders, the nearer one always wins** (proves reverse-Z depth). Add one mip check (a minified checkerboard approaches its average color). Zero validation errors.
3. The sample smoke test.

### I. Docs and housekeeping

Update `docs/rhi.md` (samplers, bindless, mips) and `docs/render-graph.md` (depth usage), tick the Phase B items in `README.md`, bump the version to 0.7.0, and add any new third-party items to `third_party/README.md` (none expected).

### Out of scope

glTF/image loading and an asset database (Phase C), PBR/IBL/shadows (Phase D), MSAA, multiple queues, async uploads, the Metal backend.

## Definition of done

- Quick local check passes (section 3), GPU code has zero validation errors, files you touched are formatted and tidy-clean.
- Docs, README roadmap, and version updated.
- Delivered as a zip of new/changed files, the list of files to delete, and the commit title + description.
- The delivery message states what was **not** verified (Windows/MSVC, Wayland, real GPUs, the full compiler/sanitizer matrix left to CI) and any deviation from this brief with the reason.
