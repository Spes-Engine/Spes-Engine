# Handoff: Spes Engine v0.13.0 (meshlets, mesh shaders, and a compute fallback)

You are taking over development of **Spes Engine**, an open-source (Apache-2.0), cross-platform C++20 game engine aiming at UE5-class realistic rendering without UE's weight. This brief says what the release must contain, which rules the repo enforces, and how much verification is expected. Read all of it first.

**Usage budget matters.** Earlier releases used most of the owner's usage limit on excessive testing. Follow the **lean verification policy in section 3**; it overrides any urge to be exhaustive.

**Position in the roadmap.** Second release of **Milestone 2** (`README.md`). It builds on 0.12.0 (compute, indirect draws, GPU frustum culling). It is a prerequisite for the Android and Metal releases only in the sense that those must keep this path working.

**Hardware caveat, decided up front.** The mesh shader path (`VK_EXT_mesh_shader`) is **not guaranteed** to run on the test machines. Lavapipe may not expose it. The release is done when the **compute fallback** is fully tested, and the mesh shader path is tested wherever the device supports it, with an explicit skip otherwise. Do not make the mesh path the only tested path.

If the repo differs from this brief, **trust the repo** and read a header before using a function.

---

## 1. Starting point

Expect v0.12.0 to be merged. Relevant pieces:

| Module | What you need to know |
|---|---|
| `engine/core` | `Result<T>`, allocators, `std::pmr`, logging, `SPES_ASSERT`, SHA-256, job system |
| `engine/math` | `Vec3/4`, `Mat4`, `Quat`, `perspectiveReverseZ`, `inverse` |
| `engine/assets` | binary formats (mesh v2 with tangents, texture, material v2, model), asset database, importer version number, glTF importer (cgltf) |
| `engine/rhi` | API-agnostic `Device`, `CommandList`, handles, `ResourceState`. Graphics and, from 0.12.0, compute, indirect draws, and `IndirectArgument` state |
| `engine/rhi_vulkan` | Vulkan 1.3 backend (`spes::rhi_vulkan`), bindless set 0, device feature selection (`VkPhysicalDeviceVulkan12/13Features`) |
| `engine/render` | render graph, `PbrRenderer`, GPU culling (from 0.12.0: `cull.slang`, `GpuInstances`, `FrustumCulling`), IBL, shadows, bloom, FXAA |
| `engine/scene`, `engine/runtime`, `editor` | ECS, gameplay hot reload, editor (from 0.11.0) |
| `samples/*` | `triangle`, `cube`, `model`, `pbr`, `editor` |
| `tests/gpu` | GPU integration tests; `gpu_test_support.h` |

**Read first:** `README.md` (Milestone 2 plan), `docs/rhi.md`, `docs/rendering.md`, `docs/assets.md`, `docs/render-graph.md`, `docs/versioning.md`, `third_party/README.md`.

Engine conventions: right-handed, **Y-up**, camera looks down -Z, **counter-clockwise front faces**, column-major matrices with column vectors, **reverse-Z depth** (1 = near, 0 = far, clear 0, compare `GreaterEqual`).

## 2. Rules the repository enforces (CI fails otherwise)

- **Language/style:** C++20, **no exceptions, no RTTI** in engine code (tests may use them). Recoverable errors: `Result<T>`; programming errors: `SPES_ASSERT`. Naming: `PascalCase` types, `camelCase` functions/variables, `m_` members, `kPascalCase` constants, `snake_case` files, one namespace per module.
- **Memory:** no raw `new`/`delete`/`malloc` in engine code. Use engine `Allocator`s and `std::pmr`.
- **Formatting:** `clang-format` **23.1.8**. CI dry-runs the whole tree except `third_party`.
- **clang-tidy:** `.clang-tidy`, warnings as errors, over `engine/**/*.cpp`. Known findings to avoid: `performance-move-const-arg`, `bugprone-implicit-widening-of-multiplication-result`, `bugprone-unchecked-optional-access`.
- **Warnings:** `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion` (+ MSVC `/W4`), plus `-Werror` in CI.
- **Layering:** `tools/check_layering.py`. Meshlet generation is CPU-side data processing and belongs in `assets`, so `assets` must not depend on the GPU. The GPU parts stay in `render` and `rhi_vulkan`.
- **Untrusted input:** asset files are untrusted; return errors, never crash.
- **Dependencies:** permissive licenses, exact versions + SHA-256 hashes, documented in `third_party/README.md`. **Meshlet generation uses a permissively licensed library (meshoptimizer, MIT) or a self-written generator; choose one and document it. The mesh shader path needs no new dependency beyond the Vulkan headers already fetched.** Confirm the Vulkan headers in use include `VK_EXT_mesh_shader` definitions and bump them only if needed (see the Vulkan pair rule in `third_party/README.md`).
- **Versioning/commits** (`docs/versioning.md`): bump `project(SpesEngine VERSION ...)` to **0.13.0**. Commit title `v0.13.0`; description with `Added ...` and `Fixed ...`. Commits carry `Signed-off-by:`.
- **Docs:** update `docs/assets.md`, `docs/rhi.md`, `docs/rendering.md`, and tick the 0.13.0 items in `README.md`.

## 3. Verification: LEAN policy (important)

Local verification is a quick sanity check; **GitHub Actions is the real test matrix** (GCC, Clang, ASan/UBSan, TSan, MSVC). Do this and only this:

1. **One** configuration: `linux-gcc-debug` with `-DSPES_WARNINGS_AS_ERRORS=ON`. Build, then `SPES_REQUIRE_GPU=1 ctest --preset linux-gcc-debug` with quiet output (failures and the summary line only).
2. **First check the device.** Run `vulkaninfo` (or the engine's device info log) and record whether `VK_EXT_mesh_shader` is exposed by the device the tests use. This decides whether the mesh path tests run or skip locally. Report the result in the delivery; do not guess.
3. Run `clang-format` on files you touched and `python3 tools/check_layering.py`. Run `clang-tidy` only on `.cpp` files you added or changed.
4. GPU code must produce **zero validation errors**.
5. **Do not:** run the full compiler/sanitizer matrix, loop tests to hunt flakes, rebuild the package from scratch, take more than **one** visual check, or read large files in full when `grep` will do.
6. If CI later reports a failure, the owner pastes the log: fix only what it shows.
7. **Write fewer, sharper tests** (see 5.G).

**Delivery:** a zip with only new/changed files (paths relative to the repo root), the list of files to delete, and the commit title + description. The delivery must state explicitly: the result of the device check (step 2), which tests ran and which skipped, and whether the mesh path was exercised at all.

## 4. Lessons already learned

1. **Do not construct Slang matrices from vectors** and transpose them. Apply matrices as explicit column combinations.
2. **Diagnose by gating**: if output is the clear color, draw at a fixed position first to prove the pipeline runs.
3. **Build the GPU test target with warnings-as-errors before running it.**
4. **Vulkan struct init:** `makeInfo<VkFoo>(...)`, not `VkFoo x{STYPE}`.
5. **Feature bits must be requested at device creation** and checked at selection time. A mesh shader pipeline on a device without the feature fails at pipeline creation with a confusing error, so gate it on the feature bit first.
6. **Platform headers leak macros**; keep them out of general code.
7. **Sanitizers + software GPU:** GPU test targets set `ASAN_OPTIONS=detect_leaks=0` and `TSAN_OPTIONS=suppressions=tests/tsan.supp`.
8. **Read the header of any function before using it.**

---

# 5. Release v0.13.0

## Goal

Meshes are split into **meshlets** (small clusters of at most 64 vertices and 124 triangles, the usual GPU-friendly size). Culling and drawing happen per meshlet. Two paths produce the same visible image:

- **Mesh shader path:** a task-and-mesh shader pipeline (`VK_EXT_mesh_shader`) culls and emits meshlets directly, when the device supports it.
- **Compute fallback:** a compute pass culls meshlets into an indirect buffer, then the normal indexed indirect draw (from 0.12.0) renders them. This is the **baseline**: it works on any device with compute and indirect draws.

Runtime selection picks the mesh path when supported and the fallback otherwise. An option forces the fallback (used by tests and by the owner to compare).

## Decisions (already made; do not re-open without reason)

- **Meshlet data lives in the mesh asset** (mesh format v3, importer version bumped). Meshlets are generated **at import time** by the asset pipeline, not at load time, so they are part of the deterministic cache. Each meshlet stores: a vertex index list (into the mesh's vertex buffer), a triangle index list (8-bit local indices), a bounding sphere, and a normal cone (for backface culling).
- **Index buffer format:** meshlets reference the mesh's existing vertex buffer. A new **meshlet vertex index buffer** and **meshlet triangle buffer** are uploaded alongside the vertex and index buffers.
- **Culling:** frustum (sphere versus planes) and **cone culling** (backface via the normal cone), both in the compute pass and the mesh shader's task stage. Occlusion (Hi-Z) is out of scope.
- **Meshlet generator:** choose **meshoptimizer** (MIT, single-purpose `meshopt_buildMeshlets`) or a self-written greedy generator. Pick one at the start and record it in `third_party/README.md`. If meshoptimizer is chosen, it is compiled in its own warnings-off translation unit like the other single-file libraries, and pinned with a SHA-256 hash.
- **Mesh shader path:** a task shader (`[numthreads(32)]`, one thread per meshlet, performs culling and writes payload) and a mesh shader (`outputtopology triangle`, `max_vertices 64`, `max_primitives 124`). Draw with `vkCmdDrawMeshTasksEXT`. No meshlet culling data goes through CPU readback.
- **Compute fallback:** the compute pass writes a `DrawIndexedIndirectCommand` per visible meshlet (index count 3 * triangles, `firstIndex` into a flattened per-meshlet index buffer). This means the fallback draws meshlets as ordinary indexed draws, so it needs a flattened index buffer per mesh that is built once at upload. Flattened indices are a **cache** derived from the meshlet data, not a second source of truth.
- **Equivalence:** both paths read the same meshlet data and must produce the same set of visible meshlets for the same camera.

## Work items, in dependency order

### A. Asset pipeline: meshlets (module `assets`)

1. **Mesh format v3:** adds the meshlet section (counts, the per-meshlet records, vertex-index and triangle arrays, bounding spheres, normal cones). Document it in `docs/assets.md`, with the version policy (a v2 reader must not accept v3 data).
2. **Importer:** generate meshlets for every imported mesh during import, with a deterministic generator (same input, same bytes). Bump the importer version so existing caches re-import.
3. **Reader and validation:** bounds-check every meshlet index and triangle index against the vertex count and the meshlet limits (64 vertices, 124 triangles). Corrupt meshlet data returns an error.
4. Meshlet generation must not change the **mesh's** vertex or index data order, so v2 tests and the render path that uses the plain index buffer keep working.

### B. RHI: mesh shaders and task shaders (module `rhi`, `rhi_vulkan`)

1. `GraphicsPipelineDesc` gains an optional **mesh pipeline** form: a task shader (optional), a mesh shader, and a fragment shader, with entry points. A separate `MeshPipelineDesc` is clearer than overloading the vertex form; choose one and document it.
2. `CommandList::drawMeshTasks(groupsX, groupsY, groupsZ)` and `drawMeshTasksIndirect(buffer, offset, drawCount, stride)` (the indirect form is optional; include it only if the mesh path needs it).
3. Device feature: `VK_EXT_mesh_shader` (with `meshShader` and `taskShader` features) is requested **only if the physical device exposes the extension**. The device reports `meshShadersSupported` in `DeviceInfo`. Creating a mesh pipeline on a device without support returns an `Unsupported` error, not a crash.
4. The mesh shader pipeline uses the same bindless set and push constants as the graphics pipeline.
5. Undo log: any new state changes are recorded like the existing ones.

### C. Culling and draw path (module `render`)

1. `MeshletCulling` shared logic: a CPU reference `cullMeshletsReference(...)` that returns the visible meshlet set for a camera (frustum plus cone). Used by the equivalence test.
2. **Compute fallback:** `cull_meshlets.slang` (compute) writes one indirect command per visible meshlet into a counted buffer. The scene draw uses the existing `drawIndexedIndirectCount` from 0.12.0, over the flattened index buffer.
3. **Mesh path:** `meshlet_task.slang` (task shader) and `meshlet_mesh.slang` (mesh shader) produce the same visible set and draw with `drawMeshTasks`. The fragment shader is shared with the fallback.
4. **Runtime selection:** `PbrRenderer::Options::meshletPath` with values `Auto` (mesh if supported, else fallback), `ForceMesh`, and `ForceFallback`. `ForceMesh` on an unsupported device is an error.
5. Keep culling on by default. The 0.12.0 instance-level culling runs first; meshlet culling runs inside each mesh instance's draw.

### D. Shadow cascades

Shadow cascades keep the existing (non-meshlet) draw path unless converting them is cheap. Document which path cascades use. Do not spend this release on cascades.

### E. Sample

`samples/pbr` gains a key to cycle the meshlet path (Auto, ForceMesh, ForceFallback) and an on-screen or logged display of the active path and visible meshlet count. Add `--meshlets=auto|mesh|fallback` to the command line. The smoke test uses `auto`. No new sample.

### F. Docs

- `docs/assets.md`: meshlet section, the mesh v3 layout, the version policy, the meshlet generator choice.
- `docs/rhi.md`: mesh pipeline, `drawMeshTasks`, the feature bit and `DeviceInfo` field.
- `docs/rendering.md`: the meshlet pipeline, the two paths, selection, the equivalence guarantee, and what is not culled (shadows, unless converted).
- `README.md`: tick the 0.13.0 items; record in the release notes which path was exercised by CI.
- `third_party/README.md`: meshoptimizer if chosen.
- Version **0.13.0**.

### G. Tests (keep this set small)

1. **CPU, `assets`:** meshlet generation is deterministic (two imports give identical bytes); every meshlet's indices are within the limits; a corrupted meshlet index is rejected; a v2 file is still readable, or is rejected with a clear error if the policy says so (document the choice).
2. **CPU, `render`:** `cullMeshletsReference` on a small hand-made set: a meshlet behind the camera is dropped, one facing away is dropped by its cone, one in front and facing the camera is kept.
3. **GPU, one file in `tests/gpu`** (zero validation errors):
   - **Fallback path (always runs on lavapipe):** render a meshlet-based mesh with `ForceFallback`; check one pixel on a known face and the clear color at a known background pixel.
   - **Mesh path (runs only where `VK_EXT_mesh_shader` is supported; otherwise the test is skipped with a logged reason, and `SPES_REQUIRE_MESH=1` turns the skip into a failure):** the same scene with `ForceMesh`; the same pixels as the fallback path.
   - **Equivalence:** the visible meshlet count and the pixel checks match between the two paths when both run.
   - **Compute cull count:** the number of visible meshlets read back from the fallback path equals `cullMeshletsReference`.
4. **The `samples/pbr` smoke test**, with `--meshlets=auto`.

## Out of scope for v0.13.0

Occlusion culling (Hi-Z), meshlet LOD and cluster hierarchies (Nanite-style), mesh shader indirect dispatch beyond what the test needs, shadow cascades on the meshlet path (unless cheap), transient buffers in the render graph, Android and Metal (0.14.0 and 0.15.0), and any change to the material or lighting model.

## Definition of done

- Quick local check passes (section 3). The device mesh-shader result is recorded in the delivery.
- GPU code has zero validation errors. The fallback path is tested and passing on lavapipe. The mesh path is tested where the device supports it, and skipped (with a reason) elsewhere.
- Docs, README (0.13.0 items ticked, with the CI path coverage stated), and version updated.
- Delivered as a zip of new/changed files, the list of files to delete, and the commit title + description.
- The delivery message states what was **not** verified: the mesh shader path on real hardware, Windows/MSVC, Wayland, real GPUs, and the full compiler/sanitizer matrix left to CI.
