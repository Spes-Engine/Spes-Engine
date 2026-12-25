# Handoff: Spes Engine v0.9.0 (the look, part 1: PBR, image-based lighting, HDR + tonemapping)

You are taking over development of **Spes Engine**, an open-source (Apache-2.0), cross-platform C++20 game engine aiming at UE5-class realistic rendering without UE's weight. This brief says what the release must contain, which rules the repo enforces, and how much verification is expected. Read all of it first.

**Usage budget matters.** An earlier release consumed most of the owner's usage limit because of excessive testing. Follow the **lean verification policy in section 3**; it overrides any urge to be exhaustive.

**Scope note.** Roadmap Phase D ("the look") has three items: PBR + IBL, cascaded shadow maps, and tonemapping + post-processing. To keep each release a one-update job, Phase D is **split in two**:
- **v0.9.0 (this brief):** PBR materials, image-based lighting, an HDR pipeline, and tonemapping.
- **v0.10.0 (later):** cascaded shadow maps, bloom, and anti-aliasing.

As part of this release, edit the Phase D lines in `README.md` to reflect the split (tick what you finish; leave shadows, bloom, and anti-aliasing for v0.10.0).

---

## 1. Starting point

This release builds on **v0.8.0** (glTF importer, binary asset formats, asset database). **If the repo differs from this list, trust the repo**, and read a header before using any function in it.

| Module | What you need to know |
|---|---|
| `engine/core` | `Result<T>`, allocators and `std::pmr` (`AllocatorResource`), logging, `SPES_ASSERT`, SHA-256 `ContentId` |
| `engine/math` | `Vec2/3/4`, `Mat3/4`, `Quat`, `lookAt`, `perspectiveReverseZ` |
| `engine/platform` | SDL3 window/input, clock, filesystem API |
| `engine/assets` | binary mesh/texture/material/model formats, asset database, glTF importer (cgltf + stb_image). Materials already store metallic/roughness, normal and emissive factors and texture references; the **mesh vertex is only position/normal/uv (32 bytes)** |
| `engine/rhi`, `engine/rhi_vulkan` | Vulkan 1.3 RHI (namespace `spes::rhi_vulkan`), bindless 2D textures and samplers (global descriptor set), mipmaps, depth, swapchain frame loop. **No compute pipelines. Textures are 2D only (no cube maps, no array layers).** |
| `engine/render` | render graph (`docs/render-graph.md`), `Vertex`, `Mesh`, upload helpers, `Camera`, procedural meshes, loading an imported model with a base-color texture |
| `engine/shader`, `tools/shaderc` | Slang compile/cache/reflection building block |
| `samples/*` | `triangle`, `cube`, `model` (+ shared fly camera in `samples/common`) |
| `tests/gpu` | GPU integration tests; `gpu_test_support.h` has the fixture and helpers |

**Read first:** `README.md` (conventions, roadmap), `docs/core-conventions.md`, `docs/rhi.md`, `docs/render-graph.md`, `docs/assets.md`, `docs/rendering.md` (if present), `docs/versioning.md`, `third_party/README.md`.

Engine conventions: right-handed, **Y-up**, camera looks down -Z, **counter-clockwise front faces**, column-major matrices with column vectors, **reverse-Z depth** (1 = near, 0 = far). **All lighting is computed in linear space**; sRGB textures are decoded by the hardware sampler, and the sRGB swapchain format encodes on write.

## 2. Rules the repository enforces (CI fails otherwise)

- **Language/style:** C++20, **no exceptions, no RTTI** in engine code (tests may use them). Recoverable errors: `Result<T>`; programming errors: `SPES_ASSERT`. Naming: `PascalCase` types, `camelCase` functions/variables, `m_` members, `kPascalCase` constants, `snake_case` files, one namespace per module.
- **Memory:** no raw `new`/`delete`/`malloc` in engine code; use engine `Allocator`s and `std::pmr` containers. `std::filesystem` can throw: use the platform filesystem API.
- **Formatting:** `clang-format` **23.1.8** (`pip install clang-format==23.1.8`). CI dry-runs the whole tree (not `third_party`).
- **clang-tidy:** `.clang-tidy`, warnings as errors, over `engine/**/*.cpp`.
- **Warnings:** `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion` (+ MSVC `/W4`), plus `-Werror` in CI.
- **Layering:** `tools/check_layering.py`. `render` may depend on `core, math, rhi, assets, shader`, not on `platform` or `rhi_vulkan`. `rhi` stays API-agnostic. Cross-module GPU tests go in `tests/gpu`.
- **Untrusted input:** asset and image files are untrusted; return errors, never crash or read out of bounds.
- **Dependencies:** permissive licenses, exact versions + SHA-256 hashes, documented in `third_party/README.md`. **No new dependency is expected in this release** (stb_image, already present, loads Radiance `.hdr` files through `stbi_loadf`).
- **Versioning/commits** (`docs/versioning.md`): bump `project(SpesEngine VERSION ...)` to **0.9.0**. Commit title `v0.9.0`; description has an `Added ...` and a `Fixed ...` paragraph; commits carry `Signed-off-by:`.
- **Docs:** update the relevant `docs/*.md` and the roadmap in `README.md`.

## 3. Verification: LEAN policy (important)

Local verification is a quick sanity check; **GitHub Actions is the real test matrix** (GCC, Clang, ASan/UBSan, TSan, MSVC). Do this and only this:

1. **One** configuration: `linux-gcc-debug` with `-DSPES_WARNINGS_AS_ERRORS=ON`. Build, then run `ctest` for the modules you touched plus the sample smoke tests, with `SPES_REQUIRE_GPU=1`. Keep output quiet (errors and the summary line).
2. Run `clang-format` on files you touched and `python3 tools/check_layering.py`. Run `clang-tidy` only on `.cpp` files you added or changed.
3. GPU code must produce **zero validation errors** (tests assert `Device::diagnosticErrorCount() == 0`).
4. **Do not:** run the full compiler/sanitizer matrix, loop tests to hunt flakes, rebuild the package from scratch to prove it, take more than **one** visual check of the final sample, or read large files in full when `grep` will do.
5. If CI later reports a failure, the owner will paste the log: fix only what it shows.
6. **Write fewer, sharper tests** (listed in 5.I). No exhaustive suites.

GPU tests and samples run on Mesa lavapipe (software Vulkan: `mesa-vulkan-drivers libvulkan1 vulkan-validationlayers`; samples with `xvfb-run -a`). You cannot test Windows/MSVC, Wayland, or real GPUs: write portable code and say what you did not verify.

**Delivery:** a zip with only new/changed files (paths relative to the repo root), the list of files to delete (a zip cannot express deletions), and the commit title + description.

## 4. Lessons already learned

1. **Vulkan struct init:** use `makeInfo<VkFoo>(...)`, not `VkFoo x{STYPE}`.
2. **Platform headers leak macros** (X11 `None`, `Always`; Windows `min`/`max`); keep them out of general code.
3. **clang-tidy `bugprone-unchecked-optional-access`:** check `std::optional` in the same function that dereferences it.
4. **GCC release:** ignoring `warn_unused_result` functions fails the build; `strncpy` into fixed buffers triggers `-Wstringop-truncation`.
5. **Sanitizer + software GPU:** GPU test targets set `ASAN_OPTIONS=detect_leaks=0` and `TSAN_OPTIONS=suppressions=tests/tsan.supp`; copy that pattern for new GPU test targets.
6. **State tracking:** the RHI tracks one `ResourceState` per whole texture. If you add new state changes to the Vulkan command list, record them in its undo log (`m_undo`).
7. **Slang** is provisioned by `cmake/SpesSlang.cmake`; shaders build with `spes_compile_slang()`. Bindless arrays use `NonUniformResourceIndex`.
8. `clang-format` reformats `switch` labels per `.clang-format`; just run it.
9. Another contributor may have changed an API since you last saw it. Read the header.

---

# 5. Release v0.9.0

## Goal

A **physically based** renderer: glTF materials (metallic/roughness, normal maps, emissive, occlusion) lit by **one directional light plus image-based lighting**, rendered into an **HDR target** and **tonemapped** to the swapchain, with the environment shown as a skybox. The release's showpiece is a sample with the classic grid of spheres (metallic across, roughness up) and any imported glTF model.

## Work items, in dependency order

### A. RHI extensions

Add exactly what the later items need, and keep the RHI API-agnostic and documented in `docs/rhi.md`.

1. **Cube maps and texture arrays.** `TextureDesc` gains `arrayLayers` (default 1) and a cube flag (6 layers, cube-compatible). Rendering must be able to target **one mip level and one layer** of a texture: extend `ColorAttachment` with `mipLevel` and `arrayLayer` (default 0). Keep the RHI's whole-texture state tracking: transition the entire texture to `RenderTarget`, render the faces and mips you need, then transition it to `ShaderRead`. `generateMips` must also work for cube maps (all layers). Create the per-subresource image views the Vulkan backend needs on demand and clean them up with the texture (respect deferred destruction).
2. **Cube sampling in the bindless set.** Add a bindless array of cube textures (a new binding in the global descriptor set) next to the 2D array, with `bindlessIndex()` working for cube textures. Samplers need trilinear filtering with clamp-to-edge and LOD control (`SampleLevel`); check what `SamplerDesc` from v0.7.0 already offers.
3. **Structured data for shaders.** PBR needs more per-frame and per-material data than 128 bytes of push constants. Pick one approach and document it: (a) bindless storage buffers in the global set (indices in push constants), or (b) buffer device address with a pointer in push constants. Either way, add a small **per-frame upload ring** helper in `render` (one upload buffer per frame slot, bump-allocated, reset when the slot's frame is known to be complete) for scene constants and per-draw data. Materials are uploaded once as an array.
4. **Float readback support for tests.** Add a tiny half-to-float conversion helper (`math` or `core`, with a test) so tests can read RGBA16F / RG16F textures back.

Compute shaders are **out of scope**: do every GPU precomputation with fullscreen-triangle fragment passes.

### B. Asset format additions

- **Tangents.** Bump the **mesh format** to add an optional tangent attribute (`Vec4`, `w` = handedness) and let the vertex-layout flags say it is present. The importer reads glTF `TANGENT` when present and otherwise **generates tangents** from positions, normals and UVs (the standard per-triangle UV-derivative method, accumulated and orthonormalized per vertex; MikkTSpace is a possible later improvement). Meshes without UVs get a fallback tangent.
- **Materials.** Bump the **material format** to add the glTF occlusion texture reference and strength, and the alpha cutoff (for `MASK`). `BLEND` is not rendered in this release (treat as opaque with a logged warning).
- The importer version number changes, so existing databases re-import automatically through the cache check. Update `docs/assets.md`: new layouts, version bump, and the compatibility policy (a reader may reject older versions, since assets are re-importable).
- Add a cheap `createSphereMeshData(...)` (UV sphere with tangents) in `render` for the sample and tests.

### C. HDR environments and the image-based lighting builder (module `render`)

Build the IBL data **at load time on the GPU** (no new asset types):
1. **Environment source.** A Radiance `.hdr` equirectangular image (`stbi_loadf`) **or** a procedural sky/constant color (the default, so CI needs no file). The procedural environment must also support a **uniform white** mode for tests.
2. **Environment cube map** (RGBA16F, with a full mip chain): render the six faces from the source.
3. **Diffuse irradiance cube map** (small, e.g. 32x32): cosine-weighted convolution of the environment.
4. **Prefiltered specular cube map** (e.g. 128x128 base with about 5 mips, one roughness per mip): GGX importance sampling.
5. **BRDF integration lookup table** (RG16F, e.g. 256x256): the split-sum scale/bias over (NdotV, roughness). It is environment-independent; build it once.

The builder is a load-time utility with a blocking submit. Because the render graph has no cube-face resources, it may drive a command list with explicit transitions directly; document that exception. Expose a small `IblEnvironment` struct (the three textures' handles and bindless indices, plus the mip count) and a function to build it from a source.

### D. Physically based shading (module `render` + Slang)

A shader implementing the **glTF 2.0 metallic-roughness model** (follow the Khronos spec): Cook-Torrance with GGX distribution, height-correlated Smith visibility, Schlick Fresnel, Lambert diffuse; `F0 = mix(0.04, baseColor, metallic)`; the roughness-squared remapping; normal mapping with the generated or imported tangents; emissive; occlusion (applied to the ambient/IBL term); alpha test for `MASK`.

Lighting: **one directional light** (direction, color, intensity; unshadowed for now, but leave an obvious place in the lighting constants and shader where v0.10.0 adds a shadow factor) plus **IBL** (diffuse irradiance, prefiltered specular via the roughness-to-mip mapping, BRDF LUT; scaled by an environment intensity). Per-frame constants carry the camera position, light, exposure, and the IBL indices; per-material data comes from the materials array.

Draw order: skybox first (reverse-Z depth: the sky writes far = 0 or uses depth-test-only with a fullscreen/cube draw; document your choice), then opaque geometry.

### E. HDR pipeline and tonemapping (module `render`)

- The scene renders into a **transient `RGBA16Float` color target** plus the depth target, through the render graph.
- A **tonemap pass** (fullscreen triangle) reads the HDR target and writes the swapchain backbuffer. Include an **exposure** control (in EV) and the operators **ACES (Narkowicz fit)** and **Reinhard**, selectable at runtime. The backbuffer is sRGB, so write **linear** values (no manual gamma).
- Keep a **CPU reference** of the operators in `render` (a plain function used by the shader's constants and by the test).

### F. Render-graph usage

Structure each frame as passes in the graph: `scene` (writes HDR color + depth), `tonemap` (reads HDR color, writes the backbuffer). If a graph feature is missing (for example you need a transient depth texture shared by two passes), extend it minimally and document it in `docs/render-graph.md`.

### G. Sample

`samples/pbr`:
- With no arguments: a **grid of spheres** (metallic 0 to 1 across, roughness 0.05 to 1 up), the procedural sky as environment and skybox, and one directional light.
- `--model=<name> --assets=<root>` shows an imported glTF instead (reuse the loading code from `samples/model`).
- `--environment=<file.hdr>` loads an HDR environment.
- Keys: fly camera (shared controller from `samples/common`), `[` / `]` exposure, `T` cycles the tonemap operator, Esc quits.
- `--frames=N`: deterministic camera, resizes the window halfway, exits. Register a smoke test like the other samples (xvfb, exit code 77 = skip, same `ASAN_OPTIONS`/`TSAN_OPTIONS` environment).

### H. Docs and housekeeping

`docs/rendering.md` (the PBR model and conventions, light and exposure units, the IBL pipeline, the HDR/tonemap chain, the constants layout, where v0.10.0 plugs shadows in); update `docs/rhi.md` (cube maps/arrays, attachment mip/layer, cube bindless array, the chosen structured-data approach), `docs/assets.md`, and `docs/render-graph.md` if you changed it; `README.md` roadmap (split Phase D as described at the top); `third_party/README.md` (no change expected); version 0.9.0.

### I. Tests (keep this set small)

1. **CPU:** tangent generation (a quad with known UVs gives the expected tangent direction and handedness) and the tonemap CPU reference (known inputs; monotonic; black stays black); the half-to-float helper; mesh format v2 and material format v2 round trips with a rejected-corruption case.
2. **GPU, one file in `tests/gpu`** (zero validation errors in all):
   - **White-furnace test:** render a smooth sphere with `baseColor = 1` in a **uniform white environment** (irradiance 1, no directional light, exposure neutral) into the HDR target and read back the center pixel. Energy conservation says the result is about 1.0: assert it is within a generous tolerance (for example +-0.08) for a dielectric at roughness 0.3 and again at roughness 0.8. This validates the irradiance map, the prefiltered map, and the BRDF LUT together.
   - **BRDF LUT sanity:** read back a few entries (for example near `NdotV = 1`, roughness near 0: scale close to 1 and bias close to 0; values stay in [0, 1]).
   - **Cube conversion:** a tiny synthetic equirectangular image with distinct colors in known directions converts to a cube map whose sampled directions match.
   - **Tonemap pass:** feed a constant HDR value through the pass and compare the output with the CPU reference (within quantization tolerance).
3. **The `samples/pbr` smoke test.**

## Out of scope for v0.9.0

Shadows, bloom, anti-aliasing and other post-processing (v0.10.0); point and spot lights, clustered lighting; screen-space ambient occlusion and reflections; alpha blending and transparency; glTF material extensions (clear coat, sheen, transmission, ...); compute shaders; baked or cooked IBL assets and reflection probes; auto-exposure and color grading; animation; the Metal backend.

## Definition of done

- Quick local check passes (section 3), GPU code has zero validation errors, files you touched are formatted and tidy-clean.
- Docs, README roadmap, and version updated.
- Delivered as a zip of new/changed files, the list of files to delete, and the commit title + description.
- The delivery message states what was **not** verified (Windows/MSVC, Wayland, real GPUs, the full compiler/sanitizer matrix left to CI) and any deviation from this brief with the reason.
