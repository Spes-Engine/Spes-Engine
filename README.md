# Spes Engine

> *Spes* (Latin): hope.

**Spes Engine** is an open-source, cross-platform game engine focused on realistic real-time graphics, fast iteration, and freedom for developers to choose their own language and workflow.

**Status: pre-alpha foundation (v0.15.7).** The `core` and `math` libraries, the job system, the platform layer (SDL3 window, input, filesystem, timing), the Vulkan RHI, the render graph, the glTF importer and content-addressed asset database exist and are tested on Windows and Linux; Android builds through the Vulkan backend and SDL3, with the cube sample packaged as an APK in CI (on-device behavior untested unless the owner tested it). `samples/cube` renders a lit, textured cube with depth testing and a fly camera (fixed orbit camera on Android), `samples/model` renders an imported glTF model, and `samples/pbr` renders PBR materials under image-based lighting with cascaded sun shadows, bloom, HDR tonemapping and FXAA. This document describes where the project is headed and the decisions already made.

---

## Why Spes?

High-fidelity real-time rendering is currently dominated by a single engine. That gives developers few realistic alternatives and little leverage when the engine's direction changes. Spes aims to be an open, community-governed option for projects that want UE5-class visuals without the weight and lock-in.

### Design goals

| Problem we want to solve | Our approach |
|---|---|
| Slow builds and iteration | First-class C++ hot reload, modular compilation, strict include hygiene, persistent shader caching |
| Huge install and project sizes | Modular install, content-addressed and deduplicated asset cache |
| Thin or outdated documentation | Documentation is part of "done" for every public feature |
| Features stuck in "experimental" forever | A feature is either stable or it is not shipped in a release |
| Priorities driven by a single flagship game | General-purpose by design |
| Binary, hard-to-diff visual scripting | Text-based, diffable graph format that serializes to readable files |
| GC and object-model surprises | Explicit, simple ownership model with a data-oriented (ECS-style) core |
| Heavy baseline rendering cost | Scalable rendering tiers; expensive features are optional, not mandatory |
| Second-class Linux support | Linux is a primary platform |

### Non-goals (for now)

- Matching every feature of existing commercial engines
- Console and iOS support in the first milestones
- Building our own physics, audio, or UI libraries when permissively licensed ones exist

---

## Key decisions

| Area | Decision |
|---|---|
| Engine language | C++ (C++20 or newer) |
| User-facing languages | C++, Rust, C#, and a visual scripting system |
| Language bindings | Stable **C API** with generated bindings for each language |
| Rendering target | Hybrid UE5-class pipeline, optimized to be lighter |
| Graphics APIs | Vulkan (Windows, Linux, Android), Metal (macOS, later iOS), thin RHI for additional backends |
| Shaders | Slang as the single shader source language |
| Math | Small in-house, SIMD-aware math library |
| Platforms | Windows, Linux, macOS, Android; consoles and iOS later |
| License | Apache-2.0 |
| Contributions | Developer Certificate of Origin (DCO) sign-off |
| Consoles | Backends live in private modules, outside this public repository |

---

## Architecture overview

```
Game / Editor
   │
Render Graph        frame description: passes, resources, dependencies
   │
Renderer features   culling, shadows, GI, post-processing, materials
   │
RHI                 thin, API-agnostic interface
   │
Vulkan │ Metal │ (D3D12 later) │ (private console backends)
```

### Rendering principles

- **Thin RHI**: buffers, textures, pipelines, command lists, synchronization. Small enough that a new backend is realistic to write.
- **Render graph**: passes declare their reads and writes; the graph handles barriers, transient memory aliasing, and pass culling.
- **Bindless resources** where supported, to simplify materials and GPU-driven rendering.
- **Visibility-buffer shading** and clustered light culling as the default path, introduced after the simple Milestone 1 path.
- **Global illumination ladder**, so low-end and high-end targets share one scene representation:

| Tier | Technique | Target |
|---|---|---|
| 0 | Baked lightmaps and probes | Low-end mobile |
| 1 | Dynamic probe GI plus screen-space effects | Mid-range desktop, Mac, high-end Android |
| 2 | Probes plus hardware ray tracing for reflections and shadows | Modern desktop GPUs |
| 3 | Full path-traced mode | High-end and cinematic use |

### Math conventions

- Right-handed coordinates, Y up, the camera looks down -Z
- Column-major matrix storage, column vectors (`result = M * v`), so `A * B` applies `B` first
- Reverse-Z infinite-far projection in Vulkan clip space (depth 1 at the near plane, +Y down in clip space)
- Angles in radians, `f32` only for now
- SSE2 fast paths where available, with a scalar fallback (`SPES_MATH_FORCE_SCALAR` disables SIMD)

### Planned repository layout

```
engine/
  core/         logging, assertions, memory, containers, job system
  math/
  platform/     window, input, filesystem, time (SDL3 backend)
  rhi/          API-agnostic interface only
  rhi_vulkan/   Vulkan backend
  render/       render graph, renderer features, materials
  assets/       importers, asset database, binary formats
  scene/        ECS, transforms, components
  runtime/      module loading, hot reload, main loop
  capi/         stable C API (bindings are generated from this)
editor/
bindings/       rust/, csharp/
tools/          asset importer CLI, shader compiler CLI
third_party/    pinned, vendored, permissively licensed dependencies
samples/
tests/
docs/
cmake/
```

### Architecture rules

1. Dependencies point downward only: `core` ← `math` ← `platform` / `rhi` ← `render` / `assets` / `scene` ← `runtime` ← `editor`. Violations fail CI.
2. Each module is a library with public headers in `include/<module>/` and private code in `src/`.
3. The RHI interface contains no backend-specific types.
4. Bindings depend only on the C API, never on C++ headers.
5. Third-party code is pinned to exact versions, and every dependency must be permissively licensed.

---

## Roadmap

### Milestone 0: Planning

- [x] Core language, scripting approach, license, platforms
- [x] Renderer scope and shader language
- [x] Repository structure and architecture rules
- [x] Project name
- [x] Reserve GitHub organization (repository is live); domains and package names still open
- [ ] Naming and code-style conventions finalized
- [x] `CONTRIBUTING.md` with the DCO process

### Milestone 1: Walkable lit scene with hot-reloaded gameplay *(complete)*

**Targets:** Windows and Linux.
**Success criterion:** open a scene, walk around it, edit C++ gameplay code, and see the change applied in about a second or two without restarting.

**Phase A: Foundation**
- [x] Repository layout, CMake presets, CI for Windows and Linux (MSVC, Clang, GCC)
- [x] Core: logging, assertions, error handling, allocators, string and hash utilities
- [x] Math library with tests
- [x] Job system (work-stealing thread pool)
- [x] Platform layer: window, input, filesystem, timing (SDL3)

**Phase B: Rendering base**
- [x] RHI interface and Vulkan backend: device, buffers, textures, shaders, pipelines, command lists (headless)
- [x] Swapchain and presentation: native window handles, frames in flight, resizing, deferred destruction, triangle sample
- [x] Slang integration: shaders compiled to SPIR-V at build time
- [ ] Shader reflection and hot reload (deferred to Milestone 2/3; `engine/shader` has compile, cache, minimal reflection and a hot-reload building block, see `docs/shaders.md`)
- [x] Render graph v1: imported and transient resources, culling, automatic transitions, transient texture pool (see `docs/render-graph.md`)
- [x] Triangle → textured mesh → camera (bindless samplers/textures, mipmaps, reverse-Z depth, fly camera, `samples/cube`)

**Phase C: Content**
- [x] glTF importer into an internal binary format (see `docs/assets.md`)
- [x] Asset database: content-addressed storage and dependency graph

**Phase D: Look**
- [x] PBR materials and image-based lighting (glTF metallic-roughness, IBL, `samples/pbr`)
- [x] HDR pipeline and tonemapping (ACES, Reinhard, exposure; see `docs/rendering.md`)
- [x] Directional light with cascaded shadow maps (4 cascades, reverse-Z PCF; see `docs/rendering.md`)
- [x] Basic post-processing: bloom and anti-aliasing (HDR bloom + FXAA; TAA is the next AA step)

**Phase E: Gameplay and tooling**
- [x] ECS core with a readable scene file format (`engine/scene`, see `docs/ecs.md`)
- [x] C++ gameplay module loading with hot reload (`engine/runtime`, see `docs/hot-reload.md`)
- [x] Minimal editor viewport (Dear ImGui): fly camera, selection, transform gizmo, scene hierarchy (`engine/editor`, `samples/editor`, see `docs/editor.md`)

### Milestone 2: More platforms and GPU-driven rendering

**Goal:** the renderer stops submitting work one draw at a time. The GPU culls and draws geometry itself, and the engine runs on Android and macOS. Each release below is a single handoff brief (see `HANDOFF-v0.13.0.md`).

**Testing reality:** Windows and Linux are tested through CI (lavapipe). Android and macOS builds are tested in CI, but real hardware is not tested unless noted. Each release says what was not verified.

#### 0.12.0: Compute and GPU-driven culling foundation
- [x] Compute pipelines and dispatch in the RHI (storage buffers and images, pipeline barriers)
- [x] Indirect draw buffers (`drawIndexedIndirect`, `drawIndexedIndirectCount` when available)
- [x] Frustum culling on the GPU, writing visible draw commands
- [x] Render graph: compute passes and indirect-draw resources
- [x] Tests on lavapipe; zero validation errors

#### 0.13.0: Meshlets, mesh shaders, and a compute fallback
- [x] Meshlet generation in the asset pipeline (mesh format bump, importer version bump)
- [x] Meshlet culling (cone and bounding sphere) in compute
- [x] Mesh shader path (`VK_EXT_mesh_shader`), selected at runtime when the device supports it
- [x] Compute-driven fallback for devices without mesh shaders (the same visibility result)
- [x] Tests: both paths render the same image; the mesh shader path is tested only where the device supports it

**Release 0.13.0 notes:** Meshlets (≤64 vertices, ≤124 triangles, bounding sphere + normal cone) are generated at import time by a deterministic self-written greedy generator (no new dependency) and stored in mesh format v3 (`kMeshFormatVersion = 3`, v2 still readable; importer version bumped to 3). `cull_meshlets.slang` does sphere + cone culling on the GPU for both draw paths (CPU reference `FrustumCulling::cullMeshletsReference`), so both draw the same visible set: the compute fallback issues `drawIndexedIndirectCount` over a flattened per-meshlet index cache, and the mesh shader path (`VK_EXT_mesh_shader` with `taskShader` + `meshShader`) runs `meshlet_task.slang` → `meshlet_mesh.slang` with `pbr.slang`'s `fsMain`. `PbrRendererOptions::meshletPath` selects `Auto` (mesh if supported, else fallback), `ForceFallback` or `ForceMesh` (`Unsupported` on devices without mesh shaders). Shadow cascades keep the non-meshlet CPU draw path. `samples/pbr` adds `--meshlets=auto|mesh|fallback` and `M` to cycle paths; both smoke tests use `--meshlets=auto`.

**CI path coverage:** GitHub Actions runs on `ubuntu-24.04` with lavapipe (`mesa-vulkan-drivers`) and `SPES_REQUIRE_GPU=1` (never `SPES_REQUIRE_MESH`). CI therefore **always exercises the compute fallback path** (fallback rendering, GPU-vs-CPU cull count equivalence, `Auto` resolving to fallback, `--meshlets=auto` smoke tests, zero validation errors). The mesh shader path runs in CI only when the runner's lavapipe exposes `VK_EXT_mesh_shader` with `taskShader` and `meshShader`; otherwise mesh-path checks skip with a logged reason (`SPES_REQUIRE_MESH=1` turns that skip into a failure locally). On the development machine both paths were exercised with zero validation errors on an NVIDIA GeForce RTX 4060 and on a mesh-shader-capable lavapipe build.

#### 0.14.0: Android
- [x] Android surface creation (`ANativeWindow`) in the Vulkan backend
- [x] SDL3 Android integration and an Android sample project (Gradle, NDK)
- [x] Platform layer hardened for touch input, lifecycle (pause and resume), and window size changes
- [x] CI builds the Android sample
- [ ] Not verified on device unless the owner tests it

**Release 0.14.0 notes:** Android requires Vulkan 1.3 (dynamic rendering, synchronization2), API 29+,
and the `arm64-v8a` ABI. SDL3 provides the activity and event loop; `libSDL3.so` and `libspes_cube.so`
are built with the pinned NDK (`28.2.13676358`) and packaged by Gradle under `platforms/android/`.
The platform layer adds lifecycle events (`Paused`, `Resumed`, `SurfaceCreated`, `SurfaceDestroyed`,
`LowMemory`), touch events with normalized coordinates and primary-finger-to-mouse mapping, APK asset
reading (`readAssetBytes`) and app-private writable storage (`writableDataDirectory`). The cube sample
uses a fixed orbit camera on Android and recreates its swapchain when the `ANativeWindow` is replaced.
See `docs/android.md`. CI builds the debug APK and uploads it as an artifact; **on-device behavior is
untested by the test machines** unless the owner confirms otherwise.

#### 0.15.0: macOS and Metal
- [x] Metal backend implementing the RHI (MoltenVK is not used)
- [x] Descriptor model adapted from the bindless Vulkan design (argument buffers)
- [x] Platform layer hardened for macOS (Retina scaling, Cocoa events)
- [x] CI builds and runs the macOS samples where a runner supports it
- [x] Requires a Mac for testing: delivered as "builds, untested on hardware" unless tested

Hardware status: for v0.15.7 the macOS build is unverified until the GitHub Actions `macos-latest`
job runs on this commit (no Mac is available to the test machines); **the Metal backend has not been
run on a Mac by anyone unless the owner confirms it.** Use `cmake --preset macos-metal-debug` and the
checklist in `HANDOFF-v0.15.0.md` §5.G on real hardware. See `docs/metal.md`.

#### Milestone 2 done when
- The cube and PBR samples run on Windows, Linux, Android, and macOS (with the caveats above stated in the release notes)
- Culling and meshlet rendering are on by default where supported, with the compute fallback as the baseline

### Milestone 3: Features and richer editor

**Goal:** the engine looks and behaves like a real engine: many lights, global illumination, physics, sound, animation, and an editor that can build a small game without hand-editing files.

**Testing policy (applies to every release from here on):**
- **Every GPU-dependent change is tested twice:** on **lavapipe** (software Vulkan, in CI on every push) and on a **real GPU** (the owner's test machine, run before the release is delivered). A release is not done when it only passes on lavapipe.
- **Lavapipe is the correctness baseline, not the performance or feature baseline.** It proves the code is valid, validation-clean, and produces the same pixels as the reference; it says nothing about speed, and it may not expose ray tracing or other hardware features.
- **Features a device doesn't expose** are tested where they exist and skipped with a logged reason elsewhere. `SPES_REQUIRE_<FEATURE>=1` turns a skip into a failure on the machine that should have it.
- **Performance targets** (frame time at a named scene and resolution) are measured only on the real GPU and recorded in the release notes. They are not CI gates.
- **Each release states which GPU it ran on** (model and driver), and which tests ran on lavapipe only.

#### 0.16.0: Visibility-buffer shading and clustered lighting
- [ ] Visibility buffer: triangle ID and barycentrics written in the geometry pass, material shading in a separate pass
- [ ] Clustered light culling (view-space clusters, light lists in a storage buffer) in compute
- [ ] Point and spot lights, in addition to the directional sun, with the same PBR model
- [ ] Shading result matches the v0.9.0 forward path within a stated tolerance on the reference scene
- [ ] Tests: the reference scene with 1, 64, and 1024 lights; zero validation errors on lavapipe and on the real GPU

#### 0.17.0: Global illumination, tiers 0 and 1
- [ ] Tier 0: baked lightmaps and probes, loaded from assets
- [ ] Tier 1: dynamic probe GI (DDGI-style, irradiance and visibility probes updated on the GPU) plus screen-space effects
- [ ] The tier is selected at runtime; tier 1 degrades to tier 0 on devices that can't run it
- [ ] Tests: a closed box lit by a single bounce (the bounced light matches the analytic estimate within a stated tolerance); probe updates are deterministic
- [ ] Real GPU: frame time at the reference scene recorded for each tier

#### 0.18.0: Global illumination, tier 2: hardware ray tracing
- [ ] Ray tracing pipeline or ray query (`VK_KHR_ray_query`) for reflections and shadows, selected at runtime
- [ ] Acceleration structures built from the mesh assets, rebuilt when geometry changes
- [ ] Falls back to the tier 1 path on devices without ray tracing
- [ ] Tests on lavapipe: the ray query path matches the tier 1 result within a stated tolerance where lavapipe exposes the feature
- [ ] **Real GPU required** for this release's ray tracing checks; the release is not done without them

#### 0.19.0: Physics (Jolt)
- [ ] Jolt Physics (MIT), pinned with a hash, integrated in a new `physics` module
- [ ] Rigid bodies and colliders (box, sphere, capsule, mesh), synchronized with the ECS `Transform` in both directions
- [ ] Fixed timestep, deterministic for the same inputs on the same platform
- [ ] Tests (CPU only): a falling box settles on a plane within a tolerance; a sphere bounces with the expected restitution; the same inputs give the same state after N steps

#### 0.20.0: Audio (miniaudio)
- [ ] miniaudio (MIT, single header), pinned with a hash, in a new `audio` module
- [ ] Playback of WAV and Ogg, 3D positioning with distance attenuation, mixing of concurrent sounds
- [ ] Sound assets in the asset database (a new format version or a documented reuse of an existing one)
- [ ] Tests: headless via miniaudio's null backend (CPU); a sound-device test runs locally and is skipped in CI with a logged reason

#### 0.21.0: Animation
- [ ] glTF skins and clip playback (joints, inverse bind matrices, linear and step interpolation)
- [ ] Skinning on the GPU (vertex shader, joint matrices in a storage buffer)
- [ ] Asset format bump for skinned meshes and animation clips, with the version policy from `docs/assets.md`
- [ ] Tests: a tiny skinned fixture whose animated vertex positions match the reference at known times (CPU), plus a GPU pixel check on lavapipe and on the real GPU

#### 0.22.0: Editor: asset browser, materials, undo, scene save
- [ ] Asset browser backed by the asset database (list, import, drag into the scene)
- [ ] Material editing for the PBR material fields, with live preview
- [ ] Undo and redo for transform, material, and entity changes (command-based)
- [ ] Scene save and load of the full ECS world, including the components from 0.19.0 to 0.21.0
- [ ] Tests: undo/redo round trips on the CPU; the editor smoke test. The interactive feel needs a human to judge, and the release says so

#### Milestone 3 done when
- The PBR and editor samples run with the features above on Windows, Linux, and macOS where the platform allows, with the GPU caveats stated in each release
- Every release's GPU claims are backed by a real-GPU run, with the GPU model recorded

### Milestone 4: C API and Rust

- [ ] Stable, versioned C API
- [ ] Generated Rust bindings
- [ ] Rust gameplay sample

### Milestone 5: C# and visual scripting

- [ ] Embedded C# runtime and generated bindings
- [ ] Visual scripting system with a text-based, diffable format
- [ ] Shared compilation path so all languages target the same backend

### Beyond

- Path-traced rendering mode
- Console backends (private modules, via platform-holder agreements)
- iOS support
- Networking, UI toolkit, and further editor tooling
- Foundation or similar governance structure for long-term stewardship

*Milestone contents may shift as the project learns. Scope control is the main risk, so milestones are kept deliberately small.*

---

## Versioning

- The engine stays on `0.x.y` while it is in development (pre-release progress versions). **`1.0.0` is reserved for the first release** and must not be used before then.
- A landed feature or roadmap chunk bumps the minor version (`0.1.0` core utilities, `0.2.0` job system, ...); a fix lands on the patch version (`0.2.1`, ...).
- The canonical version is the `project(... VERSION ...)` in the top-level `CMakeLists.txt`; it feeds `spes/core/version.h` (`kVersionMajor/Minor/Patch`, `kVersionString`).
- Commits for a version bump are titled with the version alone, e.g. `v0.2.0`, with the changes described in the body.
- Note: this repository itself uses Git's **SHA-256 object format** (64-character commit IDs), which cannot be changed afterwards. Tooling must support it — CI therefore pins `actions/checkout` v6 or newer (older versions cannot fetch SHA-256 repositories).

## Building

Requirements: CMake 3.25 or newer and a C++20 compiler (GCC, Clang, or MSVC from Visual Studio 2022 or newer). On Windows the preset deliberately does not pin a Visual Studio generator version, so CMake uses the newest installed Visual Studio (2022 locally, 2026 on current GitHub runners). On Linux, Ninja is used as the generator.

```
cmake --list-presets                     # show available presets
cmake --preset linux-gcc-debug           # configure
cmake --build --preset linux-gcc-debug   # build
ctest --preset linux-gcc-debug           # run unit tests
```

On Windows, use the `windows-msvc` configure preset with the `windows-msvc-debug` or `windows-msvc-release` build and test presets. Sanitizer presets (`linux-gcc-asan`, `linux-gcc-tsan`) are available on Linux.

Useful options: `-DSPES_WARNINGS_AS_ERRORS=ON` (used in CI), `-DSPES_FORCE_ASSERTS=ON` (keep assertions in Release), `-DSPES_BUILD_TESTS=OFF`.

The first configure downloads two things (both hash-verified): SDL3 and the Slang shader compiler (about 85 MB). Slang is not downloaded if you pass `-DSPES_SLANGC=/path/to/slangc` (or set the `SPES_SLANGC` environment variable); `-DSPES_FETCH_SLANG=OFF` looks for `slangc` on `PATH` instead. Details in `third_party/README.md`.

Samples live in `samples/` and are built by default (`-DSPES_BUILD_SAMPLES=OFF` to skip). Run the triangle with `build/<preset>/samples/triangle/spes_sample_triangle`. Its smoke test opens a real window, so on a Linux machine without a display it uses `xvfb-run` (`sudo apt install xvfb xauth`).

The asset CLI `spes_assetc` is built with tools (`-DSPES_BUILD_TOOLS=ON`, the default):

```
spes_assetc import <file.gltf|file.glb> --root <asset-root>
spes_assetc list --root <asset-root>
spes_assetc deps <asset-name> --root <asset-root>
spes_assetc gc --root <asset-root>
```

To view an imported model, pass the same root and the model's asset name to
`build/<preset>/samples/model/spes_sample_model --assets=<asset-root> --model=<name>`.

Run `build/<preset>/samples/pbr/spes_sample_pbr` for a grid of PBR spheres under the procedural sky with cascaded sun shadows, bloom and FXAA. `--model=<name> --assets=<asset-root>` shows an imported glTF model instead, and `--environment=<file.hdr>` loads an HDR environment. Keys: fly camera (WASD + right-drag), `[` / `]` exposure, `T` cycles the tonemap operator, `Left`/`Right`/`Up`/`Down` sun direction, `C` cascade tint, `V` shadows on/off, `B` bloom intensity, `F` FXAA on/off, `Esc` quit.
Its smoke test imports `tests/data/test_quad.gltf` with `assetc` at build time and runs a few
deterministic frames; see `docs/assets.md` for the storage layout and formats.

Run `build/<preset>/samples/editor/spes_editor` for the minimal editor (viewport, hierarchy, transform
gizmo, log, scene Save/Load and C++ gameplay hot reload). It loads `samples/editor/gameplay/spes_gameplay`
by default; use `--scene=<path>`, `--gameplay=<path>` and `--frames=N` (deterministic smoke mode, used
by CTest). See `docs/editor.md`, `docs/ecs.md` and `docs/hot-reload.md`.

The graphics tests need a Vulkan 1.3 device. Without one they skip themselves, and setting `SPES_REQUIRE_GPU=1` turns a missing device into a failure. On Linux machines without a GPU, a software driver works: `sudo apt install mesa-vulkan-drivers libvulkan1 vulkan-validationlayers` (CI does exactly this).

To build the Android debug APK (Gradle + pinned NDK, `arm64-v8a`, Vulkan 1.3 device required), see `docs/android.md`.

## Contributing

Contributions will be welcome once the foundation is in place. The project will use the **Developer Certificate of Origin**: every commit must carry a `Signed-off-by` line (`git commit -s`). Details will be documented in `CONTRIBUTING.md`.

## License

Spes Engine is licensed under the **Apache License 2.0**. See `LICENSE` for the full text.
