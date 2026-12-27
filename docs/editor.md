# Minimal editor (`engine/editor`, `samples/editor`)

`spes_editor` is a small Dear ImGui editor built on the existing `PbrRenderer` and RHI. Dear ImGui 1.92.4 is fetched and SHA-256 verified at configure time and compiled in its own warnings-off static library; the editor uses its own ImGui renderer (`ImguiRenderer`) on the engine RHI — one vertex/index buffer pair per frame slot, one font texture in the bindless 2D array, and one pipeline — rather than ImGui's Vulkan backend, avoiding a second Vulkan loader in the process.

## Command line and smoke test

```
spes_editor [--scene=<path>] [--gameplay=<path to spes_gameplay>] [--frames=N] [--validation]
```

`--frames=N` runs deterministically without input (loading the scene and running gameplay each frame) and exits with 0. The CTest smoke test runs this mode under `xvfb-run -a` with the usual sanitizer environment; exit code 77 means skipped (no window system or Vulkan device).

## Panels and controls

- **Viewport:** renders the scene through `PbrRenderer` into a panel-sized `RGBA16Float` HDR target, tonemaps to a transient `RGBA8Srgb` display target and shows it as an ImGui image. The fly camera (WASD + right-drag, shared with `samples/common`) is active only when the viewport has focus.
- **Selection:** click in the viewport to cast a ray through `Camera`'s inverse view-projection against each entity's world-space AABB (derived from mesh bounds and `Transform`); the nearest hit is selected and tinted via the material constants.
- **Gizmo:** translate and rotate handles along the selected entity's axes, driven by mouse drag; rotation/translation snaps with Shift held. `G` switches between translate and rotate.
- **Hierarchy:** lists entities by `Name` (or index), click to select.
- **Properties:** edits the selected entity's `Transform` fields.
- **Log:** displays `SPES_LOG_*` messages via an installed log sink and hot-reload results.
- **File menu:** Save and Load the scene (default path from `--scene=`).

The gameplay module's `onUpdate(dt)` runs once per frame; `pollReload()` is called each frame (see `docs/hot-reload.md`).

## Not included

Shader hot reload, undo/redo, asset browser and drag-and-drop, material and light property editing beyond `Transform`, scale gizmo, multi-selection, prefabs, play-in-editor mode and a separate game binary.
