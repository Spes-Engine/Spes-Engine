# Assets: binary formats, database, and glTF importer

`engine/assets` (`spes::assets`) turns source assets into versioned, CPU-side binary formats and stores
them in a content-addressed database. It depends only on `core`, `math`, and `platform` — **no RHI or
GPU code lives here**. `engine/render` uploads cooked data to the GPU; `tools/assetc` is the command-line
front end; `samples/model` renders an imported model.

All asset data is untrusted: readers validate magic, version, counts, offsets, sizes, and finiteness of
floats, and return `Result` errors instead of asserting or reading out of bounds.

## Binary formats

All four formats are **little-endian**, **versioned**, pointer-free, and **deterministic** (the same
input writes identical bytes). Each starts with a 4-byte ASCII magic read as a little-endian `u32`
followed by `u32 version = kAssetFormatVersion (2)`. Floats are IEEE-754 `f32`; `Vec2`/`Vec3`/`Vec4`
are consecutive `f32` fields; `AssetId` is `u64`; `ContentId` is 32 bytes (lowercase hex in the
manifest). `0` in an `AssetId` texture field means "no texture".

| Type | Magic bytes | u32 value | Extension |
|---|---|---|---|
| Mesh | `SPEM` | `0x4d455053` | `.spmesh` |
| Texture | `SPEX` | `0x58455053` | `.sptex` |
| Material | `SMAT` | `0x54414d53` | `.spmat` |
| Model | `SPML` | `0x4c4d5053` | `.spmodel` |

### Mesh (`SPEM`)

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | magic | u32 | `SPEM` |
| 4 | version | u32 | 2 |
| 8 | vertexLayout | u32 | `kVertexLayoutPosition \| kVertexLayoutNormal \| kVertexLayoutUv0 \| kVertexLayoutTangent` = `0xF`; any other value is rejected |
| 12 | vertexCount | u32 | 1 .. 5,000,000 |
| 16 | indexCount | u32 | 1 .. 15,000,000 (multiple of 3, indices are `u32`) |
| 20 | bounds.min | Vec3 | bounding box minimum |
| 32 | bounds.max | Vec3 | bounding box maximum |
| 44 | vertices | `vertexCount` × 48 bytes | interleaved `{position Vec3, normal Vec3, uv Vec2, tangent Vec4}` (same layout as `render::Vertex`; `tangent.w` is +1 or -1) |
| 44 + 48·vertexCount | indices | `indexCount` × u32 | each `< vertexCount` |

No trailing bytes are allowed. A mesh asset represents **one triangle primitive**.

### Texture (`SPEX`)

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | magic | u32 | `SPEX` |
| 4 | version | u32 | 2 |
| 8 | format | u32 | `0 = RGBA8Unorm` (linear), `1 = RGBA8Srgb` |
| 12 | mipCount | u32 | 1 .. 16 |
| 16 | width | u32 | mip 0 width (1 .. 8192) |
| 20 | height | u32 | mip 0 height (1 .. 8192) |
| 24 | mips | `mipCount` records | see below |

Each mip record is `{width u32, height u32, byteSize u32, pixels[byteSize]}` with
`byteSize = width · height · 4` (RGBA8). Mip `i + 1` must be exactly
`max(1, mip[i].width / 2) × max(1, mip[i].height / 2)`; **all mip levels are precomputed on the CPU**
with a box filter by the importer, so the renderer does not generate them.

### Material (`SMAT`)

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | magic | u32 | `SMAT` |
| 4 | version | u32 | 2 |
| 8 | baseColorFactor | Vec4 | linear RGBA multiplier (alpha is not the cutoff) |
| 24 | baseColorTexture | u64 | texture `AssetId` or 0 |
| 32 | metallicFactor | f32 | 0 .. 1 |
| 36 | roughnessFactor | f32 | 0 .. 1 |
| 40 | metallicRoughnessTexture | u64 | texture `AssetId` or 0; G = roughness, B = metallic |
| 48 | normalTexture | u64 | texture `AssetId` or 0 (tangent-space) |
| 56 | normalScale | f32 | normal map scale |
| 60 | emissiveFactor | Vec3 | linear RGB |
| 72 | emissiveTexture | u64 | texture `AssetId` or 0 |
| 80 | occlusionTexture | u64 | texture `AssetId` or 0; R = occlusion |
| 88 | occlusionStrength | f32 | 0 .. 1 |
| 92 | alphaMode | u8 | `0 = Opaque`, `1 = Mask`, `2 = Blend` |
| 93 | alphaCutoff | f32 | cutoff for `Mask` |
| 97 | doubleSided | u8 | 0 or 1 |

The record is 98 bytes. v0.9.0 renders the full metallic-roughness model (see `docs/rendering.md`). `Mask`
materials are alpha-tested against `alphaCutoff`. `Blend` is stored as 2 and rendered as opaque, with a logged
warning at import.

### Model (`SPML`)

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | magic | u32 | `SPML` |
| 4 | version | u32 | 2 |
| 8 | instanceCount | u32 | 0 .. 100,000 |
| 12 | bounds.min | Vec3 | world-space bounding box minimum |
| 24 | bounds.max | Vec3 | world-space bounding box maximum |
| 36 | instances | `instanceCount` × 80 bytes | see below |

Each instance record is `{mesh u64, material u64, world[16] f32}` where `world` is a column-major
4×4 **world transform** with the node hierarchy already flattened by the importer.

### Compatibility policy

`kAssetFormatVersion` bumps on **any** layout change (new field, different order, different width). The
readers accept exactly the current version: older and newer versions both return `ErrorCode::Unsupported`,
and unknown vertex-layout flags are rejected. Older versions are never reinterpreted; a converter must be
added if backward compatibility is ever needed.

v0.9.0 bumps all four formats to version 2 (the mesh gains tangents, the material gains occlusion, normal
scale and the alpha cutoff). The glTF importer's `kImporterVersion` is bumped to 2 as well, so cached
imports from version 1 fail the cache check and re-import automatically. Writers are deterministic, so a
change of version, layout, or importer logic is always visible in the content hashes.

## Database layout

The database is single-threaded and rooted at `--root`:

```
<root>/
  manifest.spm
  objects/
    <first 2 hex of ContentId>/
      <remaining 62 hex of ContentId>     # raw cooked bytes, SHA-256 named
```

`ContentId` is the SHA-256 of the cooked object bytes (`engine/core`: `computeSha256`, `toHex`,
`fromHex`). Identical content is stored once. Both objects and the manifest are written atomically
(write `<path>.tmp`, then `renameFile`), so an interrupted write never leaves a half-written file.
Every `load*` recomputes SHA-256 on read and returns an error on mismatch (corruption detection).

`manifest.spm` is a sorted, diff-friendly line-based text file. Lines beginning with `#` are comments;
each record is:

```
asset <id-hex-16> <type> "<name>" <content-hex-64> "<source-path>" <source-content-hex-64> <importer-version-hex> [dep-hex-16 ...]
```

- `id` is a stable 64-bit id derived from the asset's **name** (`assetIdFromName`, FNV-1a 64-bit),
  not from its content, so references survive re-imports.
- `type` is `mesh`, `texture`, `material`, or `model`.
- `name` and `source-path` are backslash/quote-escaped strings; `source-path` and `source-content`
  are empty (`""` and 64 zeros) for generated assets.
- Trailing hex tokens are dependency `AssetId`s.

`AssetDatabase` provides `find`, `findByName`, `dependenciesOf`, `dependentsOf`, `topologicalOrder`
(dependency-first, with cycle detection returning `ErrorCode::InvalidData`), `garbageCollect` (removes
objects unreferenced by any record), and the `load*` methods. Re-importing a source whose
`sourceContent` and importer version match an existing record is a **cache hit** and writes no object.
A re-import also prunes stale records that previously came from the same source (for example after a
material was deleted from the glTF), so no dangling assets remain.

## glTF import pipeline

1. `importGltf(path)` reads the file (up to 64 MiB) and computes its `ContentId`; an unchanged source
   with the current importer version returns `cacheHit = true` immediately.
2. `cgltf_parse` + `cgltf_validate` parse and validate the JSON/GLB, including accessor bounds against
   buffer views. Our own checks also reject sparse accessors, meshopt compression, non-triangle
   primitives, missing `POSITION`, out-of-range accessor/buffer-view/image offsets, and unsupported
   required extensions. Optional extensions, animations, skins, cameras, and extra UV sets are
   ignored with a logged warning.
3. External buffer/image URIs are percent-decoded and restricted to relative paths inside the glTF's
   directory (no `..`, no backslashes, no absolute paths). Base64 `data:` URIs and embedded GLB
   buffers/images are supported.
4. Images are decoded with `stb_image` (PNG/JPEG), capped at 4096×4096 and 64 MiB. Base color and
   emissive uses are sRGB; other uses are linear; an image used in both roles is imported as linear
   with a warning so normal/roughness data is never gamma-decoded. The mip chain is generated with a
   CPU box filter.
5. Each primitive becomes a mesh asset (missing normals are generated **flat per triangle** by
   duplicating face corners; missing UVs are zero). Each material becomes a material asset; each
   distinct image becomes one texture asset; a model asset holds one instance per visited mesh node
   with its flattened world transform and world bounds. Node traversal is cycle-guarded.
6. Records are upserted with dependency edges (model → meshes/materials, material → textures), stale
   records from the same source are pruned, and the manifest is saved atomically.

glTF 2.0 already uses right-handed Y-up coordinates and counter-clockwise front faces, matching the
engine's conventions, so no axis or winding conversion is needed.

### glTF support matrix

| Feature | v0.9.0 |
|---|---|
| `.gltf` (external files, base64 data URIs) and `.glb` | Yes |
| TRS and matrix node transforms, flattened hierarchy | Yes |
| Triangle primitives, `POSITION`, `NORMAL`, `TEXCOORD_0` | Yes |
| u8/u16/u32 or absent indices | Yes |
| Missing normals / UVs | Flat per-triangle normals / zero UVs |
| `pbrMetallicRoughness` factors and textures, normal, occlusion, emissive, `alphaMode`, `doubleSided` | Imported and rendered; `BLEND` renders as opaque with a warning |
| `TANGENT` | Read when present; otherwise generated from positions, normals and UVs (`generateTangents`); meshes without UVs get a fallback tangent |
| PNG / JPEG images, sRGB vs linear, precomputed mip chain | Yes |
| Shared images imported once | Yes |
| Sparse accessors, Draco, meshopt, `extensionsRequired`, non-triangle primitives | Rejected with an error |
| Optional `KHR_materials_*`, `KHR_texture_transform`, animations, skins, cameras, extra UV sets | Ignored with a logged warning |

### Adding an importer

Add a `Result<ImportResult> importX(...)` method to `AssetDatabase`, reuse `putObject`, `upsertRecord`,
`removeStaleRecordsForSource`, and `saveManifest`, bump `kImporterVersion` when the cooked output
changes, and add a CLI subcommand in `tools/assetc`. Keep source-format dependencies in their own
warnings-off translation units and pin their versions with SHA-256 hashes in `third_party/README.md`.

## Rendering an imported model

`render::loadModelFromDatabase(device, db, modelId, resource)` (`engine/render/src/model_loader.cpp`)
reads the model and its dependency chain through the database, then uploads to the GPU:

- Mesh vertex and index buffers are uploaded once per mesh `AssetId` (cached).
- Each material's base-color texture is uploaded via `uploadTextureMips` with **all precomputed mips**
  from the `.sptex` asset, once per texture `AssetId` (cached), registered in the bindless texture and
  sampler arrays. `RGBA8Srgb` maps to `rhi::Format::RGBA8Srgb`, `RGBA8Unorm` to `RGBA8Unorm`.
- Each model instance keeps its world transform, `MeshBuffers`, texture index, and sampler index;
  `render::makeMeshPushConstants(viewProj * world, world, textureIndex, samplerIndex)` fills the
  128-byte push constant block for `samples/cube/shaders/mesh.slang`.
- `render::destroyLoadedModel(device, loaded)` destroys the uploaded buffers, textures, and samplers;
  `device.flushDeferredDestruction()` (in the frame loop) reclaims them safely.

`tools/assetc` commands:

```
spes_assetc import <file.gltf|file.glb> --root <asset-root>
spes_assetc list --root <asset-root>
spes_assetc deps <asset-name> --root <asset-root>
spes_assetc gc --root <asset-root>
```
