# Handoff: Spes Engine v0.11.0 (Phase E: ECS, gameplay hot reload, minimal editor)

You are taking over development of **Spes Engine**, an open-source (Apache-2.0), cross-platform C++20 game engine aiming at UE5-class realistic rendering without UE's weight. This brief says what the release must contain, which rules the repo enforces, and how much verification is expected. Read all of it first.

**Usage budget matters.** Earlier releases used most of the owner's usage limit on excessive testing. Follow the **lean verification policy in section 3**; it overrides any urge to be exhaustive.

**Position in the roadmap.** This is the last phase of **Milestone 1** (`README.md`). Milestone 1's success criterion is: open a scene, walk around it, edit C++ gameplay code, and see the change applied in about a second or two without restarting. This release delivers that.

**Deliberately deferred.** Shader hot reload is still unchecked under Milestone 1. It is **not** part of this release; it moves to Milestone 2 or 3 (state this in the README). The `engine/shader` module already has the building blocks for it.

**Dependency.** This release adds **Dear ImGui** (MIT). It was listed in the README's dependency plan from the start. Pin it exactly and document it.

If the repo differs from this brief, **trust the repo** and read a header before using a function.

---

## 1. Starting point

Expect v0.10.1 (or later) to contain:

| Module | What you need to know |
|---|---|
| `engine/core` | `Result<T>`, allocators, `std::pmr` (`AllocatorResource`), logging, `SPES_ASSERT`, SHA-256 `ContentId`, job system |
| `engine/math` | `Vec2/3/4`, `Mat3/4`, `Quat`, `lookAt`, `perspectiveReverseZ`, `inverse`, `composeTRS` |
| `engine/platform` | SDL3 window/input (`Event`, `InputState` with mouse deltas), clock, filesystem API |
| `engine/assets` | binary formats, asset database, glTF importer, HDR loader |
| `engine/rhi`, `engine/rhi_vulkan` | Vulkan 1.3 RHI (`spes::rhi_vulkan`), bindless set 0, swapchain frame loop, deferred destruction |
| `engine/render` | render graph, `PbrRenderer`, IBL, shadows, bloom, FXAA, `Mesh`, `Camera` |
| `engine/shader`, `tools/shaderc` | Slang compile/cache/reflection |
| `samples/*` | `triangle`, `cube`, `model`, `pbr`; shared fly camera in `samples/common` |
| `tests/gpu` | GPU integration tests; `gpu_test_support.h` |

**Read first:** `README.md` (Milestone 1 and Phase E), `docs/rendering.md`, `docs/render-graph.md`, `docs/rhi.md`, `docs/versioning.md`, `third_party/README.md`, `tools/check_layering.py`.

Engine conventions: right-handed, **Y-up**, camera looks down -Z, **counter-clockwise front faces**, column-major matrices with column vectors, **reverse-Z depth**.

## 2. Rules the repository enforces (CI fails otherwise)

- **Language/style:** C++20, **no exceptions, no RTTI** in engine code (tests may use them). Recoverable errors: `Result<T>`; programming errors: `SPES_ASSERT`. Naming: `PascalCase` types, `camelCase` functions/variables, `m_` members, `kPascalCase` constants, `snake_case` files, one namespace per module.
- **Memory:** no raw `new`/`delete`/`malloc` in engine code. Use engine `Allocator`s and `std::pmr`. `std::filesystem` can throw: use the platform API.
- **Formatting:** `clang-format` **23.1.8**. CI dry-runs the whole tree except `third_party`.
- **clang-tidy:** `.clang-tidy`, warnings as errors, over `engine/**/*.cpp`. Known findings to avoid: `performance-move-const-arg`, `bugprone-implicit-widening-of-multiplication-result`, `bugprone-unchecked-optional-access`.
- **Warnings:** `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion` (+ MSVC `/W4`), plus `-Werror` in CI. Range-for over pairs binds `const auto&`.
- **Layering:** `tools/check_layering.py` is the source of truth. The map already has `scene` and `runtime`; **this release adds `editor`** (top-level, depends on everything below it) and **uses `scene` for the ECS** (do not create a parallel `ecs` module). The hot-reload loader lives in `runtime`. Engine modules must not depend on `editor`, and `scene` must not depend on `render` or `rhi_vulkan`.
- **Dependencies:** permissive licenses, exact versions + SHA-256 hashes, documented in `third_party/README.md`. Dear ImGui is the one new dependency; fetch it like the other dependencies (see `engine/rhi_vulkan/CMakeLists.txt` for the pattern).
- **Versioning/commits** (`docs/versioning.md`): bump `project(SpesEngine VERSION ...)` to **0.11.0**. Commit title `v0.11.0`; description with `Added ...` and `Fixed ...`. Commits carry `Signed-off-by:`.
- **Docs:** `docs/` pages for the ECS, hot reload, and editor; tick the Phase E items and the Milestone 1 "shader reflection and hot reload" line as "moved to Milestone 2/3" in `README.md`.

## 3. Verification: LEAN policy (important)

Local verification is a quick sanity check; **GitHub Actions is the real test matrix** (GCC, Clang, ASan/UBSan, TSan, MSVC). Do this and only this:

1. **One** configuration: `linux-gcc-debug` with `-DSPES_WARNINGS_AS_ERRORS=ON`. Build, then `SPES_REQUIRE_GPU=1 ctest --preset linux-gcc-debug` with quiet output (failures and the summary line only).
2. Run `clang-format` on files you touched and `python3 tools/check_layering.py`. Run `clang-tidy` only on `.cpp` files you added or changed.
3. GPU code must produce **zero validation errors**.
4. **Do not:** run the full compiler/sanitizer matrix, loop tests to hunt flakes, rebuild the package from scratch, take more than **one** visual check of the editor, or read large files in full when `grep` will do.
5. If CI later reports a failure, the owner pastes the log: fix only what it shows.
6. **Write fewer, sharper tests** (see 5.H).

GPU tests and the editor smoke test run on Mesa lavapipe (`mesa-vulkan-drivers libvulkan1 vulkan-validationlayers`; windowed samples under `xvfb-run -a`). You cannot test Windows/MSVC, Wayland, or real GPUs. Say so in the delivery.

**Delivery:** a zip with only new/changed files (paths relative to the repo root), the list of files to delete, and the commit title + description.

## 4. Lessons already learned

1. **Do not construct Slang matrices from vectors** and transpose them. Apply matrices explicitly as column combinations (`c0*v.x + c1*v.y + c2*v.z + c3*v.w`).
2. **Diagnose data versus math by gating**: if output is the clear color, first draw at a fixed position to prove the pipeline runs.
3. **Build the GPU test target with warnings-as-errors before running it.**
4. **Vulkan struct init:** `makeInfo<VkFoo>(...)`, not `VkFoo x{STYPE}`.
5. **Platform headers leak macros** (X11 `None`, `Always`; Windows `min`/`max`).
6. **Dynamic libraries on Windows are locked while loaded.** Copy the gameplay library to a unique temporary name before loading it, so the build can overwrite the original.
7. **Sanitizers + software GPU:** GPU test targets set `ASAN_OPTIONS=detect_leaks=0` and `TSAN_OPTIONS=suppressions=tests/tsan.supp`.
8. **Read the header of any function before using it.**

---

# 5. Release v0.11.0: ECS, gameplay hot reload, and the minimal editor

## Goal

Three pieces that together complete Milestone 1:
1. An **ECS** in `scene` that holds the world (entities, transforms, mesh and light components) and can be saved to and loaded from a readable text file.
2. **C++ gameplay hot reload** in `runtime`: gameplay code is built as a shared library; when it changes, it is reloaded into the running program, and the world state survives.
3. A **minimal editor** (`editor`, Dear ImGui): a viewport with a fly camera, click-to-select, a transform gizmo, and a scene hierarchy panel, rendering through the existing `PbrRenderer`.

## Decisions (already made; do not re-open without reason)

- **ECS design:** sparse-set storage per component type, entities are generational handles (reuse `rhi`'s handle idea, but a separate `scene::Entity` type), components are **plain data structs registered by name**. Systems are functions over views. No inheritance, no virtual components.
- **Component set for this release:** `Transform` (position, rotation quaternion, scale), `MeshRenderer` (asset id of a mesh and material), `DirectionalLight`, `Name`. Gameplay adds its own components through the registry.
- **Scene file format:** a line-based, human-readable text format (like the asset manifest, not JSON). Entities are written in sorted order with components in a fixed order, so saving twice gives identical bytes.
- **Hot reload mechanism:** the gameplay module is a **shared library** (`spes_gameplay`) that exports exactly one C entry point, `spes_gameplay_api()`, returning a struct of function pointers (`onLoad`, `onUpdate(dt)`, `onUnload`, and a `registerComponents` callback). **No C++ types cross the library boundary.** The host owns the world and the component storage, so reloading the library does not destroy data.
- **Reload trigger:** the host checks the library file's modification time every 0.5 s (no file-watcher dependency). On change: copy the library to a unique temp file, load the copy, call `onUnload` on the old module, `onLoad` on the new one, and unload the old handle. If `onLoad` fails, keep the old module running and report the error in the editor's log panel.
- **Reload-safe state:** gameplay must not keep pointers into its own module's memory across reloads. State lives in components (host storage) or in a host-owned blob the module asks for by name.
- **Editor scope:** viewport, selection, gizmo (translate and rotate only; scale later), hierarchy, a property panel for `Transform`, a log panel, and Save/Load of the scene. No undo, no asset browser, no material editing.
- **ImGui rendering:** draw ImGui through its own small renderer in `editor` built on the RHI (vertex/index buffers, one font texture in the bindless 2D array, one pipeline), **not** through ImGui's Vulkan backend (which would bring a second Vulkan loader into the process).

## Work items, in dependency order

### A. ECS core (module `scene`)

1. `Entity` (generational index, `isValid`, comparison), `EntityRegistry` (create, destroy, `isAlive`), with destroyed entities' handles becoming invalid.
2. Sparse-set `ComponentStorage<T>` with add, remove, get, `has`, and iteration; storage allocated from an engine allocator.
3. A **component registry**: each component type has a stable name (`"Transform"`), a version number, and a serializer. Gameplay registers its types through the same registry so the scene format covers them.
4. `World`: owns the registry and storages; `forEach<Components...>(fn)` iteration over entities that have all listed components.
5. Scene serialization: `saveScene(world, path)` and `loadScene(world, path)` with `Result` errors for malformed lines, unknown component names, and version mismatches. Unknown components in a file are an error (not silently dropped).

### B. Gameplay hot reload (module `runtime`)

1. `GameplayApi` (the C struct) and `spes_gameplay_api()` as the only export; a header `include/spes/runtime/gameplay_api.h` that is a C-compatible header (no C++ in the signatures).
2. `GameplayModule` loader: `load(path)`, `unload()`, `pollReload()` with the 0.5 s timestamp check, cross-platform (`dlopen`/`dlsym` on Linux and macOS later, `LoadLibraryW`/`GetProcAddress` on Windows). Dynamic loading goes through a platform helper in `runtime`; document where the `dlopen` flags come from.
3. A **gameplay module API version**: the module reports an ABI version; the host refuses a module with a different version (with an error).
4. A sample gameplay module `samples/editor/gameplay/` (`spes_gameplay` target, shared library) that registers a `Spinner` component and rotates `Transform` each update. Editing its rotation speed and rebuilding is the hot-reload demonstration.
5. Build the gameplay target as a shared library in CMake (`add_library(... SHARED)`) with the output directory known to the host (a CMake-generated path passed as a compile definition, like the shader directory).

### C. Minimal editor (module `editor`, executable `spes_editor`)

1. **Dear ImGui** fetched and pinned (`third_party/README.md` gets the entry), compiled in its own warnings-off translation unit.
2. **ImGui renderer** on the RHI (see decisions). Keyboard and mouse input from `InputState` feed ImGui's IO each frame.
3. **Viewport:** the scene renders through `PbrRenderer` into the viewport area (a render target sized to the panel; resize handled). The fly camera is the shared controller from `samples/common`, active only while the viewport has focus.
4. **Selection:** click in the viewport casts a ray (`Camera` inverse view-projection, using the math `inverse`), tests it against each entity's bounding box (AABB from the mesh bounds and `Transform`), and selects the nearest hit. Selection highlight is an outline or a tint through a flag in the material constants.
5. **Gizmo:** translate and rotate handles along the axes of the selected entity, drawn as ImGui lines, driven by mouse drag; rotation snaps to 15 degrees with Shift held.
6. **Hierarchy panel:** lists entities by `Name` (or index), click to select. **Property panel:** edits `Transform` fields with ImGui widgets.
7. **Log panel:** shows the `SPES_LOG_*` messages (install a log sink) and the hot-reload results.
8. **File menu:** Save and Load the scene (default path from a command-line flag).
9. The gameplay module's `onUpdate` runs once per frame; hot reload is polled by the editor each frame.

### D. Command line and smoke test

`spes_editor [--scene=<path>] [--gameplay=<path to spes_gameplay>] [--frames=N]`: `--frames=N` runs the editor deterministically (no input), with the scene loaded and the gameplay module running, then exits with code 0. Register the smoke test like the other samples (`xvfb-run -a`, exit code 77 = skip, the same `ASAN_OPTIONS`/`TSAN_OPTIONS` environment).

### E. Docs

- `docs/ecs.md`: entities, storages, the component registry, the scene file format, the versioning policy.
- `docs/hot-reload.md`: the gameplay ABI, the reload sequence, the state rules, what happens on failure, Windows temp-copy behavior, and what is deferred (shader hot reload).
- `docs/editor.md`: controls, panels, and what is not included.
- `README.md`: tick Phase E items; mark Milestone 1 complete with shader hot reload moved to Milestone 2/3.
- `third_party/README.md`: Dear ImGui.
- Version **0.11.0**.

### F. Tests (keep this set small)

1. **CPU, `scene`:** entity handles go stale after destroy and are not reused as valid; storage add, remove, get, and iteration over a view; save then load gives identical state and identical bytes on a second save; a malformed file and an unknown component name return errors.
2. **CPU, `runtime`:** a test gameplay library (a tiny shared library built by CMake in the test target) is loaded, updated, edited (a different constant in a second build), reloaded, and the reloaded behavior changes while a host-owned component value survives. A module with a mismatched ABI version is rejected.
3. **CPU, `editor`:** ray versus AABB hit test (a ray through a box hits it; a parallel miss does not; the nearest of two boxes is returned); gizmo snapping (15 degrees with Shift).
4. **The `spes_editor --frames=N` smoke test** (this covers the viewport, selection code paths on startup, the ImGui renderer, and the gameplay module loading through the real path).

Do **not** add GPU unit tests for ImGui drawing or the gizmo visuals. The smoke test is enough.

## Out of scope for v0.11.0

Shader hot reload (moved to Milestone 2/3); undo and redo; asset browser and drag-and-drop; material and light property editing beyond `Transform`; scale gizmo; multi-selection; prefabs; play-in-editor mode and a separate game binary; networking; scripting languages other than C++ (C#, Rust, Blueprints are Milestones 4 and 5); the Metal and Android backends.

## Definition of done

- Quick local check passes (section 3), GPU code has zero validation errors on lavapipe, touched files are formatted and tidy-clean.
- The hot-reload behavior is demonstrated by the test (state survives, behavior changes) and by a single manual check of the editor if the owner wants one.
- Docs, README (Milestone 1 complete, shader hot reload moved), and version updated.
- Delivered as a zip of new/changed files, the list of files to delete, and the commit title + description.
- The delivery message states what was **not** verified (Windows/MSVC hot reload and DLL locking, Wayland, real GPUs, the full compiler/sanitizer matrix left to CI, and the editor's interactive feel, which only a human can judge) and any deviation from this brief with the reason.
