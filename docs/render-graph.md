# Render graph

`engine/render` (`spes::render`, depends on `core`, `math`, `rhi`, `assets`, `shader`) contains a small,
single-threaded **render graph**. Passes declare which resources they read and write; the graph validates the
declarations, culls work nobody needs, emits the resource-state transitions, and manages transient textures.
Rendering code no longer calls `CommandList::transition()` by hand.

## A frame

```cpp
render::RenderGraph graph(device);                 // once; borrows the device and an allocator

// every frame:
graph.beginFrame();
render::GraphTexture backbuffer =
    graph.importTexture("backbuffer", bb, rhi::ResourceState::RenderTarget);
graph.addPass(
    "triangle",
    [&](render::PassBuilder& pass) { pass.write(backbuffer); },          // setup: declare accesses
    [&](render::PassContext& context) {                                  // execute: record commands
        rhi::RenderPassDesc desc;
        desc.colorAttachmentCount = 1;
        desc.colorAttachments[0].texture = context.texture(backbuffer);
        context.commands.beginRendering(desc);
        /* bind pipeline, draw */
        context.commands.endRendering();
    });
if (Result<void> compiled = graph.compile(); !compiled) { /* log compiled.error().message */ }
commands.begin();
graph.execute(commands);
// ... device.endFrame(swapchain, commands) or commands.end() + device.submit(commands)
```

A complete example is `samples/triangle/main.cpp`.

## Resources

Resource ids (`GraphTexture`, `GraphBuffer`) are typed and tied to the graph and the frame that created
them; an id from another graph or an earlier frame is rejected by `compile()` instead of indexing the wrong
slot.

- **Imported** resources belong to the caller: `importTexture` / `importBuffer` take the RHI handle and a
  `finalState`, the state the graph leaves the resource in at the end of the frame. For the swapchain
  backbuffer use `RenderTarget`; `Device::endFrame()` performs the `Present` transition itself.
- **Transient** textures (`createTexture`) belong to the graph. They are created when the graph executes,
  recycled from a pool, and never exist if no surviving pass uses them. There are no transient buffers yet;
  persistent buffers (for example the GPU culling count, command and instance buffers owned by
  `GpuInstances`) are imported with `importBuffer` instead.

## Passes

`addPass(name, setup, execute)`. The setup callback runs during `compile()` and declares accesses on the
`PassBuilder`:

| Call | Meaning | Default state |
|---|---|---|
| `read(resource, state)` | the pass reads it | `ShaderRead` |
| `write(resource, state)` | the pass writes it | `RenderTarget` for textures, `ShaderWrite` for buffers |
| `readWrite(resource, state)` | both | `ShaderRead` / `ShaderWrite` |
| `markSideEffect()` | never cull this pass | |

A `readWrite()` access supplies its own write within the pass (for example the multi-step bloom chain on
transients, or the atomic visible-count increment in `cull.slang`), so it does not require a producer in an
earlier pass. Buffers have no `RenderTarget` state: pass `CopyDest`, `ShaderWrite` or `IndirectArgument`
explicitly as needed. Depth passes pass `DepthWrite` / `DepthRead` explicitly. A typical 3D pass declares
its color target with `write(color)` and a transient `D32Float` depth texture (sized to match the
backbuffer) with `write(depth, rhi::ResourceState::DepthWrite)`, then attaches both to `RenderPassDesc`
with `depthAttachment.clearDepth = 0.0f` (reverse-Z) and a pipeline with `depthTest`, `depthWrite` and
`CompareOp::GreaterEqual`. See `samples/cube/main.cpp`.

The execute callback receives a `PassContext` with the `commands` list and `texture(id)` / `buffer(id)`,
which return the real RHI handles. It calls `beginRendering()`, draws, copies, dispatches compute work and
so on itself. Compute passes are ordinary passes in declaration order; a GPU culling chain is three passes:
`cull_clear` writes the count and command buffers in `CopyDest`, `cull` reads the instance/mesh buffers in
`ShaderRead` and writes the count/commands in `ShaderWrite`, and `scene` reads the count/commands in
`IndirectArgument`.

Pass records and the closures are stored in a per-frame arena (`ArenaFunction`), reset by `beginFrame()`, so
a steady-state frame does not allocate from the heap.

## Compile

`compile()` returns `Result<void>` and:

1. **Validates**: an invalid or foreign id, a pass using one resource in two incompatible ways, and a
   pass reading a transient that no earlier pass writes are errors (`InvalidArgument`, with a message).
2. **Culls**: a pass survives if it is a side-effect pass, writes an imported resource, or writes something a
   surviving pass reads. Everything else is skipped, and so are the transients only it used.
3. **Computes lifetimes**: for each transient, the first and last surviving pass that uses it.

Execution order is declaration order (the graph does not reorder passes); dependencies are checked against it.

## Execute

`execute(commands)` runs the surviving passes. Before each pass it calls `transition()` for every declared
access (the RHI skips transitions that change nothing), and after the last pass it moves imported
resources to their `finalState`. `execute()` requires a successful `compile()`.

## Transient texture pool

- A pool keyed by (width, height, mipLevels, format, usage) recycles textures across frames.
- Within one frame, transients with the same description and **non-overlapping lifetimes share one
  texture**. (This reuses the texture, it is not memory aliasing.)
- A pooled texture unused for `RenderGraph::kPoolRetentionFrames` (3) frames is destroyed. After a window
  resize the old-size textures disappear by themselves. Destruction is safe with frames in flight because the
  RHI defers it.

## Debug output

`graph.dump()` describes the compiled frame: resources, passes in order (and why a pass was culled), the
access and transition each pass makes, and the final transitions. For the triangle sample:

```
RenderGraph frame 1: 1 passes (0 culled), 1 textures, 0 buffers, 0 pooled textures
Resources:
  texture[0] "backbuffer" imported final=RenderTarget
Passes:
  pass[0] "triangle" kept
    write texture backbuffer
      transition -> RenderTarget
Final transitions:
  backbuffer -> RenderTarget
```

`spes_sample_triangle --dump-graph` prints it for the first frame.

## Testing

- `engine/render/tests`: compile, culling, validation, reuse, pool trimming, and the arena callable. The graph
  can be built **headless** (`RenderGraph(allocator)`): transients get synthetic handles, so this logic is
  tested without a GPU against a recording `CommandList`.
- `tests/gpu/test_render_graph_gpu.cpp`: real passes on a Vulkan device (software driver in CI), with
  validation on: a transient written by one pass and copied out by another, a culled pass that never runs, a
  Slang-compiled triangle drawn into a transient, texture reuse across frames, and pool release after a resize.

## Limitations (v1)

No pass reordering, no real memory aliasing, no async compute, no multi-threaded recording, no transient
buffers, and no automatic multisample resolve. Single queue.
