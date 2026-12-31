# Metal backend (`engine/rhi_metal`)

The Metal backend implements the same `rhi::Device` / `rhi::CommandList` contract as
`engine/rhi_vulkan` for macOS. MoltenVK is **not** used: Metal is a system framework and adds no
third-party dependency.

## Requirements and unsupported hardware

- **macOS with a Metal 3 capable GPU**, compiled against the macOS SDK with `xcrun metal -std=metal3.0`.
- `createMetalDevice()` returns `ErrorCode::Unsupported` when `MTLCreateSystemDefaultDevice()` fails or
  the device does not report `MTLGPUFamilyMetal3` (roughly pre-2019 Macs and Intel Macs without Metal 3,
  e.g. Intel Iris/UHD 6xx and older AMD Polaris GPUs). Apple Silicon and recent Intel Macs with
  supported AMD Radeon Pro GPUs are in scope.
- Mesh shading (`MTLMeshRenderPipelineDescriptor`) additionally requires macOS 13+ and is reported in
  `DeviceInfo::meshShadersSupported`; when unavailable, the renderer uses the existing compute-culling /
  indirect draw fallback from 0.13.0.
- iOS and iPadOS are out of scope for 0.15.0 (the code avoids macOS-only APIs except where guarded).

## Concept mapping

| RHI | Metal |
|---|---|
| `rhi::Device` | `MTLDevice` + one `MTLCommandQueue` |
| `rhi::Buffer` | `MTLBuffer` (`StorageModeShared` for Upload/Readback, `StorageModePrivate` for GpuOnly) |
| `rhi::Texture` | `MTLTexture` (2D, cube, 2D array, mipmaps, depth) |
| `rhi::Sampler` | `MTLSamplerState` |
| `rhi::Shader` | `MTLLibrary` loaded from a compiled `.metallib` via `newLibraryWithData:` |
| Graphics / mesh / compute pipeline | `MTLRenderPipelineState`, `MTLMeshRenderPipelineState`, `MTLComputePipelineState` |
| Bindless set 0 | One `MTLArgumentBuffer` (two copies for presentation frames, one for offscreen submits) |
| `beginRendering` / `endRendering` | `MTLRenderCommandEncoder` from `MTLRenderPassDescriptor` |
| `copyBuffer`, `clearBuffer`, `generateMips` | `MTLBlitCommandEncoder` (`fillBuffer:`, `generateMipmapsForTexture:`) |
| `copyBufferToTexture` | `replaceRegion:` on shared upload buffers (CPU-side upload; Metal has no GPU buffer → texture blit) |
| `copyTextureToBuffer` | Generated compute readback kernels writing tightly packed bytes into a shared buffer |
| `drawIndexedIndirectCount` | Compute compaction into a scratch buffer + one indirect indexed draw |
| `submit()` | `MTLCommandBuffer` commit + `waitUntilCompleted` (synchronous, like Vulkan) |
| Swapchain | `CAMetalLayer` attached to the window's `NSView`, `presentDrawable:` |

### Bindless argument buffer

`engine/render/shaders/spes_bindless.slang` defines `SpesBindless` with a fixed field order. On Metal
it maps to one `MTLArgumentEncoder` built from `MTLArgumentDescriptor` entries:

- 64 2D textures, 16 samplers, 16 cube textures, 16 2D-array (shadow) textures, then 19 buffer arrays
  of 32 entries each. All 19 buffer arrays share a single 32-entry slot pool, matching Vulkan's set 0
  bindings 3, 4, 6..9.
- Push constants are `[[buffer(0)]]`, `SpesBindless` is `[[buffer(1)]]` (same indices as Vulkan).
- The argument buffer is re-encoded only when a bindless slot changes, and every frame encoder declares
  the argument buffer and all referenced textures/buffers with `useResource:usage:` for residency.
- Deferred destruction keeps retired Objective-C objects and bindless slots alive until every frame
  that could reference them has completed, exactly as in the Vulkan backend.

### Synchronization and validation

RHI resource state tracks the same `ResourceState` values as Vulkan and runs the same validation rules
(invalid handles, invalid state transitions, missing usage flags, empty/invalid command list calls, and
an undo log when a command list fails). Metal tracks hazards itself, so transitions do **not** emit
explicit Metal barriers; the validation still runs and an invalid command list is rejected before it is
committed. Frame liveness uses `NSCondition` + `MTLCommandBuffer` completed handlers (no `MTLEvent`),
with `framesInFlight() == 2`.

Set `MetalDeviceDesc::enableValidation` (passed by `--validation`) to enable Metal's debug layer
(`MTL_DEBUG_LAYER=1` before device creation). Metal validation messages go through `SPES_LOG_ERROR`,
increment `Device::diagnosticErrorCount()`, and are turned into a non-zero exit code by the samples and
asserted to be zero by the GPU tests. Objective-C `.mm` files are compiled with ARC (`-fobjc-arc`); no
Objective-C type appears in any public C++ header. `.mm` files are not checked by clang-tidy (which
only scans `engine/**/*.cpp`).

## Building and running

```sh
cmake --preset macos-metal-debug -DSPES_WARNINGS_AS_ERRORS=ON -DSPES_REQUIRE_SLANG=ON
cmake --build --preset macos-metal-debug
ctest --preset macos-metal-debug --output-on-failure
```

Samples pick Metal by default on macOS; `--backend=metal` selects it explicitly and `--backend=vulkan`
reports `Unsupported` (MoltenVK is not shipped). On Linux and Windows the default is Vulkan and
`--backend=metal` reports `Unsupported`. GPU tests use `SPES_GPU_BACKEND` if set and otherwise the
platform default. If no Metal device is present, GPU tests skip with a logged reason unless
`SPES_REQUIRE_GPU=1` is set.

See `docs/shaders.md` for the Slang → MSL → `.metallib` pipeline and `docs/rhi.md` for the shared
backend contract.
