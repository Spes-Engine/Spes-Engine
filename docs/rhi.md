# Render hardware interface (RHI)

The RHI (`engine/rhi`) is a thin, API-agnostic layer between the renderer and the graphics API. Backends
implement it: `engine/rhi_vulkan` today, Metal later, and private console backends outside this repository.
The goal is a small interface: a new backend should take months, not years.

## Concepts

- **Device** (`spes::rhi::Device`): creates resources and submits work. Created by a backend factory, for
  example `createVulkanDevice()`.
- **Handles**: buffers, textures, shaders, and pipelines are referred to by small generational handles
  (`BufferHandle`, ...), not pointers. A handle to a destroyed resource is detected and ignored instead of
  dangling. Default-constructed handles are invalid.
- **Command lists** (`CommandList`): record work, then `Device::submit()` runs it. Recording mistakes (a bad
  handle, a resource in the wrong state, drawing outside a render pass) are logged and make `end()` return
  an error; the bad command is never sent to the GPU.
- **Errors**: creation functions return `Result<T>`. Nothing in the RHI throws.

## Resource states

Instead of exposing API-specific barriers, resources have a `ResourceState` (`CopyDest`, `ShaderRead`,
`RenderTarget`, `DepthWrite`, ...). Call `commandList.transition(resource, newState)` and the backend emits
the right barrier. The previous state is tracked automatically, so **command lists must be submitted in the
order they were recorded**. Rendering code should not call `transition()` itself: the render graph (`docs/render-graph.md`) emits these transitions from what each pass declares it reads and writes.

## Presenting to a window: the frame loop

A swapchain (`createSwapchain`) is the set of images shown in a window. The platform layer provides the
window's native handles (`Window::nativeHandle()`); the RHI takes them as plain data (`NativeWindow`), so
the RHI never depends on the platform layer. Glue code converts one to the other (see
`samples/triangle/main.cpp`).

```cpp
Result<TextureHandle> backbuffer = device.beginFrame(swapchain);
if (!backbuffer) { /* ErrorCode::OutOfDate: resizeSwapchain(), then skip this frame */ }
CommandList& commands = *lists[device.frameSlot()];   // one list per frame in flight
commands.begin();
commands.transition(backbuffer.value(), ResourceState::RenderTarget);
// ... render into the backbuffer ...
Result<void> presented = device.endFrame(swapchain, commands);   // do not call end() yourself
```

- **Frames in flight.** The CPU may run `framesInFlight()` (2) frames ahead of the GPU. `beginFrame()` waits
  only when it would run further ahead, and guarantees the command list for `frameSlot()` is free to reuse.
- **Presenting.** `endFrame()` transitions the backbuffer to `Present`, ends and submits the list, and
  presents. If the list contained recording errors, the frame is still presented (so the swapchain stays
  consistent) and the error is returned; the discarded list's resource states are rolled back.
- **Resizing.** Use the window's *pixel* size (`pixelWidth()` / `pixelHeight()`). When the window changes,
  `beginFrame()` or `endFrame()` returns `ErrorCode::OutOfDate`; call `resizeSwapchain()` and carry on. A
  zero size (minimized window) makes `resizeSwapchain()` return `OutOfRange`: skip rendering until the
  window is visible again. Backbuffer handles change on resize, so fetch them fresh from `beginFrame()`.
- **Format.** The swapchain prefers an sRGB 8-bit format; use `swapchainInfo(swapchain).format` when
  building pipelines. Shaders write linear colors and the hardware converts.
- **Destroying resources** is safe at any time. If frames are in flight the backend keeps the native
  object alive until they finish (the handle itself becomes invalid immediately).

## Samplers, textures and bindless shading

Textures created with `TextureUsage::Sampled` and all samplers (`createSampler` / `destroySampler`, described
by `SamplerDesc`: min/mag filters, U/V address modes, max anisotropy) occupy slots in **one global bindless
descriptor set** shared by every graphics, mesh and compute pipeline (all bindings are visible to vertex,
fragment, compute, task and mesh stages):

| Set | Binding | Array | `Device::bindlessIndex()` |
|---|---|---|---|
| 0 | 0 | `Texture2D g_textures[]` | `bindlessIndex(TextureHandle)` |
| 0 | 1 | `SamplerState g_samplers[]` | `bindlessIndex(SamplerHandle)` |
| 0 | 2 | `TextureCube g_cubes[]` | `bindlessIndex(TextureHandle)` for cube textures |
| 0 | 3 | `StructuredBuffer g_frames[]` (storage buffers) | `bindlessIndex(BufferHandle)` for `BufferUsage::Storage` |
| 0 | 4 | `StructuredBuffer g_materials[]` (same slot as binding 3) | the same index, read through binding 4 |
| 0 | 5 | `Texture2DArray g_shadowArrays[]` | `bindlessIndex(TextureHandle)` for non-cube textures with `arrayLayers > 1` |
| 0 | 6 | `StructuredBuffer g_instances[]` (same slot as binding 3) | `bindlessIndex(BufferHandle)` for `BufferUsage::Storage` |
| 0 | 7 | `RWByteAddressBuffer g_commands[]` (same slot) | the same index, used for indirect draw commands |
| 0 | 8 | `RWByteAddressBuffer g_counters[]` (same slot) | the same index, used for the visible-draw counter |
| 0 | 9 | `StructuredBuffer g_meshes[]` (same slot) | the same index, used for per-mesh draw metadata |

Every `BufferUsage::Storage` buffer gets one slot bound at all six storage-buffer bindings (3, 4, 6, 7, 8, 9),
so a shader reads or writes the same buffer at whichever binding matches its declarations. Pass those indices
in push constants and index with `NonUniformResourceIndex` in Slang (see
`samples/cube/shaders/mesh_instanced.slang`). `kInvalidBindlessIndex` signals an invalid handle or full array. Slots
are recycled only after all in-flight frames that could read them have finished. Sampled textures must be in
`ResourceState::ShaderRead` when drawn (the render graph's `read()` default). Depth-array shadow maps are
sampled with `SampleLevel` and an ordinary clamp sampler plus manual comparison (no comparison sampler was
added).

## Mipmaps

`TextureDesc::mipLevels` defaults to 1; `fullMipLevels(width, height)` returns the full chain length.
`CommandList::generateMips(texture)` blits mip 0 down the chain with linear filtering and leaves the whole
texture in `ResourceState::ShaderRead`. Call it outside a render pass on a texture created with both `CopySource` and `CopyDest` usage
and currently in `CopySource` or `CopyDest`; it records an undo entry so a discarded command list
rolls the state back. Formats without
linear blit support fail with a recording error. `render::uploadTexture()` does the upload plus mip generation
in one blocking, load-time call.

Samplers use linear mip filtering over an unbounded LOD range, so trilinear sampling and `SampleLevel` both
work. `AddressMode::ClampToEdge` is used for environment and prefiltered cube maps.

## Cube maps, texture arrays and attachments

`TextureDesc::arrayLayers` (default 1) creates array images. `TextureDesc::cube = true` creates a
cube-compatible image with 6 layers, which must be square. Cube textures are sampled through the cube
bindless array (binding 2 above); other `arrayLayers > 1` textures (such as cascaded shadow maps) use
binding 5. `mipLevels` and `generateMips()` apply to every layer.

Color and depth attachments render to one subresource: `ColorAttachment::mipLevel` / `arrayLayer` and
`DepthAttachment::mipLevel` / `arrayLayer` (all default 0) select one mip and one layer, for example one
cube face or one shadow cascade. State tracking is still one `ResourceState` per whole texture, so the
caller transitions the whole texture to `RenderTarget` / `DepthWrite` for the subresources it renders and
to `ShaderRead` afterwards. The Vulkan backend creates per-subresource image views on demand and destroys
them with the texture, after the usual deferred destruction.

## Structured data for shaders

The chosen approach is **bindless storage buffers**: a buffer created with `BufferUsage::Storage` gets a slot
in set 0 (see the table above). Shaders read and write it as a `StructuredBuffer` or `RWByteAddressBuffer`
indexed with `NonUniformResourceIndex`, and the slot index travels in push constants. Buffer device addresses were not used.
`render::FrameUploadRing` (`engine/render/include/spes/render/pbr_types.h`) bump-allocates per-frame scene
constants inside one storage buffer per frame slot; materials are uploaded once as an array.

Tests can read `RGBA16F` and `RG16F` data back with `math::halfToFloat()` (`engine/math/include/spes/math/scalar.h`).

## Memory

`MemoryType::GpuOnly` is fastest for the GPU. `Upload` is CPU-writable and persistently mapped (call
`flushBuffer` after writing); `Readback` is CPU-readable (call `invalidateBuffer` before reading).
`render::uploadBuffer()` / `render::uploadTexture()` / `render::uploadMesh()` stage CPU data through an
`Upload` buffer and call the blocking `Device::submit()` — load-time only, not for per-frame uploads.

## Rendering conventions

- Dynamic rendering: there are no render pass objects; `beginRendering` takes attachments directly.
- Reverse-Z: depth 1 is the near plane and 0 is the far plane, so the default clear depth is 0 and the
  default depth compare is `GreaterEqual`. See the math conventions in the README.
- The default front face is counter-clockwise for triangles that are counter-clockwise in world space, matching
  `perspectiveReverseZ` (which flips Y for Vulkan clip space).

## Compute and indirect draws

Compute is a first-class RHI feature: `createComputePipeline(ComputePipelineDesc)` takes a compiled shader
and an entry name (a lone `[shader("compute")]` entry compiles to `"main"` in SPIR-V), plus a push constant
size up to 128 bytes; `bindComputePipeline()`, `setPushConstants()` and `dispatch(groupsX, groupsY, groupsZ)` /
`dispatchIndirect(buffer, offset)` record compute work outside a render pass. Indirect dispatch arguments are
three `u32` group counts, and the argument buffer must be in `ResourceState::IndirectArgument` with
`BufferUsage::Indirect` (or `BufferUsage::Storage` as well, when the compute shader writes them).

Storage buffers used by compute are transitioned to `ResourceState::ShaderWrite` (read/write) or
`ResourceState::ShaderRead` (read-only), which require `BufferUsage::Storage`. `clearBuffer(buffer, value)`
zeroes a buffer of size divisible by 4 while it is in `ResourceState::CopyDest` (`BufferUsage::CopyDest`),
outside a render pass — used to reset the visible-draw counter and indirect commands each frame.

Graphics pipelines can draw from GPU-written commands with `drawIndexedIndirect(args, offset, drawCount,
stride)` and, when `DeviceInfo::drawIndirectCount` is true, `drawIndexedIndirectCount(args, offset,
countBuffer, countOffset, maxDrawCount, stride)`. `DrawIndexedIndirectCommand` is the 20-byte plain struct
`{ indexCount, instanceCount, firstIndex, vertexOffset, firstInstance }`. Both the command buffer and the
count buffer must be in `ResourceState::IndirectArgument` with `BufferUsage::Indirect`; the command buffer
additionally needs `BufferUsage::Storage` when written by a compute pass. `firstInstance` is added to
`SV_VulkanInstanceID` (SPIR-V `InstanceIndex`) in the vertex shader — use `SV_VulkanInstanceID`, not
`SV_InstanceID`, when `firstInstance` carries the instance index — which can read its per-instance
transform from a bindless storage buffer.

## Mesh and task pipelines (`VK_EXT_mesh_shader`)

Mesh shaders (the optional `VK_EXT_mesh_shader` extension) draw geometry without vertex/index input
assembly, using a task → mesh → fragment pipeline instead of vertex → fragment. The API is a separate
descriptor rather than overloading `GraphicsPipelineDesc`:

- **Device feature gate:** `DeviceInfo::meshShadersSupported` is `true` only when the physical device
  exposes `VK_EXT_mesh_shader` **and** both `VkPhysicalDeviceMeshShaderFeaturesEXT::taskShader` and
  `meshShader` features are `VK_TRUE`. The extension is added to `VkDeviceCreateInfo` only in that case,
  and `taskShader`/`meshShader` are enabled through the `VkPhysicalDeviceFeatures2` `pNext` chain
  (`Vulkan11 → Vulkan12 → Vulkan13 → VkPhysicalDeviceMeshShaderFeaturesEXT`). When the extension is
  absent, nothing mesh-related is requested or enabled.
- **`MeshPipelineDesc`** (see `engine/rhi/include/spes/rhi/types.h`):
  - `taskShader` (`ShaderHandle`, optional; an invalid handle omits the task stage so mesh
    workgroups are dispatched directly from `drawMeshTasks`) and `taskEntry`
    (default `"main"`).
  - `meshShader` (**required**) and `meshEntry` (default `"main"`).
  - `fragmentShader` and `fragmentEntry` (default `"fsMain"`): required unless **depth-only**
    (`colorFormatCount == 0 && depthFormat != Format::Undefined`), in which case omitting the
    fragment shader is allowed.
  - `topology` (`TriangleList`), `cullMode` (`Back`), `frontFace` (`CounterClockwise`), `depthTest`,
    `depthWrite`, `depthCompare` (`GreaterEqual` — reverse-Z default), `blendEnable` (same alpha-blend
    preset as graphics), `colorFormats[kMaxColorAttachments]` / `colorFormatCount`, `depthFormat`,
    `pushConstantBytes` (≤ 128, multiple of 4; 0 omits push constants), `debugName`. Viewport and
    scissor are dynamic as for graphics pipelines; `vertexInput` is empty.
- **`Device::createMeshPipeline(const MeshPipelineDesc&)`** returns `Result<PipelineHandle>` with
  `PipelineKind::Mesh`. If `!device.info().meshShadersSupported` it returns **`ErrorCode::Unsupported`
  immediately** (before inspecting shader handles). `Device::destroyPipeline` destroys it like any
  other pipeline.
- **Recording rules (`CommandList`):**
  - `bindPipeline` accepts `Graphics` or `Mesh` pipelines and binds the global bindless descriptor set
    0 on `VK_PIPELINE_BIND_POINT_GRAPHICS`. It updates the tracked pipeline kind, push-constant byte
    budget and push stage mask (`TASK | MESH | FRAGMENT` for mesh pipelines).
  - `drawMeshTasks(groupsX, groupsY, groupsZ)` issues `vkCmdDrawMeshTasksEXT` and requires an active
    rendering scope (`beginRendering` / `endRendering` — dynamic rendering, render pass compatible
    with `colorFormats`/`depthFormat`), a bound `Mesh` pipeline, and non-zero group counts not
    exceeding the device's per-axis limit (`min(maxTaskWorkGroupCount, maxMeshWorkGroupCount)`).
  - `draw`, `drawIndexed`, `drawIndexedIndirect` and `drawIndexedIndirectCount` require a
    `PipelineKind::Graphics` pipeline (they reject a bound `Mesh` pipeline), while `drawMeshTasks`
    rejects `Graphics` and `Compute` pipelines. As elsewhere in the RHI, misuse is logged and makes
    `CommandList::end()` return `ErrorCode::InvalidArgument` without submitting.
  - `drawMeshTasksIndirect` is intentionally **not** exposed in v0.13.0: the task shader reads the
    GPU visible-meshlet count from a bindless buffer itself, so one non-indirect `drawMeshTasks` call
    covers a variable visible count with zero CPU readback.

## Shaders

Shaders are written in Slang and compiled to SPIR-V at build time by `spes_compile_slang()` (see
`cmake/SpesSlang.cmake` and `engine/rhi_vulkan/tests/shaders/triangle.slang`). By convention a shader file
holds the vertex entry point `vsMain` and the fragment entry point `fsMain`; one SPIR-V module is created
once and selected by name in `GraphicsPipelineDesc`. Every `[shader("...")]` entry in a file is compiled into
the same module, so compute shaders can live alongside graphics entry points. Task (`[shader("task")]`)
and mesh (`[shader("mesh")]`) shaders follow the same rule: a `.slang` file with a **single** entry point
produces a SPIR-V entry named `"main"` (regardless of the Slang function name — so `meshlet_task.slang` and
`meshlet_mesh.slang` both use `"main"`), while a file with multiple entry points keeps their explicit names
(e.g. `pbr.slang` → `"vsMain"` and `"fsMain"`, with `fsMain` shared between graphics and mesh pipelines).

## Vulkan backend (`engine/rhi_vulkan`)

- Requires **Vulkan 1.3** with dynamic rendering, synchronization2, `shaderDrawParameters`,
  `samplerAnisotropy`, and the Vulkan 1.2 descriptor-indexing features (`runtimeDescriptorArray`,
  `descriptorBindingPartiallyBound`, `descriptorBindingUpdateUnusedWhilePending`,
  `descriptorBindingSampledImageUpdateAfterBind`,
  `shaderSampledImageArrayNonUniformIndexing`) for bindless textures, and optional `drawIndirectCount`
  (reported in `DeviceInfo::drawIndirectCount`) for count-driven indirect draws. Optional
  `VK_EXT_mesh_shader` (with `taskShader` and `meshShader` features, reported in
  `DeviceInfo::meshShadersSupported`) enables `createMeshPipeline` and `drawMeshTasks`. Vulkan is loaded at runtime through
  volk, so building needs no Vulkan SDK.
- Memory comes from the Vulkan Memory Allocator (VMA).
- The best GPU is chosen automatically (discrete over integrated; software renderers last but allowed).
- `VulkanDeviceDesc::enableValidation` turns on the Khronos validation layer if installed. Validation errors
  are logged and counted (`Device::diagnosticErrorCount()`); the tests assert the count stays zero.
- `submit()` runs a list and waits for it, which suits offscreen work and tests. Interactive rendering uses
  the asynchronous frame loop above.
- Window surfaces: Win32, X11 (Xlib), Wayland, and Android (`VK_KHR_android_surface` with
  `ANativeWindow*`) are supported. The application maps `NativeWindowType::Android` to
  `NativeWindowKind::Android` with `window = ANativeWindow*` (see `samples/cube/main.cpp`).
  `VK_KHR_android_surface` is enabled at instance creation when the loader exposes it on Android.
  Platform headers are only included by `src/vulkan_surface.cpp` because they define macros
  (`None`, `Always`, ...) that clash with RHI names.
- On Android the swapchain prefers the same sRGB 8-bit formats (`BGRA8Srgb`, `RGBA8Srgb`, ...), which
  covers the formats typically exposed by Android surfaces. When the surface is destroyed and recreated,
  destroy the old swapchain (and its `VkSurfaceKHR`) and create a new one — `resizeSwapchain()` cannot
  replace a lost `ANativeWindow`.

## Metal backend (`engine/rhi_metal`)

- Implemented with the system Metal framework (`MTLDevice`, `MTLCommandQueue`, `CAMetalLayer`), no
  MoltenVK and no extra third-party dependency. Requires Metal 3 (`MTLGPUFamilyMetal3`); devices
  without it return `ErrorCode::Unsupported` at `createMetalDevice()`. Mesh shading requires macOS 13+
  (`DeviceInfo::meshShadersSupported`).
- Public C++-only factory: `rhi_metal::createMetalDevice(const MetalDeviceDesc&)`. Samples and tests
  select the backend through `rhi_backend::createDevice()` (Metal by default on macOS, Vulkan
  elsewhere; `--backend=vulkan|metal` or `SPES_GPU_BACKEND` overrides where available).
- Bindless set 0 maps to one `MTLArgumentBuffer` with the same binding numbers and field order as
  `engine/render/shaders/spes_bindless.slang`, plus `useResource` residency declarations. Push constants
  stay at `[[buffer(0)]]` and the bindless block at `[[buffer(1)]]`.
- Resource state validation, undo logging, deferred destruction and frame-slot liveness match Vulkan,
  but state transitions do not emit Metal barriers (Metal manages hazards itself). `submit()` is
  synchronous like the Vulkan backend; presentation is asynchronous with `framesInFlight() == 2`.
- Differences from Vulkan: `copyBufferToTexture` uses CPU `replaceRegion:` on shared upload buffers,
  `copyTextureToBuffer` uses generated compute readback kernels, and `drawIndexedIndirectCount` uses
  a compute compaction pass followed by one indirect indexed draw. Compute workgroup sizes come from
  the `<stem>.workgroup` sidecar produced at compile time (`.metallib` does not store `[numthreads]`).
- Window surfaces: Cocoa (`NativeWindowKind::Cocoa`, `window = NSWindow*`, obtained from SDL's
  `SDL_PROP_WINDOW_COCOA_WINDOW_POINTER`). See `docs/metal.md` and `docs/platform.md`.

## Testing without a GPU

The GPU tests run on any Vulkan 1.3 device, including the software driver Mesa lavapipe
(`mesa-vulkan-drivers`), or on a Metal 3 device on macOS. They render real images offscreen (clear
colors, an interpolated triangle) and check the pixels, with validation enabled. Machines without a
device skip these tests with a logged reason unless `SPES_REQUIRE_GPU=1` is set.

Under AddressSanitizer, leak detection is turned off for the Vulkan tests only, because the software driver's
worker threads are reported as leaks that are not ours.
