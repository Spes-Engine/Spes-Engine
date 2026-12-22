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

## Memory

`MemoryType::GpuOnly` is fastest for the GPU. `Upload` is CPU-writable and persistently mapped (call
`flushBuffer` after writing); `Readback` is CPU-readable (call `invalidateBuffer` before reading).

## Rendering conventions

- Dynamic rendering: there are no render pass objects; `beginRendering` takes attachments directly.
- Reverse-Z: depth 1 is the near plane and 0 is the far plane, so the default clear depth is 0 and the
  default depth compare is `GreaterEqual`. See the math conventions in the README.
- The default front face is counter-clockwise for triangles that are counter-clockwise in world space, matching
  `perspectiveReverseZ` (which flips Y for Vulkan clip space).

## Shaders

Shaders are written in Slang and compiled to SPIR-V at build time by `spes_compile_slang()` (see
`cmake/SpesSlang.cmake` and `engine/rhi_vulkan/tests/shaders/triangle.slang`). By convention a shader file
holds the vertex entry point `vsMain` and the fragment entry point `fsMain`; one SPIR-V module is created
once and selected by name in `GraphicsPipelineDesc`.

## Vulkan backend (`engine/rhi_vulkan`)

- Requires **Vulkan 1.3** with dynamic rendering, synchronization2, and `shaderDrawParameters`. Vulkan is
  loaded at runtime through volk, so building needs no Vulkan SDK.
- Memory comes from the Vulkan Memory Allocator (VMA).
- The best GPU is chosen automatically (discrete over integrated; software renderers last but allowed).
- `VulkanDeviceDesc::enableValidation` turns on the Khronos validation layer if installed. Validation errors
  are logged and counted (`Device::diagnosticErrorCount()`); the tests assert the count stays zero.
- `submit()` runs a list and waits for it, which suits offscreen work and tests. Interactive rendering uses
  the asynchronous frame loop above.
- Window surfaces: Win32, X11 (Xlib), and Wayland are supported. Platform headers are only included by
  `src/vulkan_surface.cpp` because they define macros (`None`, `Always`, ...) that clash with RHI names.

## Testing without a GPU

The GPU tests run on any Vulkan 1.3 device, including the software driver Mesa lavapipe
(`mesa-vulkan-drivers`). They render real images offscreen (clear colors, an interpolated triangle) and
check the pixels, with validation enabled. Machines without a device skip these tests unless
`SPES_REQUIRE_GPU=1` is set.

Under AddressSanitizer, leak detection is turned off for the Vulkan tests only, because the software driver's
worker threads are reported as leaks that are not ours.
