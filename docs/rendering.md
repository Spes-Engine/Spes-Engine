# PBR rendering, IBL, HDR and tonemapping (v0.9.0)

`engine/render` implements the glTF 2.0 metallic-roughness shading model, image-based lighting built at load time, and an HDR scene → tonemap pipeline. All lighting is computed in **linear HDR**; sRGB decoding of material textures is done by the hardware sampler and sRGB encoding of the final image by the swapchain format.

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

One directional light, `lightDirection` pointing **toward** the light, `lightColor` in linear radiance and `lightIntensity` as a scalar multiplier. Direct irradiance is `lightColor * lightIntensity * shadowFactor * NdotL`, where `shadowFactor` lives in `FrameConstants::lightColor.w` and is hardcoded to `1.0` until v0.10.0 adds cascaded shadow maps. There is no ambient floor: all indirect light comes from the IBL environment.

Exposure is passed in **EV** as `FrameConstants::renderParams.x`, applied as `exposed = hdrColor * 2^exposureEV` in the tonemap pass. `[` / `]` adjust it by 0.5 EV in `samples/pbr`.

## Image-based lighting (`engine/render/src/ibl.cpp`, `shaders/ibl.slang`)

IBL data is generated on the GPU **at load time** using fullscreen-triangle fragment passes (compute shaders are out of scope):

1. `IblSource` is one of `UniformWhite` (used by the white-furnace test), `ProceduralSky` (default; no asset needed), or `EquirectHdr` (linear RGBA floats from `assets::loadRadianceHdr`, which uses `stbi_loadf`).
2. **Environment cube** (`environmentCube`, 128×128 RGBA16F, full mip chain): renders six faces from the source (face order `+X, -X, +Y, -Y, +Z, -Z`) and also serves as the skybox.
3. **Diffuse irradiance cube** (`irradianceCube`, 32×32 RGBA16F): 256-sample cosine-weighted hemisphere convolution stored as `(1/pi) ∫ L cos(theta) dω`, so the shader applies no extra `1/pi`.
4. **Prefiltered specular cube** (`prefilteredCube`, 128×128 RGBA16F, 5 mips): 128-sample GGX importance sampling, one roughness per mip (`mip / (mipCount - 1)`), sampled with `SampleLevel` at `roughness * (mipCount - 1)`.
5. **BRDF integration LUT** (`brdfLut`, 256×256 RG16F): environment-independent split-sum scale/bias over `(NdotV, roughness)`, 256 samples. Built once with `buildBrdfLut()` and reused by `buildIblEnvironment()`.

`buildIblEnvironment()` submits blocking command lists and drives them with explicit whole-texture transitions (`RenderTarget` → `ShaderRead`, plus `CopySource`/`CopyDest` for mip generation) because the render graph has no cube-face resources. This is the documented exception to "the graph owns all transitions"; see `docs/render-graph.md`. `IblEnvironment` holds the texture handles and bindless indices plus `prefilteredMipCount`; `destroyIblEnvironment()` releases the environment textures (and the LUT if `ownsBrdfLut`).

Ambient IBL is `(kD * diffuseColor * irradiance + prefiltered * (F0 * brdf.x + brdf.y)) * occlusion * environmentIntensity`, with `F_ibl = fresnelSchlick(NdotV, F0)` and `kD = (1 - F_ibl) * (1 - metallic)`.

## HDR pipeline and tonemapping

`PbrRenderer` (`engine/render/include/spes/render/pbr_renderer.h`) builds the PBR, skybox and tonemap pipelines and owns the `FrameUploadRing` and read-only materials buffer. Each frame is two passes in `RenderGraph`:

- `scene` writes a transient `RGBA16Float` HDR color target plus a `D32Float` depth target. Inside it, the fullscreen-triangle skybox runs first with depth test and write disabled (so every pixel gets a background), followed by opaque meshes with reverse-Z depth testing (`GreaterEqual`, clear depth 0).
- `tonemap` reads the HDR color and writes the sRGB swapchain backbuffer with a fullscreen triangle.

The tonemap pass takes `exposureEV` and `tonemapOperator` in `TonemapPushConstants` and writes linear values (the sRGB backbuffer encodes on write). Operators are **ACES (Narkowicz fit)** and **Reinhard** (`TonemapOperator`, `0` and `1`). `tonemapReference()` in `engine/render/src/pbr_types.cpp` is the CPU reference used by both the GPU comparison test and the shader's constants.

## Constants layout

Global bindless set 0 (see `docs/rhi.md`):

| Binding | Type | Use |
|---|---|---|
| 0 | `Texture2D g_textures[]` | 2D material, BRDF LUT and HDR color textures |
| 1 | `SamplerState g_samplers[]` | Trilinear repeat (materials) and clamp-to-edge (environment) |
| 2 | `TextureCube g_cubes[]` | Environment, irradiance and prefiltered cubes |
| 3 | `StructuredBuffer<FrameConstants> g_frames[]` | One per-frame constants block, uploaded via `FrameUploadRing` |
| 4 | `StructuredBuffer<MaterialData> g_materials[]` | Read-only array of all materials, uploaded once |

Buffers at bindings 3 and 4 share the same bindless slot allocation (`bindlessIndex(BufferHandle)`); push constants carry the active slot index for each. Shaders index with `NonUniformResourceIndex` on the descriptor index and a constant element index (`[0]` for the frame block, `g_pc.materialIndex` for the material). `FrameConstants` is 224 bytes and `MaterialData` is 80 bytes, both std430/float4 aligned; `PbrPushConstants` is 80 bytes.

`FrameConstants` carries `viewProjCols[4]`, `invViewProjCols[4]`, `cameraPosition.xyz` + `environmentIntensity`, `lightDirection.xyz` + `lightIntensity`, `lightColor.rgb` + `shadowFactor`, `renderParams` (`exposureEV`, `tonemapOperator`, `prefilteredMipCount`) and the IBL/sampler bindless indices. `MaterialData` carries linear `baseColorFactor` (alpha = `alphaCutoff`), `emissiveFactorStrength` (alpha = `occlusionStrength`), five texture bindless indices, and `params` (`metallicFactor`, `roughnessFactor`, `normalScale`, `samplerIndex`).

## Where v0.10.0 plugs in

Cascaded shadow maps belong between the direct-light evaluation in `pbr.slang` (`radiance` multiplied by `frame.lightColor.w`) and the shadow pass ahead of the `scene` pass; bloom and anti-aliasing become additional `RenderGraph` passes between `scene` and the final tonemap/present pass.
