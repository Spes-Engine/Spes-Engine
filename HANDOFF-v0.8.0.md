# Handoff: Spes Engine v0.8.0 (content: glTF importer and asset database)

You are taking over development of **Spes Engine**, an open-source (Apache-2.0), cross-platform C++20 game engine aiming at UE5-class realistic rendering without UE's weight. This brief says what the release must contain, which rules the repo enforces, and how much verification is expected. Read all of it first.

**Usage budget matters.** An earlier release consumed most of the owner's usage limit because of excessive testing. Follow the **lean verification policy in section 3**; it overrides any urge to be exhaustive.

---

## 1. Starting point

This release builds on **v0.7.0** (textured mesh, depth, fly camera). Expect these to exist; **if the repo differs from this list, trust the repo**, and read a header before using any function in it:

| Module | What you need to know |
|---|---|
| `engine/core` | `Result<T>`/`Error`, allocators and `std::pmr` via `AllocatorResource`, logging, `SPES_ASSERT`, string utils, FNV hashing (**not** a content hash, see below), job system |
| `engine/math` | `Vec2/3/4`, `Mat3/4`, `Quat`, `lookAt`, `perspectiveReverseZ` |
| `engine/platform` | SDL3 window/input, clock, and a **filesystem API** (`filesystem.h`: `pathExists`, `fileSizeBytes`, `readFileBytes`, `readFileText`, `writeFileBytes`, `writeFileText`, `createDirectories`, `listDirectory`). It has **no** atomic rename or delete yet; add them there (with tests) if you need them |
| `engine/rhi`, `engine/rhi_vulkan` | Vulkan 1.3 RHI (namespace `spes::rhi_vulkan`), bindless textures and samplers, mipmaps (`generateMips`), depth, swapchain frame loop |
| `engine/render` | render graph (`docs/render-graph.md`), `Vertex {position, normal, uv}` (32 bytes), `MeshData`/`Mesh`, upload helpers, procedural cube/plane/checkerboard, `Camera` |
| `engine/shader`, `tools/shaderc` | Slang compile/cache/reflection building block |
| `samples/triangle`, `samples/cube` | window + swapchain + render graph; the cube sample has the fly-camera controller |
| `tests/gpu` | GPU integration tests combining modules; `gpu_test_support.h` has the fixture and helpers |

**Read first:** `README.md` (conventions, roadmap), `docs/core-conventions.md`, `docs/platform.md`, `docs/rhi.md`, `docs/render-graph.md`, `docs/versioning.md`, `third_party/README.md`.

Engine conventions that matter here: right-handed, **Y-up**, camera looks down -Z, **counter-clockwise front faces**, column-major matrices with column vectors, reverse-Z depth. (glTF 2.0 uses the same handedness, up axis and winding, so **no axis or winding flip is needed**; verify with a test.)

## 2. Rules the repository enforces (CI fails otherwise)

- **Language/style:** C++20, **no exceptions, no RTTI** in engine code (tests may use them). Recoverable errors: `Result<T>`; programming errors: `SPES_ASSERT`. Naming: `PascalCase` types, `camelCase` functions/variables, `m_` members, `kPascalCase` constants, `snake_case` files, one namespace per module.
- **Memory:** no raw `new`/`delete`/`malloc` in engine code; use engine `Allocator`s and `std::pmr` containers. **`std::filesystem` can throw** (the engine has exceptions off): use the platform filesystem API or the `std::error_code` overloads.
- **Formatting:** `clang-format` **23.1.8** (`pip install clang-format==23.1.8`). CI dry-runs the whole tree (not `third_party`).
- **clang-tidy:** `.clang-tidy`, warnings as errors, over `engine/**/*.cpp`.
- **Warnings:** `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion` (+ MSVC `/W4`), plus `-Werror` in CI.
- **Layering:** `tools/check_layering.py`. `assets` may depend only on `core, math, platform`; `render` may depend on `core, math, rhi, assets, shader`. **`assets` must not know about the GPU**: it produces CPU-side data; `render` uploads it. Cross-module GPU tests go in `tests/gpu`.
- **Untrusted input:** asset files and glTF files are untrusted. Bounds-check everything, apply sane size limits, and return errors; never crash, assert, or read out of bounds on bad input.
- **Dependencies:** permissive licenses only, exact versions + SHA-256 hashes, documented in `third_party/README.md` (see how the Vulkan dependencies are fetched in `engine/rhi_vulkan/CMakeLists.txt`). Single-header C libraries compile in their own translation unit with warnings off, like `vma_impl.cpp`. Don't add a dependency unless it is on the list below or clearly needed.
- **Versioning/commits** (`docs/versioning.md`): bump `project(SpesEngine VERSION ...)` to **0.8.0**. Commit title `v0.8.0`; description has an `Added ...` and a `Fixed ...` paragraph; commits carry `Signed-off-by:`.
- **Docs:** update the relevant `docs/*.md` and tick the Phase C boxes in `README.md`.

## 3. Verification: LEAN policy (important)

Local verification is a quick sanity check; **GitHub Actions is the real test matrix** (GCC, Clang, ASan/UBSan, TSan, MSVC). Do this and only this:

1. **One** configuration: `linux-gcc-debug` with `-DSPES_WARNINGS_AS_ERRORS=ON`. Build, then run `ctest` for the modules you touched plus the sample smoke tests, with `SPES_REQUIRE_GPU=1`. Keep output quiet (errors and the summary line).
2. Run `clang-format` on files you touched and `python3 tools/check_layering.py`. Run `clang-tidy` only on `.cpp` files you added or changed.
3. GPU code must produce **zero validation errors** (tests assert `Device::diagnosticErrorCount() == 0`).
4. **Do not:** run the full compiler/sanitizer matrix, loop tests to hunt flakes, rebuild the package from scratch to prove it, take more than **one** visual check of the final sample, or read large files in full when `grep` will do.
5. If CI later reports a failure, the owner will paste the log: fix only what it shows.
6. **Write fewer, sharper tests** (listed in 5.H). No exhaustive suites.

GPU tests and samples run on Mesa lavapipe (software Vulkan: `mesa-vulkan-drivers libvulkan1 vulkan-validationlayers`; samples with `xvfb-run -a`). You cannot test Windows/MSVC, Wayland, or real GPUs: write portable code and say what you did not verify.

**Delivery:** a zip with only new/changed files (paths relative to the repo root), the list of files to delete (a zip cannot express deletions), and the commit title + description.

## 4. Lessons already learned

1. **Vulkan struct init:** use `makeInfo<VkFoo>(...)`, not `VkFoo x{STYPE}` (breaks `-Wmissing-field-initializers`).
2. **Platform headers leak macros** (X11 `None`, `Always`; Windows `min`/`max`); keep them out of general code.
3. **clang-tidy `bugprone-unchecked-optional-access`:** check `std::optional` in the same function that dereferences it.
4. **GCC release:** ignoring `warn_unused_result` functions (`write`, `fread`, ...) fails the build; `strncpy` into fixed buffers triggers `-Wstringop-truncation` (use `snprintf`).
5. **Sanitizer + software GPU:** GPU test targets set `ASAN_OPTIONS=detect_leaks=0` and `TSAN_OPTIONS=suppressions=tests/tsan.supp`; copy that pattern for any new GPU test target.
6. **Slang** is provisioned by `cmake/SpesSlang.cmake`; shaders build with `spes_compile_slang()`.
7. In a multithreaded process, between `fork()` and `exec()` do not allocate memory.
8. `clang-format` reformats `switch` labels per `.clang-format`; just run it.

---

# 5. Release v0.8.0: glTF importer and asset database

## Goal

Load a real **glTF 2.0** model from disk: an **importer** converts it into the engine's own **versioned binary asset formats**, an **asset database** stores them **content-addressed** with a **dependency graph** and an import cache, and the renderer draws the model. This is Phase C of the roadmap.

## Work items, in dependency order

### A. A strong content hash (module `core`)

FNV-1a (in `core/hash.h`) is **not** suitable for asset identity (see `docs/core-conventions.md`). Add **SHA-256** to `core` (self-contained implementation, no dependency):
- Streaming API (`update`, `finish`) plus a one-shot helper over `std::span<const u8>`.
- `ContentId` (32 bytes): equality, ordering, hashing for `std::pmr` containers, lowercase hex `toHex()` / `fromHex()` returning `Result`.
- Test with the published **NIST test vectors** (empty message, `"abc"`, the 448-bit message, plus a case that updates in several chunks).

### B. Binary asset formats (module `assets`)

Design four small formats, all **little-endian**, **versioned**, with a magic number, a header, and no pointers. Readers must validate everything and return `Result` errors for truncated, corrupt, oversized, or unsupported-version data.

| Format | Contents |
|---|---|
| **Mesh** (`.spmesh`) | vertex layout flags, vertex count, index count (32-bit indices), bounding box, then vertex data (position `Vec3`, normal `Vec3`, uv `Vec2`: the same 32-byte `Vertex` as `render`) and indices. Optional per-primitive sub-ranges are not needed: one mesh asset = one primitive |
| **Texture** (`.sptex`) | width, height, `rhi`-independent pixel format enum (RGBA8 unorm, RGBA8 sRGB), mip count, then **all mip levels precomputed** (the importer builds them on the CPU with a box filter) |
| **Material** (`.spmat`) | base-color factor and texture reference, metallic/roughness factors and texture reference, normal texture reference, emissive factor and texture reference, alpha mode, double-sided. Texture references are asset ids. v0.8.0 renders only base color (Lambert as in v0.7.0); the rest is stored for Phase D |
| **Model** (`.spmodel`) | a flat list of instances: mesh asset id, material asset id, **world transform** (the importer flattens the node hierarchy), plus the model bounding box |

Put the format definitions, readers, and writers in `engine/assets`. Document the byte layout of each format (field tables) and the **compatibility policy** (a reader rejects versions newer than it knows; the version bumps on any layout change) in `docs/assets.md`. Writers must be **deterministic** (the same input yields identical bytes).

### C. Asset database (module `assets`)

- **Content-addressed object store** under an asset root: `objects/<first 2 hex>/<remaining hex>` holding the raw bytes of each cooked asset, named by its `ContentId`. Identical content is stored once. Write files **atomically** (write a temporary file, then rename); add `renameFile`/`removeFile` to `platform/filesystem.h` (with tests) as needed.
- **Asset records** in a manifest file, kept **sorted and deterministic** and in a **human-readable, diff-friendly text format** (a simple line-based format is fine; do not add a JSON dependency just for this): per asset an `AssetId` (stable 64-bit id derived from the asset's name/path, not from its content, so references survive re-imports), type, name, `ContentId` of the cooked bytes, the list of dependency asset ids, and for imported assets the source path, the source file's `ContentId`, and an importer version number.
- **Import cache:** importing a source whose content hash and importer version match an existing record does nothing (a cache hit). A changed source or a newer importer version re-imports and updates the records.
- **Dependency graph:** `dependenciesOf(id)`, `dependentsOf(id)`, a dependency-first load order (topological order), and **cycle detection** (an error, never infinite recursion).
- **Garbage collection:** list objects no record references and remove them on request.
- **Loading:** `load...(id)` reads the object, verifies its `ContentId` matches (report corruption as an error), parses it, and returns CPU-side data. No GPU code in `assets`.
- Use `std::pmr` containers; keep it single-threaded (document it).

### D. glTF importer (module `assets`)

Parse glTF with **cgltf** (MIT, single header) and decode PNG/JPEG with **stb_image** (public domain / MIT, single header). Pin exact versions with SHA-256 hashes like the other dependencies, compile each in its own warnings-off translation unit, and list them in `third_party/README.md`. Pick the latest stable release at the time and record it.

Support:
- `.gltf` (external buffers/images, and **base64 data URIs**) and `.glb`.
- Scenes and nodes: TRS or matrix transforms, flattened to world transforms.
- Meshes with **triangle** primitives (mode 4) and attributes `POSITION`, `NORMAL`, `TEXCOORD_0`. Missing normals are generated (flat); missing UVs become zero. Indices may be u8/u16/u32 or absent.
- Materials: `pbrMetallicRoughness` (factors and base-color / metallic-roughness textures), normal texture, emissive, `alphaMode`, `doubleSided`.
- Images: PNG/JPEG via stb_image. Base-color and emissive textures are **sRGB**; the others are **linear** (decide from how the glTF material uses the image).
- Each primitive becomes a mesh asset, each material a material asset, each image a texture asset (shared images are imported once); a model asset ties them together. Record the dependency edges accordingly.

Reject with a clear error (do not guess): sparse accessors, compressed geometry (Draco, meshopt), non-triangle primitives, and glTF files with `extensionsRequired` entries you don't support. **Ignore with a logged warning**: unknown optional extensions (including `KHR_materials_*` and `KHR_texture_transform`), animations, skins, cameras, lights, additional UV sets.

Apply limits (for example maximum vertices, image dimensions, and file size) so a malicious file cannot exhaust memory.

### E. Command-line tool

`tools/assetc` (a CLI like `tools/shaderc`): `assetc import <file.gltf|file.glb> --root <asset-root>`, `assetc list --root <root>`, `assetc deps <asset-name> --root <root>`, `assetc gc --root <root>`. Print a short summary (counts, bytes, cache hits).

### F. Rendering the imported model (module `render`)

`render` loads a model through the database: for each instance upload the mesh (vertex/index buffers) and the material's base-color texture (all precomputed mips, sampled through the bindless arrays), with a small cache so shared meshes and textures upload once. Draw with the existing mesh pipeline: push constants carry the instance's MVP and the texture index. Keep it simple and document it in `docs/rendering.md` or `docs/assets.md`.

### G. Sample

`samples/model`: loads a model from an asset root given as `--assets=<root> --model=<name>` and shows it with the fly camera from `samples/cube`. Move the shared fly-camera controller into `samples/common/` (header-only) so both samples use it. `--frames=N` runs a deterministic orbit camera, resizes the window halfway, and exits.

Check in a **tiny** glTF fixture (for example a textured quad or cube with an embedded base64 buffer and a 4x4 PNG, a few KB) under `tests/data/`. The sample's smoke test imports that fixture with `assetc` at build time (a CMake custom command) into the build directory and runs the sample on it, using the same xvfb / exit code 77 / environment conventions as `samples/triangle`.

### H. Tests (keep this set small)

1. **`core`:** SHA-256 NIST vectors; `ContentId` hex round trip and bad-hex rejection.
2. **`assets` format tests (one file):** write then read each format and compare; corrupted and truncated inputs, a wrong magic number, a newer version, and absurd counts are all rejected with errors; the same input writes identical bytes twice.
3. **`assets` importer/database tests (one file), using the tiny fixture:** the import produces the expected mesh/texture/material/model counts, bounding box, texture size and mip count, material factors, and dependency edges; the model's world transform is applied; a second import is a **cache hit** (no object rewritten); changing the source invalidates the record; dependency queries, load order, **cycle detection**, and garbage collection work; a corrupted object is detected on load; the manifest is byte-identical across two fresh roots. Include a few malformed glTF inputs (truncated JSON, out-of-range accessor, missing buffer) that must produce errors.
4. **One GPU test in `tests/gpu`:** import the fixture, upload through `render`, draw offscreen, and check one pixel that depends on the fixture's texture (for example a known texel on the quad) plus the clear color; zero validation errors.
5. The `samples/model` smoke test.

### I. Docs and housekeeping

New `docs/assets.md` (formats, versioning policy, database layout and manifest format, import pipeline, how to add an importer, glTF support matrix); `README.md` (tick both Phase C boxes, build notes for `assetc`); `third_party/README.md` (cgltf, stb_image); version 0.8.0.

### Out of scope

Animation and skinning, morph targets, glTF cameras/lights, PBR shading itself (Phase D; v0.8.0 only stores PBR material data), tangent generation, texture compression (KTX2/Basis/BCn), mesh optimization and LODs, streaming or async loading, hot-reloading assets, multi-threaded import, an editor, other source formats (FBX, OBJ), and the Metal backend.

## Definition of done

- Quick local check passes (section 3), GPU code has zero validation errors, files you touched are formatted and tidy-clean.
- Docs, README roadmap, and version updated.
- Delivered as a zip of new/changed files, the list of files to delete, and the commit title + description.
- The delivery message states what was **not** verified (Windows/MSVC, Wayland, real GPUs, the full compiler/sanitizer matrix left to CI) and any deviation from this brief with the reason.
