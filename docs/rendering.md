# PBR rendering, IBL, shadows, GPU culling, meshlets, bloom, tonemapping and FXAA (v0.13.0)

`engine/render` implements the glTF 2.0 metallic-roughness shading model, image-based lighting built at load time, cascaded directional shadows, GPU frustum culling with indirect draws, meshlet culling with mesh-shader and compute-fallback paths, HDR bloom, tonemapping and FXAA. All lighting is computed in **linear HDR**; sRGB decoding of material textures is done by the hardware sampler and sRGB encoding of the final image by the swapchain format. Phase D ("Look") is complete; **temporal AA (TAA) is the next AA step** (it needs motion vectors and history buffers).

## Conventions

Right-handed, Y-up, camera looks down -Z, counter-clockwise front faces, column-major matrices with column vectors, reverse-Z depth (1 at the near plane, 0 at the far plane).

Matrices are uploaded as their four columns (`Mat4::cols`) in `FrameConstants` and in the push constants. `pbr.slang` applies them with `mulCols()`, which computes `sum(col[i] * v[i])`, the same product as the CPU `Mat4 * Vec4`. The earlier `transpose(float4x4(col0, ...))` form did not render the white-furnace sphere and was replaced; the exact Slang constructor behavior behind that failure was not isolated, so the explicit form is the supported path.

## Shading model

`engine/render/shaders/pbr.slang` follows the Khronos glTF 2.0 PBR specification:

- Cook-Torrance specular: GGX NDF, height-correlated Smith visibility, Schlick Fresnel.
- Lambert diffuse, `F0 = mix(0.04, baseColor.rgb, metallic)`, roughness remapped to `roughness²` inside the NDF/visibility terms.
- Normal mapping uses the vertex tangent (`xyz` along +U, `w` = handedness) with Gram-Schmidt orthonormalization and `normalScale`; double-sided materials flip the geometric normal on back faces.
- Metallic/roughness texture uses glTF channels B (metallic) and G (roughness); occlusion uses R (glTF convention) and applies to the ambient/IBL term only; emissive is linear (`emissiveFactor * emissiveTexture`) and never occluded.
- `MASK` alpha test discards when `baseColor.a < alphaCutoff`. `BLEND` is treated as opaque with a logged warning during import.

### Lighting and units

One directional light (the only shadow caster in this release), `lightDirection` pointing **toward** the light, `lightColor` in linear radiance and `lightIntensity` as a scalar multiplier. Direct irradiance is `lightColor * lightIntensity * shadowFactor * NdotL`, where `shadowFactor` lives in `FrameConstants::lightColor.w` and is written by `pbr.slang` from the cascaded shadow PCF term (1.0 = unshadowed). **IBL is not shadowed.** There is no ambient floor: all indirect light comes from the IBL environment.

Exposure is passed in **EV** as `FrameConstants::renderParams.x`, applied as `exposed = hdrColor * 2^exposureEV` in the composite/tonemap pass. `[` / `]` adjust it by 0.5 EV in `samples/pbr`.

## Cascaded directional shadows (`engine/render/src/shadows.cpp`, `shaders/shadows.slang`)

The sun is shadowed with **4 cascades** rendered into one `D32Float` texture array (one layer per cascade, 1024×1024 by default, configurable via `ShadowSettings`). The depth-only vertex shader has no fragment output; back faces are culled to reduce self-shadowing, the depth clear is `0`, and the compare op is `GreaterEqual`.

- **Splits:** practical split scheme blending logarithmic and uniform spacing with `splitLambda = 0.8` between `camera.nearPlane` and `shadowDistance` (default 60 units). Exposed as `shadowCascadeSplits()` and in `FrameConstants::cascadePlanes[0] = (near, s1, s2, s3)`, with `cascadePlanes[1].x = shadowDistance`.
- **Matrices:** for each slice, `shadowFrustumCorners()` unprojects 8 Vulkan NDC corners with `invViewProj`; `computeShadowCascade()` transforms them into light space, fits a square axis-aligned box, **snaps its center to whole texels** so the texel grid stays still as the camera moves, and builds `orthographicReverseZ()`. The near side is extended toward the light (`nearExtension = 20`) so casters just outside the slice still shadow; the far side is padded slightly (`farExtension = 2`). Column-major light matrices are stored in `FrameConstants::cascadeViewProjCols[4][4]` and applied with `mulCols()` in Slang.
- **Reverse-Z convention (single source of truth: `engine/render/include/spes/render/shadows.h`):** depth `1` = near plane (closest to the light), `0` = far plane, clear `0`, compare `GreaterEqual`. An occluder closer to the light has a **larger** stored depth, so a receiver is lit when `receiverDepth + bias >= storedDepth`. `cascadePlanes[1].y/z/w` carry map size, constant `depthBias`, and slope `slopeBias`; `shadowParams.x` is a world-space `normalBias` scaled by `(1 - NdotL)` that shifts the lookup position toward the light. Bias is added to the receiver's depth (equivalently subtracted from the occluder's). `cascadeTexelDepthScale[cascade]` is the reverse-Z depth change across one shadow texel for unit slope, computed from the cascade's texel size and light-space depth range; the 3×3 PCF bias includes `cascadeTexelDepthScale[cascade] * slope` so neighboring taps do not self-shadow on sloped ground.
- **Filtering:** `pbr.slang` picks the cascade from view depth (row 3 of `viewProj`), samples the `Texture2DArray` bindless slot (set 0, binding 5) with `SampleLevel` and manual comparison over a 3×3 PCF kernel, and blends with the next cascade over a short band (`shadowParams.y`, default 12% of the slice) to hide seams. `frame.lightColor.w` receives the result; direct light is multiplied by it.
- **Debug:** `samples/pbr` keys `C` (cascade tint), `V` (shadows on/off), `Left`/`Right` (sun azimuth), `Up`/`Down` (sun elevation). Tinting and the shadows-enabled bit live in `FrameConstants::renderParams.w` as raw u32 bits (written with `std::bit_cast<f32>`, read with `asuint()` in Slang), not a separate pass.

## Image-based lighting (`engine/render/src/ibl.cpp`, `shaders/ibl.slang`)

IBL data is generated on the GPU **at load time** using fullscreen-triangle fragment passes (compute shaders are out of scope):

1. `IblSource` is one of `UniformWhite` (used by the white-furnace test), `ProceduralSky` (default; no asset needed), or `EquirectHdr` (linear RGBA floats from `assets::loadRadianceHdr`, which uses `stbi_loadf`).
2. **Environment cube** (`environmentCube`, 128×128 RGBA16F, full mip chain): renders six faces from the source (face order `+X, -X, +Y, -Y, +Z, -Z`) and also serves as the skybox.
3. **Diffuse irradiance cube** (`irradianceCube`, 32×32 RGBA16F): 256-sample cosine-weighted hemisphere convolution stored as `(1/pi) ∫ L cos(theta) dω`, so the shader applies no extra `1/pi`.
4. **Prefiltered specular cube** (`prefilteredCube`, 128×128 RGBA16F, 5 mips): 128-sample GGX importance sampling, one roughness per mip (`mip / (mipCount - 1)`), sampled with `SampleLevel` at `roughness * (mipCount - 1)`.
5. **BRDF integration LUT** (`brdfLut`, 256×256 RG16F): environment-independent split-sum scale/bias over `(NdotV, roughness)`, 256 samples. Built once with `buildBrdfLut()` and reused by `buildIblEnvironment()`.

`buildIblEnvironment()` submits blocking command lists and drives them with explicit whole-texture transitions (`RenderTarget` → `ShaderRead`, plus `CopySource`/`CopyDest` for mip generation) because the render graph has no cube-face resources. This is the documented exception to "the graph owns all transitions"; see `docs/render-graph.md`. `IblEnvironment` holds the texture handles and bindless indices plus `prefilteredMipCount`; `destroyIblEnvironment()` releases the environment textures (and the LUT if `ownsBrdfLut`).

Ambient IBL is `(kD * diffuseColor * irradiance + prefiltered * (F0 * brdf.x + brdf.y)) * occlusion * environmentIntensity`, with `F_ibl = fresnelSchlick(NdotV, F0)` and `kD = (1 - F_ibl) * (1 - metallic)`.

## GPU frustum culling (`engine/render/src/frustum_culling.cpp`, `src/gpu_instances.cpp`, `shaders/cull.slang`)

The scene pass can be driven entirely by the GPU. `GpuInstances` merges all meshes referenced by a scene
into one vertex/index buffer, uploads a `GpuMeshInfo` (16 bytes: `indexCount`, `firstIndex`, `vertexOffset`,
`pad`) per mesh, and owns a per-frame-slot ring of instance buffers plus persistent count and command buffers
(imported into `RenderGraph`; transient buffers are the follow-up). Each `GpuInstance` is 96 bytes: four model
matrix columns, a world-space `boundingSphere` (`xyz`, `radius`), `meshIndex`, `materialIndex`, `flags`, `pad`.

`FrustumCulling::extractPlanes(viewProj)` derives six normalized clip-space planes with inward-pointing
normals from the reverse-Z view-projection matrix (`-w <= x <= w`, `-w <= y <= w`, `0 <= z <= w`). Because
`perspectiveReverseZ` is infinite-far (`z = 0` is the far plane and `z = w` is the near plane), the near
plane is `w - z >= 0` and the sixth slot is a permissive infinite-far sentinel. `cullInstancesReference()`
is the CPU reference used by tests. `cull.slang` runs one thread per instance (`[numthreads(64, 1, 1)]`),
keeps an instance when `dot(plane.xyz, center) + plane.w + radius >= 0` for all six planes, atomically
increments the visible count with `InterlockedAdd` and writes a 20-byte `DrawIndexedIndirectCommand` whose
`firstInstance` is the instance index. Zeroed command slots are no-op draws, so the fallback path simply
issues one `drawIndexedIndirect` per instance.

The three graph passes around the scene are `cull_clear` (count and commands in `CopyDest`), `cull`
(instances and mesh info in `ShaderRead`, count and commands in `ShaderWrite`) and the `scene` pass reading
the count and commands in `IndirectArgument`. When `DeviceInfo::drawIndirectCount` is true, the scene uses
`drawIndexedIndirectCount`; otherwise it falls back to the `drawIndexedIndirect` loop. In the instanced
`pbr.slang` path, `SV_VulkanInstanceID` (SPIR-V `InstanceIndex`, which includes `firstInstance`) indexes the
bindless instance buffer, supplying the model matrix, material index and flags; the shader also uses
`nointerpolation` varyings so per-instance data reaches the fragment stage.
`PbrRenderer::Options::gpuCulling` defaults to true; CPU-driven draws remain available for comparison.
Shadow cascades remain CPU-driven. `samples/pbr` and `samples/cube` toggle GPU culling with
`G` and draw a 4096-instance grid, logging the visible count at the end of `--frames=N`.

## Meshlets, mesh shaders and compute fallback (v0.13.0)

Meshes imported from glTF carry a deterministic **meshlet** decomposition (mesh format v3, see
`docs/assets.md`): each `assets::Meshlet` has at most **64 vertices** and **124 triangles**, an entry in a
meshlet vertex-index list (mesh-level vertex indices), a packed 3-bytes-per-triangle local-index list, a
bounding sphere and a normal cone (`cone.w = sin(maxAngle)`, or `2.0` to disable cone culling). The mesh's
original `vertices` and `indices` arrays are unchanged, so v2-style indexed draws keep working. `MeshData`
carries the optional meshlet arrays (`meshlets`, `meshletVertices`, `meshletTriangles`);
`loadModelFromDatabase` copies them from the asset, and `GpuInstances` runs `generateMeshletsFromArrays`
in memory for meshes that have none (procedural primitives, legacy v2 data).

### GPU meshlet data (`GpuInstances`)

`GpuInstances::setMeshes()` concatenates all meshes' meshlet tables into persistent GPU buffers and
`upload()` builds instance-major **`GpuMeshletCandidate`** records (64 bytes, `alignas(16)`):

| Field | Meaning |
|---|---|
| `worldSphere` (`Vec4`) | world-space bounding sphere (`xyz` center, `w` radius = mesh-local radius × max column length of the instance model matrix) |
| `worldCone` (`Vec4`) | world-space cone axis (rotated/scaled by model matrix, normalized when non-degenerate) and `cone.w`; zeroed (`(0,0,0,0)`) or `cone.w = 2.0` disables cone culling |
| `instanceIndex` | index into the `GpuInstance` buffer; becomes `firstInstance` in fallback commands and the model/material lookup in the mesh shader |
| `meshletIndex` | index into the merged GPU meshlet table |
| `triangleCount` | meshlet triangle count (`indexCount = 3 * triangleCount`) |
| `flatFirstIndex` | first `u32` index of this meshlet's triangle list in the flattened meshlet index buffer |
| `vertexOffset` | base vertex offset (`int`) of this instance's mesh in the merged vertex buffer (`firstIndex`/base vertex for draws) |

The persistent GPU buffers are:
- **Merged meshlet table** (48-byte std430 records): `vertexOffset` rewritten to an offset into
  `meshletVertexIndexBuffer` and `triangleOffset` kept as the byte offset into the packed triangle buffer.
- **`meshletVertexIndexBuffer`**: concatenated `meshletVertices` (`u32` mesh-local vertex indices).
- **`meshletPackedTriangleBuffer`**: each meshlet's u8 local indices packed three per `u32` word
  (`triangleOffset / 3` indexes words).
- **`meshletSourceVertexBuffer`**: read-only byte view of the merged vertex data for the mesh shader
  (48-byte `Vertex` stride read with `ByteAddressBuffer` loads).
- **`meshletFlatIndexBuffer`** (`BufferUsage::Index`): per meshlet, `3 * triangleCount` expanded u32
  mesh-local vertex indices (`meshletVertices[m.vertexOffset + localSlot]`). This is a **derived cache**
  built once from the meshlet data for the fallback's ordinary indexed draws — never a second source of truth.
- **Per-cull outputs**: `meshletCountBuffer` (u32 visible count), `meshletCommandBuffer` (20-byte
  `DrawIndexedIndirectCommand` per visible candidate) and `meshletVisibleBuffer` (u32 candidate indices
  of the visible set, in append order), plus the bindless-indexed `meshletCandidateBuffer`.

### Culling and the two draw paths

`FrustumCulling::cullMeshletsReference(candidates, cameraPosition, frustum, resource)`
(`engine/render/src/frustum_culling.cpp`) is the CPU reference. A candidate is kept iff:

1. **Frustum sphere test:** `dot(plane.xyz, center) + plane.w + radius >= 0` for all six reverse-Z frustum planes.
2. **Normal-cone backface test:** skipped when `cone.w > 1.0f` or when the squared axis length or squared
   view-ray length is `<= 1e-12` (which makes a zeroed `worldCone` a disabled cone); otherwise compute
   `dir = normalize(center - cameraPosition)` and `axis = normalize(worldCone.xyz)` and **cull iff**
   `dot(axis, dir) > cone.w` (strict `>` so the exact boundary `dot == cone.w` is kept).

`GpuInstances` disables cone culling for an instance (`worldCone = 0`) when its model matrix is not
rotation + uniform positive scale (column lengths differ by more than `0.1%`, max scale `< 1e-6`, or
`det(upper3x3) <= 0`), because the normal cone is only conservative under uniform positive scale.

Both GPU paths run the **same** `cull_meshlets.slang` compute pass
(`[numthreads(64)]`, one thread per candidate, `MeshletCullPushConstants` 128 bytes), which applies that
exact predicate op-for-op and, via `InterlockedAdd` on the visible count, writes both the 20-byte
`DrawIndexedIndirectCommand` (`indexCount = 3*triangleCount`, `instanceCount = 1`, `firstIndex = flatFirstIndex`,
`vertexOffset`, `firstInstance = instanceIndex`) and the candidate index in `meshletVisibleBuffer`.
Because culling is shared, **both draw paths consume the identical visible set** — equivalence of the
visible meshlet set is by construction, and both match `cullMeshletsReference` (count and set; slots are
unordered because of atomic append order). Cone culling is conservative with respect to front-facing
triangles (a triangle is back-facing only if its normal points away; the fitted cone bounds all face
normals), so backface culling (`CullMode::Back`, CCW front faces) produces the same image as without cone
culling.

| Step | Compute fallback (`MeshletPath::ForceFallback`) | Mesh shader path (`MeshletPath::ForceMesh`) |
|---|---|---|
| Pipelines | `m_meshletCullPipeline` (compute `cull_meshlets`) + existing `m_pbrPipeline` (graphics `pbr.slang` `vsMain`/`fsMain`, `flags = 4`) | `m_meshletCullPipeline` + mesh pipeline (`meshlet_task` + `meshlet_mesh` + `pbr.slang` `fsMain`, created via `createMeshPipeline`) |
| Scene pass draw | `PbrRenderer::drawMeshletsIndirect`: binds merged vertex buffer + `meshletFlatIndexBuffer`, calls `drawIndexedIndirectCount` (when `gpuCullingCountDriven()`) over `meshletCommandBuffer` with `meshletCountBuffer` and maxDraws = candidate count; otherwise loops `drawIndexedIndirect` per candidate slot (cleared slots are 0-index no-ops) | `PbrRenderer::drawMeshlets`: binds the mesh pipeline and calls `drawMeshTasks(ceil(candidateCount/32), 1, 1)`. `meshlet_task.slang` (`[numthreads(32)]`) reads the GPU visible count/visible list (no CPU readback), packs up to 32 `(meshletIndex, instanceIndex, vertexOffset)` triples per group into a `TaskPayload` and calls `DispatchMesh(count, 1, 1)`. `meshlet_mesh.slang` (`[numthreads(32)]`, `outputtopology("triangle")`, `verts[64]`/`tris[124]`) emits one meshlet's vertices/triangles with `VSOutput` matching `pbr.slang` (`TEXCOORD0..5` + `nointerpolation` materialIndex/flags) so `fsMain` is shared verbatim |

The mesh pipeline reuses `pbr.slang`'s fragment shader and the global bindless set and push-constant layout
(`MeshletPushConstants` 128 bytes places `frameBufferIndex` at byte 64, `materialBufferIndex` at 68 and
`instanceBufferIndex` at 80, matching `PbrPushConstants`). `drawMeshlets` is a no-op unless
`activeMeshletPath() == MeshletPath::ForceMesh` and the mesh pipeline exists. There is no
`drawMeshTasksIndirect`: the task shader already reads the GPU visible count, so one `vkCmdDrawMeshTasksEXT`
suffices without CPU readback.

### Runtime selection (`MeshletPath`)

`PbrRendererOptions::meshletPath` (default `MeshletPath::Auto`) selects the path:
- `Auto` → `ForceMesh` when `DeviceInfo::meshShadersSupported` (`VK_EXT_mesh_shader` with `taskShader` and
  `meshShader` enabled), otherwise `ForceFallback`. `activeMeshletPath()` reports the resolved path and
  `meshletPath()` the requested option.
- `ForceFallback` → compute culling + indirect indexed draws on any device (baseline path).
- `ForceMesh` → mesh/task pipeline. `PbrRenderer::create` and `PbrRenderer::setMeshletPath` both return
  **`ErrorCode::Unsupported`** when `ForceMesh` is requested on a device without mesh shader support
  (device-level `createMeshPipeline` also returns `Unsupported` before inspecting shaders).
- `setMeshletPath` switches the path at runtime; `PbrRenderer::create` builds the compute meshlet cull
  pipeline on every device and builds the task/mesh pipeline only when `meshShadersSupported`.

### Render graph integration and `samples/pbr`

When `gpuCulling` is true, `samples/pbr` runs `cull_clear` + `cull` (0.12.0 instance-level culling) followed by
`meshlet_cull_clear` (count and command buffers in `CopyDest`) and `meshlet_cull` (candidate buffer in
`ShaderRead`; count, command and visible-index buffers written), then the `scene` pass draws the skybox and
calls `drawMeshletsIndirect` (fallback, count/commands in `IndirectArgument`) or `drawMeshlets` (mesh path,
meshlet tables/visible list/candidates in `ShaderRead`) instead of `drawInstancesIndirect`. Per-meshlet world
spheres are tested against all frustum planes, so meshlets of off-screen instances are still culled. With
`gpuCulling` off (`G` toggles it), the sample uses CPU `drawOpaque` draws. Shadow cascades are **not**
meshlet-culled or mesh-shader drawn — they keep the existing CPU-driven non-meshlet shadow draw path
(`drawOpaque` with `shadowPass = true`).

`samples/pbr` accepts `--meshlets=auto|mesh|fallback` (default `auto`; invalid values exit with an error)
and the **`M`** key cycles `Auto` → (`ForceMesh` if supported, else `ForceFallback`) → `ForceFallback` → `Auto`,
logging the active path and the CPU-reference visible meshlet count (`M` also logs it on every switch; the
end-of-run summary of `--frames=N` logs the active path and visible meshlet count). Both `spes_sample_pbr` and
`spes_sample_pbr_model` ctest smoke tests pass `--frames=8 --validation --meshlets=auto`.

### What is not culled or not done in v0.13.0

- Shadow cascades use the non-meshlet draw path (no meshlet frustum/cone culling, no mesh shaders).
- No Hi-Z / occlusion culling, no meshlet LOD or cluster hierarchies, no meshlet path for `samples/cube` or
  `samples/model` (only `samples/pbr`), and no mesh shader path for transparent materials (only the opaque
  PBR pass). Material and lighting models are unchanged.

## HDR pipeline, bloom, tonemapping and FXAA

`PbrRenderer` builds the PBR, skybox, shadow, cull and meshlet-cull pipelines (plus the meshlet mesh pipeline on mesh-shader devices) and owns the `FrameUploadRing` and read-only materials buffer. `Bloom` (`src/bloom.cpp`) and `Fxaa` (`src/fxaa.cpp`) own their fragment pipelines, clamp samplers and push-constant blocks. Each frame in `RenderGraph` has 8 passes (10 when GPU culling is enabled, 12 when GPU culling and meshlet rendering are both enabled):

1. `shadowCascade0..3`: depth-only draws into one layer each of the imported `D32Float` shadow array (see above).
1a. `cull_clear` and `cull` (optional): zero the count/command buffers, then dispatch `cull.slang` (see above).
1b. `meshlet_cull_clear` and `meshlet_cull` (optional, `samples/pbr` when GPU culling is on): zero the meshlet count/command buffers, then dispatch `cull_meshlets.slang` (see above).
2. `scene`: reads the shadow array; writes a transient `RGBA16Float` HDR color target plus a `D32Float` depth target. The fullscreen-triangle skybox runs first with depth test/write disabled, then opaque meshes with reverse-Z depth (`GreaterEqual`, clear 0) and cascade PCF shadowing — CPU-driven draws, one indirect draw from the 0.12.0 GPU culling results, meshlet fallback indirect draws, or `drawMeshTasks` meshlet draws.
3. `bloom`: reads HDR and runs a **soft-knee threshold** in linear HDR (`threshold`, `thresholdEV`, `softKnee`; effective threshold `threshold * 2^thresholdEV`), a 13-tap dual-filter downsample chain of ~5 levels and a 3×3 tent upsample chain on `RGBA16Float` render-graph transients. The result is a half-resolution bloom texture (`BloomTargets::result`). No compute shaders.
4. `composite-tonemap`: reads HDR + bloom, adds `bloom * intensity` (`0` is a no-op), applies exposure and tonemaps into a transient **linear `RGBA8Unorm`** LDR texture (`Bloom::drawComposite`). Writing linear values to a linear LDR target preserves the v0.9.0 convention; the sRGB backbuffer encodes on final write.
5. `fxaa`: reads the LDR texture and writes the backbuffer with an FXAA 3.11-style single fragment pass (luma edge detection, directional search, `quality` in [0, 1]; `enabled = false` is a plain copy).

Both tonemap entry points (`tonemap.slang` kept for the legacy `drawTonemap` path and `bloom.slang`'s composite) include `shaders/tonemap_common.slang`, which implements **ACES (Narkowicz fit)** and **Reinhard** (`TonemapOperator`, `0` and `1`). `tonemapReference()` in `engine/render/src/pbr_types.cpp` is the CPU reference used by the tests.

## Constants layout

Global bindless set 0 (see `docs/rhi.md`):

| Binding | Type | Use |
|---|---|---|
| 0 | `Texture2D g_textures[]` | 2D material, BRDF LUT and HDR color textures |
| 1 | `SamplerState g_samplers[]` | Trilinear repeat (materials) and clamp-to-edge (environment) |
| 2 | `TextureCube g_cubes[]` | Environment, irradiance and prefiltered cubes |
| 3 | `StructuredBuffer<FrameConstants> g_frames[]` | One per-frame constants block, uploaded via `FrameUploadRing` |
| 4 | `StructuredBuffer<MaterialData> g_materials[]` | Read-only array of all materials, uploaded once |
| 5 | `Texture2DArray g_shadowArrays[]` | `D32Float` cascade arrays; `bindlessIndex(TextureHandle)` for `arrayLayers > 1, cube == false` |
| 6 | `StructuredBuffer<GpuInstance> g_instances[]` | 96-byte GPU instances (vertex shader and `cull.slang`) |
| 7 | `RWByteAddressBuffer g_commands[]` | GPU-written `DrawIndexedIndirectCommand` array |
| 8 | `RWByteAddressBuffer g_counters[]` | GPU-written visible draw count |
| 9 | `StructuredBuffer<GpuMeshInfo> g_meshes[]` | 16-byte per-mesh indirect draw metadata |

Every storage buffer binding shares the same bindless slot allocation (`bindlessIndex(BufferHandle)`); push constants carry the active slot index for each. Shaders index with `NonUniformResourceIndex` on the descriptor index and an element index (`[0]` for the frame block, `input.materialIndex` for the material in the instanced path). Because all storage bindings alias the same physical descriptor slots, meshlet shaders also bind `ByteAddressBuffer` / `StructuredBuffer` arrays at bindings 3, 4, 6, 7, 8 and 9 (with `Storage` usage on every meshlet buffer) and pass the appropriate buffer's slot index in push constants (`MeshletPushConstants` / `MeshletCullPushConstants`). `FrameConstants` is 560 bytes, `MaterialData` is 80 bytes, `GpuInstance` is 96 bytes, `GpuMeshInfo` is 16 bytes and `GpuMeshletCandidate` is 64 bytes, all std430/float4 aligned; `PbrPushConstants`, `CullPushConstants`, `ShadowPushConstants`, `MeshletPushConstants` and `MeshletCullPushConstants` are 96, 128, 128, 128 and 128 bytes (the RHI push-constant limit is 128).

`FrameConstants` carries `viewProjCols[4]`, `invViewProjCols[4]`, `cameraPosition.xyz` + `environmentIntensity`, `lightDirection.xyz` + `lightIntensity`, `lightColor.rgb` + `shadowFactor`, `renderParams` (`exposureEV`, `tonemapOperator`, `prefilteredMipCount`, packed shadow flags), `cascadeViewProjCols[4][4]`, `cascadePlanes[2]`, `shadowParams`, `cascadeTexelDepthScale`, the shadow array/sampler indices, `cascadeCount`, and the IBL/sampler bindless indices. `MaterialData` carries linear `baseColorFactor` (alpha = `alphaCutoff`), `emissiveFactorStrength` (alpha = `occlusionStrength`), five texture bindless indices, and `params` (`metallicFactor`, `roughnessFactor`, `normalScale`, `samplerIndex`).

## Next steps beyond Phase D

Temporal AA is the next AA step: motion vectors and a history buffer are needed for reprojection, so it deserves its own release rather than bolting onto FXAA. Point/spot shadows, shadows on IBL, screen-space AO/reflections, auto-exposure and color grading are also out of scope for v0.10.0.
