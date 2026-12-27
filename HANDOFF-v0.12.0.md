# Handoff: Spes Engine v0.12.0 (compute, indirect draws, GPU frustum culling)

You are taking over development of **Spes Engine**, an open-source (Apache-2.0), cross-platform C++20 game engine aiming at UE5-class realistic rendering without UE's weight. This brief says what the release must contain, which rules the repo enforces, and how much verification is expected. Read all of it first.

**Usage budget matters.** Earlier releases used most of the owner's usage limit on excessive testing. Follow the **lean verification policy in section 3**; it overrides any urge to be exhaustive.

**Position in the roadmap.** This is the first release of **Milestone 2** (see `README.md`). Its job is to give the RHI compute, indirect draws, and GPU-driven culling. Later releases (meshlets, Android, Metal) depend on it.

**Prerequisite.** This brief assumes **v0.11.0 (Phase E: ECS, gameplay hot reload, minimal editor)** is merged. The version number 0.12.0 follows it. If the repo differs from this brief, **trust the repo** and read a header before using a function.

---

## 1. Starting point

| Module | What you need to know |
|---|---|
| `engine/core` | `Result<T>`, allocators, `std::pmr` (`AllocatorResource`), logging, `SPES_ASSERT`, SHA-256 `ContentId`, job system |
| `engine/math` | `Vec2/3/4`, `Mat3/4`, `Quat`, `lookAt`, `perspectiveReverseZ`, `inverse` |
| `engine/platform` | SDL3 window/input, clock, filesystem |
| `engine/assets` | binary formats (mesh v2 with tangents, texture, material v2, model), asset database, glTF importer, HDR loader |
| `engine/rhi` | API-agnostic `Device`, `CommandList`, handles, `ResourceState`, pipeline and pass descriptors, swapchain frame loop, `HandlePool`. **Graphics only: no compute pipelines, no dispatch, no indirect draws** |
| `engine/rhi_vulkan` | Vulkan 1.3 backend (`spes::rhi_vulkan`): dynamic rendering, synchronization2, bindless set 0 (2D textures, samplers, cube textures, texture arrays, storage buffers at bindings 0 to 4), mipmaps, depth, deferred destruction, undo log for state rollback |
| `engine/render` | render graph (graphics passes only), `Mesh`, `Camera`, `PbrRenderer`, `FrameUploadRing`, IBL, shadows, bloom, FXAA |
| `engine/ecs` | ECS core (from 0.11.0): entities and components that the renderer will read transforms and mesh components from |
| `samples/*` | `triangle`, `cube`, `model`, `pbr`, plus any from 0.11.0 |
| `tests/gpu` | GPU integration tests; `gpu_test_support.h` has the fixture and helpers |

**Read first:** `README.md` (Milestone 2 plan), `docs/rhi.md`, `docs/render-graph.md`, `docs/rendering.md`, `docs/versioning.md`, `third_party/README.md`.

Engine conventions: right-handed, **Y-up**, camera looks down -Z, **counter-clockwise front faces**, column-major matrices with column vectors, **reverse-Z depth** (1 = near, 0 = far, clear 0, compare `GreaterEqual`).

## 2. Rules the repository enforces (CI fails otherwise)

- **Language/style:** C++20, **no exceptions, no RTTI** in engine code (tests may use them). Recoverable errors: `Result<T>`; programming errors: `SPES_ASSERT`. Naming: `PascalCase` types, `camelCase` functions/variables, `m_` members, `kPascalCase` constants, `snake_case` files, one namespace per module.
- **Memory:** no raw `new`/`delete`/`malloc` in engine code; use engine `Allocator`s and `std::pmr`. `std::filesystem` can throw: use the platform API.
- **Formatting:** `clang-format` **23.1.8** (`pip install clang-format==23.1.8`). CI dry-runs the whole tree except `third_party`.
- **clang-tidy:** `.clang-tidy`, warnings as errors, over `engine/**/*.cpp`. Known findings to avoid: `performance-move-const-arg` on trivially copyable types, `bugprone-implicit-widening-of-multiplication-result` (cast before multiplying sizes), `bugprone-unchecked-optional-access`.
- **Warnings:** `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion` (+ MSVC `/W4`), plus `-Werror` in CI. Range-for over pairs binds `const auto&`.
- **Layering:** `tools/check_layering.py`. `render` may depend on `core, math, rhi, assets, shader, ecs`, not on `platform` or `rhi_vulkan`. `rhi` stays API-agnostic: **new compute and indirect concepts go into `rhi` as descriptions, and the Vulkan specifics stay in `rhi_vulkan`.**
- **Dependencies:** permissive licenses, exact versions + SHA-256 hashes, documented in `third_party/README.md`. **No new dependency is expected.**
- **Versioning/commits** (`docs/versioning.md`): bump `project(SpesEngine VERSION ...)` to **0.12.0**. Commit title `v0.12.0`; description has an `Added ...` and a `Fixed ...` paragraph. Commits carry `Signed-off-by:`.
- **Docs:** update `docs/rhi.md`, `docs/render-graph.md`, and `README.md` (tick the 0.12.0 items under Milestone 2).

## 3. Verification: LEAN policy (important)

Local verification is a quick sanity check; **GitHub Actions is the real test matrix** (GCC, Clang, ASan/UBSan, TSan, MSVC). Do this and only this:

1. **One** configuration: `linux-gcc-debug` with `-DSPES_WARNINGS_AS_ERRORS=ON`. Build, then `SPES_REQUIRE_GPU=1 ctest --preset linux-gcc-debug` with quiet output (failures and the summary line only).
2. Run `clang-format` on files you touched and `python3 tools/check_layering.py`. Run `clang-tidy` only on `.cpp` files you added or changed.
3. GPU code must produce **zero validation errors** (tests assert `Device::diagnosticErrorCount() == 0`).
4. **Do not:** run the full compiler/sanitizer matrix, loop tests to hunt flakes, rebuild the package from scratch, take more than **one** visual check of a sample, or read large files in full when `grep` will do.
5. If CI later reports a failure, the owner pastes the log: fix only what it shows.
6. **Write fewer, sharper tests** (see 5.H).

GPU tests run on Mesa lavapipe (`mesa-vulkan-drivers libvulkan1 vulkan-validationlayers`). Lavapipe supports compute and indirect draws, so this release is fully testable here. Say explicitly in the delivery which features were run on lavapipe and which only on real hardware (if any).

**Delivery:** a zip with only new/changed files (paths relative to the repo root), the list of files to delete, and the commit title + description.

## 4. Lessons already learned

1. **Do not construct Slang matrices from vectors** (`float4x4(c0..c3)`) and transpose them. Apply matrices explicitly as column combinations (`c0*v.x + c1*v.y + c2*v.z + c3*v.w`). This cost a full release in 0.9.0.
2. **Diagnose data versus math by gating:** if output is the clear color, draw with a fixed position first to prove the pipeline draws, then check buffer data.
3. **Build the GPU test target with warnings-as-errors before running it.** A passing summary is not a passing build.
4. **Vulkan struct init:** use `makeInfo<VkFoo>(...)`, not `VkFoo x{STYPE}`.
5. **Platform headers leak macros** (X11 `None`, `Always`; Windows `min`/`max`); keep them out of general code.
6. **Bindless set 0** is shared across all bindings; new descriptor kinds need a binding number that doesn't collide, and the descriptor pool sizes must match.
7. **Sanitizers + software GPU:** GPU test targets set `ASAN_OPTIONS=detect_leaks=0` and `TSAN_OPTIONS=suppressions=tests/tsan.supp`; copy that pattern.
8. **State tracking:** the RHI tracks one `ResourceState` per whole resource. Any new state change in the Vulkan command list goes into its undo log (`m_undo`), including for compute and indirect buffers.
9. **Slang** is provisioned by `cmake/SpesSlang.cmake`; shaders build with `spes_compile_slang()`. Compute shaders use `[shader("compute")]` with `[numthreads(...)]`.
10. Read the header of any function before you use it.

---

# 5. Release v0.12.0: compute, indirect draws, and GPU frustum culling

## Goal

Give the RHI compute dispatch and indirect draw commands, then use them for **GPU frustum culling**: a compute pass tests each instance's bounding sphere against the camera frustum and writes the visible draws into a buffer, and the scene pass draws them with `drawIndexedIndirect` (count-driven where available). The result must match what CPU culling would produce, and it becomes the default path.

## Decisions (already made; do not re-open without reason)

- **Compute is a first-class RHI citizen:** `createComputePipeline`, `CommandList::dispatch`, and storage-buffer/image barriers (`transition` covers them). No separate "compute device" concept.
- **Indirect draws:** command structs in `rhi` as plain data (`DrawIndexedIndirectCommand`, 20 bytes, the Vulkan layout). Count-driven draw (`drawIndexedIndirectCount`) is used when the device supports it (Vulkan 1.2 core); the non-count path is the fallback and is tested too.
- **Culling inputs:** instances live in a GPU buffer of `{ model matrix (4 float4 cols), bounding sphere (float4: center, radius), meshIndex, materialIndex }`. A single instance buffer is uploaded per frame through the existing `FrameUploadRing` (or a persistent buffer updated when dirty; document the choice).
- **Visibility output:** one `visibleCount` counter buffer (zeroed each frame by `fillBuffer`-style clear or a compute write) and one draw-command buffer. Each visible instance writes one `DrawIndexedIndirectCommand` whose `firstInstance` points at its instance index so the vertex shader reads its transform.
- **Frustum planes:** extracted on the CPU from the view-projection matrix (Gribb/Hartmann method, reverse-Z aware) and passed in a small per-frame constant. The GPU does the sphere tests only.
- **Shadows and bloom are unchanged:** GPU culling applies to the scene pass first. Extending it to cascades is a follow-up inside this release only if it costs little (see 5.B).

## Work items, in dependency order

### A. RHI: compute and dispatch

1. `ComputePipelineDesc { ShaderHandle compute; const char* entry; u32 pushConstantBytes; const char* debugName; }` and `createComputePipeline`/`destroyPipeline` (reuse `PipelineHandle`, distinguished by a `PipelineKind` in the record).
2. `CommandList::bindComputePipeline(PipelineHandle)`, `setPushConstants` (already present; must work for compute), `dispatch(groupsX, groupsY, groupsZ)`, and `dispatchIndirect(BufferHandle, offset)`.
3. Barriers: `transition(BufferHandle, ResourceState::ShaderWrite)` already exists for storage; add a `ResourceState::IndirectArgument` for buffers used by indirect draws, and `ResourceState::ShaderRead` / `ShaderWrite` must map to compute stages in `stateInfo`. A compute pass that writes a buffer and the next pass that reads it as indirect arguments must synchronize correctly (test this with the render graph).
4. `clearBuffer(BufferHandle, u32 value)` (zero or fill a counter) as a command, recorded in the undo log like other state changes.
5. Bindless: storage buffers are already in set 0 (bindings 3 and 4). The compute shader uses the same bindless arrays.

### B. RHI: indirect draws

1. `CommandList::drawIndexedIndirect(BufferHandle args, usize offset, u32 drawCount, u32 stride)` and `drawIndexedIndirectCount(args, offset, countBuffer, countOffset, maxDrawCount, stride)`.
2. Device feature check: `drawIndirectCount` is core in Vulkan 1.2; use it when enabled, otherwise the caller loops the non-count version. The device reports which path is used in its info.
3. Buffers used as indirect arguments need `BufferUsage::Indirect` (new flag using the `EnableFlags` pattern), and the state `IndirectArgument`.

### C. Render module: GPU culling

1. `render::GpuInstances`: the instance buffer and its upload path (CPU data to GPU, with the bounding spheres computed from the mesh's bounding box at load time).
2. `render::FrustumCulling`: CPU frustum plane extraction (with a test: a point inside the frustum is inside all six planes; reverse-Z planes derived from the matrix are normalized).
3. Compute shader `engine/render/shaders/cull.slang`: one thread per instance; sphere-versus-planes test; on success, atomically increment the visible count (`InterlockedAdd`) and write `DrawIndexedIndirectCommand` at the returned index. Use `[numthreads(64, 1, 1)]`.
4. The scene pass in `PbrRenderer` switches to `drawIndexedIndirectCount` for the opaque geometry. The vertex shader reads the instance transform from the instance buffer using `SV_InstanceID` (the command's `firstInstance`).
5. A **CPU reference** `cullInstancesReference(...)` returns the expected visible set for a given camera; the GPU result must match it.
6. Keep the old CPU-driven draw path behind a flag (`PbrRenderer::Options::gpuCulling`, default on) so the sample can compare. It's used by the test for equivalence.

### D. Render graph

- A compute pass type (`addComputePass` or a `dispatch` call inside a normal pass's execute, your choice; document it).
- Buffers become graph resources: the visible-count and command buffers are **transient buffers** if feasible. Transient buffers are listed as out of scope in v0.6.0's graph notes, so either add minimal transient buffer support (pool keyed by size and usage) or import persistent buffers the renderer owns. **Decision: import persistent buffers owned by the renderer for this release** (smaller change); document transient buffers as the follow-up.
- Pass order: `cull` (compute: writes command and count buffers) → `scene` (reads them as indirect arguments). The graph must insert the right barriers; `dump()` must show them.

### E. Sample

`samples/pbr` (and `samples/cube`) gain a key to toggle GPU culling on and off, and draw a grid of many instances (for example 4096 spheres) so culling has visible effect. Report the number of visible instances in the window title or the log at the end of `--frames=N` (for the smoke test, a single log line is enough). Do not add a new sample.

### F. Docs

- `docs/rhi.md`: compute pipelines, dispatch, indirect draws, the new states and usage flag, the count-draw path and fallback.
- `docs/render-graph.md`: compute passes and imported buffers; the barrier behavior.
- `docs/rendering.md`: GPU culling pipeline, the instance layout, the frustum planes, and what is still CPU-driven (shadow cascades, if not converted).
- `README.md`: tick the 0.12.0 items under Milestone 2.
- Version **0.12.0**.

### G. Tests (keep this set small)

1. **CPU, `render`:** frustum plane extraction (a point inside and one outside the frustum; a sphere fully outside is rejected, a sphere straddling a plane is kept); `cullInstancesReference` returns the expected set for a small hand-made scene; the `DrawIndexedIndirectCommand` layout is 20 bytes and matches the Vulkan struct.
2. **GPU, one file in `tests/gpu`** (zero validation errors):
   - **Compute round trip:** a compute shader writes `input * 2` into a buffer; read it back and compare. This proves dispatch, storage barriers, and push constants.
   - **Indirect draw:** an indirect draw with a command buffer written by compute draws a known triangle; the pixel check proves the draw arguments were read from the GPU.
   - **Culling equivalence:** a scene of instances on a grid with a camera that sees about half of them. The GPU visible set (read back from the count and command buffers) equals `cullInstancesReference`, for both count-driven and fallback draw paths. The rendered image of the GPU path equals the CPU-culled image at the pixels checked.
   - **Count correctness:** an instance placed exactly on a frustum boundary is kept (conservative test), and one fully behind the camera is dropped.
3. **The `samples/pbr` smoke test**, with culling on.

## Out of scope for v0.12.0

Meshlets and mesh shaders (0.13.0), culling of shadow cascades (follow-up unless cheap), occlusion culling (Hi-Z), transient buffers in the render graph, async compute and multiple queues, GPU-driven material and texture selection (bindless is available, but the draw-command ABI stays fixed here), Android and Metal backends (0.14.0 and 0.15.0).

## Definition of done

- Quick local check passes (section 3), GPU code has zero validation errors on lavapipe, touched files are formatted and tidy-clean.
- The equivalence test proves GPU and CPU culling agree; if they don't, the release is not done.
- Docs, README Milestone 2 items for 0.12.0 ticked, version 0.12.0.
- Delivered as a zip of new/changed files, the list of files to delete, and the commit title + description.
- The delivery message states what was **not** verified (Windows/MSVC, Wayland, real GPUs, the full compiler/sanitizer matrix left to CI, and any count-draw behavior that lavapipe does not exercise) and any deviation from this brief with the reason.
