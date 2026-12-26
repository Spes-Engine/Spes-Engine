# Handoff: Spes Engine v0.10.0 (the look, part 2: cascaded shadows, bloom, anti-aliasing)

You are taking over development of **Spes Engine**, an open-source (Apache-2.0), cross-platform C++20 game engine aiming at UE5-class realistic rendering without UE's weight. This brief says what the release must contain, which rules the repo enforces, and how much verification is expected. Read all of it first.

**Usage budget matters.** Earlier releases used most of the owner's usage limit on excessive testing. Follow the **lean verification policy in section 3**; it overrides any urge to be exhaustive.

**Scope.** This is the second half of roadmap Phase D. v0.9.0 delivered PBR materials, IBL, the HDR pipeline and tonemapping. v0.10.0 adds **directional cascaded shadow maps, bloom, and anti-aliasing**, and then closes Phase D in `README.md`.

---

## 1. Starting point

This release builds on **v0.9.0**. **If the repo differs from this brief, trust the repo** and read a header before using any function in it. Verify the following exist before you start, and stop to report if they don't:

| Module | What you need to know |
|---|---|
| `engine/core` | `Result<T>`, allocators, `std::pmr` (`AllocatorResource`), logging, `SPES_ASSERT`, SHA-256 `ContentId` |
| `engine/math` | `Vec2/3/4`, `Mat3/4`, `Quat`, `lookAt`, `perspectiveReverseZ`, `inverse` |
| `engine/platform` | SDL3 window/input, clock, filesystem |
| `engine/assets` | binary formats (mesh v2 with tangents, texture, material v2, model), asset database, glTF importer, HDR loader (`hdr_image.h`) |
| `engine/rhi`, `engine/rhi_vulkan` | Vulkan 1.3 RHI (`spes::rhi_vulkan`): bindless arrays (2D textures, samplers, cube textures, storage buffers at bindings 0-4 of set 0), mipmaps, depth, swapchain frame loop, **texture array layers, cube maps, and per-attachment mip/layer targeting** (added in v0.9.0). No compute pipelines |
| `engine/render` | render graph, `Mesh`, `Camera`, `PbrRenderer` (`pbr_renderer.cpp`, `pbr_types.h`: `FrameConstants`, `FrameUploadRing`, `makeFrameConstants`), `IblEnvironment` and IBL builder (`ibl.cpp`), shaders in `engine/render/shaders/` (`pbr.slang`, `ibl.slang`, `skybox.slang`, `tonemap.slang`) |
| `samples/*` | `triangle`, `cube`, `model`, `pbr` (+ shared fly camera in `samples/common`) |
| `tests/gpu` | GPU integration tests; `gpu_test_support.h` has the fixture and helpers |

**Placeholders left by v0.9.0 that you should use, not reinvent:**
- `FrameConstants.lightColor.w` is the **shadow factor** (1.0 = unshadowed) and the shader has a marked place where shadows multiply the direct light. Keep that contract.
- `FrameConstants.renderParams` holds `exposureEV`, `tonemapOperator`, `prefilteredMipCount`.
- `FrameConstants` is 224 bytes and `static_assert`ed; changing its layout means updating the shader and the assert together.

**Read first:** `README.md` (conventions, roadmap), `docs/rendering.md`, `docs/render-graph.md`, `docs/rhi.md`, `docs/assets.md`, `docs/versioning.md`, `third_party/README.md`.

Engine conventions: right-handed, **Y-up**, camera looks down -Z, **counter-clockwise front faces**, column-major matrices with column vectors, **reverse-Z depth** (1 = near, 0 = far, clear 0, compare `GreaterEqual`). **All lighting is linear HDR**; tonemapping and sRGB encoding happen in the tonemap pass.

## 2. Rules the repository enforces (CI fails otherwise)

- **Language/style:** C++20, **no exceptions, no RTTI** in engine code (tests may use them). Recoverable errors: `Result<T>`; programming errors: `SPES_ASSERT`. Naming: `PascalCase` types, `camelCase` functions/variables, `m_` members, `kPascalCase` constants, `snake_case` files, one namespace per module.
- **Memory:** no raw `new`/`delete`/`malloc` in engine code; use engine `Allocator`s and `std::pmr`. `std::filesystem` can throw: use the platform API.
- **Formatting:** `clang-format` **23.1.8** (`pip install clang-format==23.1.8`). CI dry-runs the whole tree except `third_party`.
- **clang-tidy:** `.clang-tidy`, warnings as errors, over `engine/**/*.cpp`. Known findings to avoid: `performance-move-const-arg` on trivially copyable types, and `bugprone-implicit-widening-of-multiplication-result` (cast before multiplying `u32` sizes).
- **Warnings:** `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion` (+ MSVC `/W4`), plus `-Werror` in CI. Range-for over pairs must bind `const auto&`.
- **Layering:** `tools/check_layering.py`. `render` may depend on `core, math, rhi, assets, shader`, not on `platform` or `rhi_vulkan`. `rhi` stays API-agnostic. Cross-module GPU tests go in `tests/gpu`.
- **Untrusted input:** assets and images are untrusted; return errors, never crash.
- **Dependencies:** permissive licenses, exact versions + SHA-256 hashes, documented in `third_party/README.md`. **No new dependency is expected** in this release.
- **Versioning/commits** (`docs/versioning.md`): bump `project(SpesEngine VERSION ...)` to **0.10.0**. Commit title `v0.10.0`; description has an `Added ...` and a `Fixed ...` paragraph. Commits carry `Signed-off-by:`.
- **Docs:** update `docs/rendering.md` and the other docs you touch; tick the Phase D boxes in `README.md`.

## 3. Verification: LEAN policy (important)

Local verification is a quick sanity check; **GitHub Actions is the real test matrix** (GCC, Clang, ASan/UBSan, TSan, MSVC). Do this and only this:

1. **One** configuration: `linux-gcc-debug` with `-DSPES_WARNINGS_AS_ERRORS=ON`. Build, then `SPES_REQUIRE_GPU=1 ctest --preset linux-gcc-debug` with quiet output (failures and the summary line only).
2. Run `clang-format` on files you touched and `python3 tools/check_layering.py`. Run `clang-tidy` only on `.cpp` files you added or changed.
3. GPU code must produce **zero validation errors** (tests assert `Device::diagnosticErrorCount() == 0`).
4. **Do not:** run the full compiler/sanitizer matrix, loop tests to hunt flakes, rebuild the package from scratch, take more than **one** visual check of the final sample, or read large files in full when `grep` will do.
5. If CI later reports a failure, the owner pastes the log: fix only what it shows.
6. **Write fewer, sharper tests** (see 5.H).

GPU tests and samples run on Mesa lavapipe (`mesa-vulkan-drivers libvulkan1 vulkan-validationlayers`; samples under `xvfb-run -a`). You cannot test Windows/MSVC, Wayland, or real GPUs: say so in the delivery.

**Delivery:** a zip with only new/changed files (paths relative to the repo root), the list of files to delete, and the commit title + description.

## 4. Lessons already learned (read these; they cost real time)

1. **Do not construct Slang matrices from vectors** (`float4x4(c0, c1, c2, c3)`) and then `transpose` them to match the CPU layout. The constructor's argument orientation was not what the code assumed, and the result was a silently off-screen mesh that looked like a shader bug (in v0.9.0 the white-furnace test read the clear color). **Apply matrices explicitly as column combinations**, matching the CPU `Mat4 * Vec4` definition: `c0*v.x + c1*v.y + c2*v.z + c3*v.w`. A small helper like `mulCols` in `pbr.slang` does this.
2. **Diagnose data-versus-math by gating**: if output is the clear color, first draw with a fixed position (bypassing the matrices) to prove the pipeline draws, then gate on whether the buffer data is nonzero. This found the v0.9.0 bug in three runs.
3. **A passing build is not a passing release.** Build the GPU test target with the warnings-as-errors flag before running it; earlier a `range-loop-copy` warning broke the build after the summary claimed it was clean.
4. **Vulkan struct init:** use `makeInfo<VkFoo>(...)`.
5. **Platform headers leak macros** (X11 `None`, `Always`; Windows `min`/`max`); keep them out of general code.
6. **clang-tidy `bugprone-unchecked-optional-access`:** check `std::optional` in the same function that dereferences it.
7. **Sanitizers + software GPU:** GPU test targets set `ASAN_OPTIONS=detect_leaks=0` and `TSAN_OPTIONS=suppressions=tests/tsan.supp`; copy that pattern.
8. **State tracking:** the RHI tracks one `ResourceState` per whole texture; per-layer and per-mip targets are rendered inside a whole-texture `RenderTarget` state. New state changes in the Vulkan command list go in its undo log (`m_undo`).
9. **Slang** is provisioned by `cmake/SpesSlang.cmake`; shaders build with `spes_compile_slang()`.
10. Another contributor may have changed an API. Read the header.

---

# 5. Release v0.10.0

## Goal

Finish the look: a **directional sun with cascaded shadow maps** (soft, stable, and correct with reverse-Z), a **bloom** post effect on the HDR target, and **FXAA** anti-aliasing after tonemapping. Then mark Phase D complete. The showpiece is `samples/pbr` (spheres and models) with a visible sun shadow, bloom on the bright highlights, and smooth edges.

## Decisions (already made; do not re-open without reason)

- **Shadows:** 4 cascades, a depth-only pass per cascade into one **`D32Float` texture array** (one layer per cascade, via the attachment layer support from v0.9.0). Practical reverse-Z handling is covered in item C. Single light only; the sun is the only shadow caster in this release.
- **Bloom:** threshold + a dual-filter down/up chain (about 5 levels) on fragment passes, on a **`RGBA16Float`** transient. It is added to the HDR color **before** tonemapping. Compute shaders are out of scope.
- **Anti-aliasing:** **FXAA** (single fragment pass) on the tonemapped output. **Temporal AA (TAA) is out of scope**: it needs motion vectors and history buffers, which deserve their own release. Document this as the next AA step.
- **Render graph:** the frame becomes `shadowCascade0..3` (depth-only, writes layers), `scene` (reads the shadow array; writes HDR + depth), `bloom` (reads HDR; writes a bloom texture), `composite-tonemap` (reads HDR + bloom; writes a **transient LDR `RGBA8`** texture), `fxaa` (reads LDR; writes the backbuffer). Use the graph's culling for anything unused.

## Work items, in dependency order

### A. RHI: depth-array sampling and comparison (if needed)

- Verify what the shadow sampling needs: a sampler for **depth comparison** or a manual PCF in the shader (the shader reading depth with `Load`/`SampleLevel` plus manual comparison is simpler and avoids a new sampler type; pick it unless you have a reason). If you add a comparison sampler, add it to `SamplerDesc` and document it in `docs/rhi.md`.
- The shadow map is sampled through the bindless **2D-array** access. Bindless 2D arrays are not defined yet: add a bindless slot for **texture arrays** (a new binding in set 0, following the same pattern as the cube binding from v0.9.0), with `bindlessIndex()` working for array textures. The shader indexes layers explicitly.
- Shadow map textures must end in `ShaderRead` for the scene pass; the graph's transitions handle this.

### B. Cascaded shadow maps (module `render`)

1. **Cascade splits:** practical split scheme (blend of logarithmic and uniform, lambda about 0.8) over the camera's near to a configurable shadow distance (default about 60 units). Expose the split planes as data so tests can check them.
2. **Cascade matrices:** for each cascade, take the camera frustum slice's 8 corners (use the existing `invViewProj` logic or a frustum built from the camera), transform to light space, fit an **axis-aligned bounding box**, **snap the box to texel increments** to stop shimmering when the camera moves, and build an **orthographic projection** that stays **reverse-Z** (near and far swapped so that depth 1 = near). Document the choice of near/far padding (extend the near side toward the light so casters outside the slice still shadow).
3. **Shadow pass:** depth-only pipeline (no fragment output; a fragment shader is not needed), depth clear 0, compare `GreaterEqual`, back-face or front-face culling chosen and documented to suppress acne. Each cascade draws the scene's opaque meshes with its own light matrix, passed through push constants or `FrameConstants` (add `cascadeViewProjCols[4][4]` and split distances, updating the layout assert).
4. **Sampling in `pbr.slang`:** pick the cascade by view depth, transform the world position into that cascade's light space, and compute a **PCF** term (for example a 3x3 or 5x5 kernel, bilinear-weighted) with a **normal-offset and slope-scaled bias**. Blend between neighboring cascades over a short band to hide seams. The result is multiplied into `lightColor.w` (the shadow factor) so the direct term is attenuated. IBL is **not** shadowed in this release (state that explicitly).
5. **Debug:** an optional view mode that tints each cascade (useful in the sample; a sample key, not a separate pass).

### C. Reverse-Z caveats (read before writing item B)

Reverse-Z moves precision to the near plane, which is fine for the camera and works for the shadow maps too if you keep the swapped near and far consistent everywhere: the depth clear, the compare op, the bias sign, and the normal-offset direction. Most shadow bugs in this release will come from one of these four being inconsistent. Write the bias sign and the compare direction in one place (a comment and a helper) and reference it from both the shadow pass and the sampling code.

### D. Bloom (module `render`)

- Threshold pass (soft knee, in linear HDR, threshold in EV or linear luminance; expose both as parameters with defaults).
- Downsample chain (dual-filter or a 13-tap box) to about 5 levels in `RGBA16Float`, then an upsample chain that accumulates back up. Final bloom texture at half resolution, sampled bilinearly during composite.
- The chain uses transient textures from the render graph, so the pool handles resize.
- Bloom intensity is a parameter; `0` must produce no visible change (test it).

### E. Composite, tonemap, and FXAA (module `render`)

- The composite pass adds bloom to HDR, applies exposure, and tonemaps (the operators from v0.9.0: ACES and Reinhard). Output a transient **LDR `RGBA8` sRGB-encoded or linear, decided and documented** (the backbuffer is sRGB, so the existing convention of writing linear values stays).
- **FXAA 3.11-style** fragment pass (luma-based edge detection and search), reading the LDR image, writing the backbuffer. Keep the implementation to a few hundred lines in Slang; include the quality setting as a parameter.
- Keep the CPU reference for the tonemap (`tonemapReference`) and extend the tests, do not duplicate it.

### F. Sample

Extend `samples/pbr` (do not create a new sample):
- The sun is controllable: keys to change its azimuth and elevation, and a shadow-debug key (cascade tint).
- Keys for bloom intensity and FXAA on/off (`B`, `F`).
- Existing keys (fly camera, `[` `]` exposure, `T` operator, Esc) still work.
- `--frames=N` remains deterministic, resizes halfway, and exits. Its smoke test continues to pass under xvfb.

### G. Docs and housekeeping

`docs/rendering.md`: add the shadow pipeline (splits, matrices, reverse-Z conventions, bias and PCF, what is not shadowed), bloom, FXAA, the new frame graph, and mark Phase D done. `docs/rhi.md`: texture-array bindless slot, any sampler additions. `docs/render-graph.md`: only if you changed the graph. `README.md`: tick Phase D, state that TAA is the next AA step. Version **0.10.0**.

### H. Tests (keep this set small)

1. **CPU, `render`:** cascade split math (splits monotonic, cover the range, endpoints at the near and the shadow distance); the cascade light matrix maps the slice's corners into the unit cube with reverse-Z depth (corner inside the cube, depth order correct); tonemap reference still passes; bloom threshold function (zero below threshold, monotonic above).
2. **GPU, one file in `tests/gpu`** (zero validation errors):
   - **Shadow test:** a box (or a sphere) occluder above a ground plane under the sun. A ground pixel directly under the occluder is shadowed (the direct term is near zero, measured by comparing with the same scene with shadows disabled by a flag); a ground pixel well away from it is lit. This also proves reverse-Z consistency.
   - **Bloom test:** a single bright HDR value produces a bloom contribution at a neighboring pixel, and bloom intensity `0` produces no change.
   - **FXAA test:** a high-contrast checker edge gets softer (the edge pixel moves toward the average), and a flat region is unchanged.
3. **The `samples/pbr` smoke test.**

## Out of scope for v0.10.0

Temporal AA (needs motion vectors and history; next AA step), MSAA, point and spot light shadows, shadows on IBL, soft shadows from area lights, contact shadows, screen-space AO and reflections, transparency, auto-exposure, color grading, compute shaders, reflection probes, animation, the Metal backend.

## Definition of done

- Quick local check passes (section 3), GPU code has zero validation errors, touched files are formatted and tidy-clean.
- Docs, README (Phase D ticked), and version updated.
- Delivered as a zip of new/changed files, the list of files to delete, and the commit title + description.
- The delivery message states what was **not** verified (Windows/MSVC, Wayland, real GPUs, the full compiler/sanitizer matrix left to CI) and any deviation from this brief with the reason.
