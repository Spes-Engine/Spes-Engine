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
followed by `u32 version`. Texture, material and model use `kAssetFormatVersion` (2); the mesh format
has its own version constant `kMeshFormatVersion` (3, with `kLegacyMeshFormatVersion = 2`) because
v0.13.0 appended a meshlet section to meshes only. Floats are IEEE-754 `f32`; `Vec2`/`Vec3`/`Vec4`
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
| 4 | version | u32 | `3` (`kMeshFormatVersion`) written; readers accept `3` and legacy `2` (`kLegacyMeshFormatVersion`) |
| 8 | vertexLayout | u32 | `kVertexLayoutPosition \| kVertexLayoutNormal \| kVertexLayoutUv0 \| kVertexLayoutTangent` = `0xF`; any other value is rejected |
| 12 | vertexCount | u32 | 1 .. 5,000,000 |
| 16 | indexCount | u32 | 1 .. 15,000,000 (multiple of 3, indices are `u32`) |
| 20 | bounds.min | Vec3 | bounding box minimum |
| 32 | bounds.max | Vec3 | bounding box maximum |
| 44 | vertices | `vertexCount` × 48 bytes | interleaved `{position Vec3, normal Vec3, uv Vec2, tangent Vec4}` (same layout as `render::Vertex`; `tangent.w` is +1 or -1) |
| 44 + 48·vertexCount | indices | `indexCount` × u32 | each `< vertexCount` |

Let `O = 44 + 48·vertexCount + 4·indexCount`. A **version 2** mesh file ends at `O` (no trailing
bytes, empty `MeshAsset::meshlets` / `meshletVertices` / `meshletTriangles` after decode). A
**version 3** mesh file appends the meshlet section at `O`, and no bytes after it:

| Offset | Field | Type | Meaning |
|---|---|---|---|
| `O + 0` | meshletCount | u32 | 1 .. indexCount (non-empty mesh with triangles always has ≥ 1 meshlet) |
| `O + 4` | meshletVertexCount | u32 | total length of `meshletVertices` (≤ 15,000,000) |
| `O + 8` | meshletTriangleByteCount | u32 | total length of `meshletTriangles` in bytes; must equal `indexCount` (3 bytes per triangle) |
| `O + 12` | meshlets | `meshletCount` × 48 bytes | `Meshlet` records, serialized field-by-field (no struct padding) |
| `O + 12 + 48·meshletCount` | meshletVertices | `meshletVertexCount` × u32 | mesh-level vertex indices, each `< vertexCount` |
| `O + 12 + 48·meshletCount + 4·meshletVertexCount` | meshletTriangles | `meshletTriangleByteCount` × u8 | 3 local vertex slots per triangle (no alignment padding) |

No trailing bytes are allowed. A mesh asset represents **one triangle primitive**.

#### `Meshlet` record (48 bytes, std430 layout)

| Field | Type | Meaning |
|---|---|---|
| `vertexOffset` | u32 | offset of this meshlet's first entry in `meshletVertices` |
| `triangleOffset` | u32 | **byte** offset of this meshlet's first triangle in `meshletTriangles` (always a multiple of 3) |
| `vertexCount` | u32 | 1 .. 64 (`kMaxMeshletVertices`) |
| `triangleCount` | u32 | 1 .. 124 (`kMaxMeshletTriangles`) |
| `boundingSphere` | Vec4 | mesh-local sphere center `xyz`, radius `w` (`>= 0`) |
| `cone` | Vec4 | mesh-local unit normal-cone axis `xyz`, `w = sin(maxAngle)` clamped to at most `0.999999`, or `w = 2.0` when cone culling is disabled (wide/degenerate cones with `minCos < 0`) |

Meshlets are stored in **tightly packed, contiguous** order: `meshlets[0].vertexOffset == 0`,
`meshlets[i].vertexOffset` equals the sum of all earlier `vertexCount`s, and likewise
`triangleOffset` accumulates `3 * triangleCount` bytes. Triangle `t` of meshlet `m` has its three
vertex slots at `meshletTriangles[m.triangleOffset + 3*t + {0,1,2}]`; each slot `s` must satisfy
`s < m.vertexCount`, and `meshletVertices[m.vertexOffset + s]` is the vertex index in `MeshAsset::vertices`.
Across all meshlets this covers every source triangle **exactly once** without duplicating source
vertices or changing `MeshAsset::vertices` / `MeshAsset::indices` (both keep their original order, so
plain indexed draws are unaffected).

Both `encodeMesh` and `decodeMesh` run `validateMeshlets` and reject (`ErrorCode::InvalidData`) out-of-range
meshlet counts/sizes, per-meshlet `vertexCount`/`triangleCount` limits violations, non-contiguous
offsets, mesh-level vertex indices `>= vertexCount`, local u8 slots `>= vertexCount`, non-finite
`boundingSphere`/`cone` floats, negative `boundingSphere.w`, and truncated or trailing data. If `mesh.meshlets` is empty, `encodeMesh` runs `generateMeshlets` into temporary arrays
first (leaving the input `MeshAsset` unmodified).

#### Meshlet generator (`engine/assets/src/meshlet_generator.cpp`)

v0.13.0 uses a **self-written deterministic greedy generator** — no third-party meshlet library is
added, so `third_party/README.md` is unchanged. It builds a CSR triangle-adjacency graph (triangles
sharing a vertex are neighbors), seeds clusters with the lowest unvisited triangle index, and grows
each cluster greedily while `vertexCount <= 64` and `triangleCount <= 124` remain satisfied. The next
candidate triangle is chosen by highest score `4·sharedVertices + dot(faceNormal, avgNormal)`
(face normal from CCW cross product), breaking ties by the smallest triangle index — fully
deterministic for the same input. Bounding spheres are centered at the cluster's average vertex
position (radius = max distance to a meshlet vertex), and the normal cone is fitted from the
normalized geometric face normals (`cone.w = sin(maxAngle)` where `minCos = cos(maxAngle)` is the
minimum `dot(normal, axis)`).

`generateMeshlets(MeshAsset&)` fills `mesh.meshlets`, `mesh.meshletVertices` and
`mesh.meshletTriangles` at import time; `generateMeshletsFromArrays(...)` is the lower-level entry
point used by `render::GpuInstances` when handed a `MeshData` without precomputed meshlets. At GPU
upload, `render::GpuInstances` concatenates per-mesh `meshlets`/`meshletVertices` and packs three u8
local indices into one u32 word per triangle (for the task/mesh path) and builds a flattened
per-meshlet u32 index buffer (mesh-local vertex indices expanded per triangle — a derived cache for
the compute fallback's ordinary `drawIndexedIndirect` draws, not a second source of truth).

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

`kAssetFormatVersion` (2) governs textures, materials and models, which bump on **any** layout change
(new field, different order, different width); those readers accept exactly `kAssetFormatVersion` and
return `ErrorCode::Unsupported` for every other version, and never reinterpret older versions.

Meshes have an explicit two-version policy because v0.13.0 only **appended** the meshlet section to
v2 (`kMeshFormatVersion = 3`, `kLegacyMeshFormatVersion = 2`, leaving `kAssetFormatVersion = 2`
unchanged):

- `encodeMesh` always writes **version 3** (generating meshlets into temporary arrays if the
  `MeshAsset` has none).
- `decodeMesh` accepts **version 3** (validating and returning the meshlet section) and **version 2**
  (returning the exact v2 vertices/indices with empty `meshlets`/`meshletVertices`/`meshletTriangles`
  and requiring the file to end immediately after `indices`). Any other version returns
  `ErrorCode::Unsupported` with a message. Callers wanting meshlets for a v2-loaded `MeshAsset` call
  `generateMeshlets` or re-`encodeMesh` it; `render::GpuInstances` also auto-generates meshlets in
  memory for meshes whose asset has none (e.g. procedural primitives).
- A **v2-only reader must not accept v3 data**: pre-0.13.0 `decodeMesh` checks `version == 2` and
  rejects `version == 3` with `ErrorCode::Unsupported` before reading any payload bytes.

v0.9.0 bumped all four formats to version 2 (the mesh gained tangents, the material gained occlusion, normal
scale and the alpha cutoff) with `kImporterVersion = 2`. v0.13.0 bumps `kImporterVersion` from 2 to **3**
so cached imports from version 2 fail the cache check and re-import automatically, storing mesh v3 with
import-time meshlets in the content-addressed cache. Writers are deterministic, so a change of version,
layout, generator or importer logic is always visible in the content hashes.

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
   duplicating face corners; missing UVs are zero) and runs `generateMeshlets` so meshlets are part
   of the imported mesh v3 asset and its content hash (import-time generation, not load-time).
   Each material becomes a material asset; each distinct image becomes one texture asset; a model
   asset holds one instance per visited mesh node with its flattened world transform and world
   bounds. Node traversal is cycle-guarded.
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
