# C++ gameplay hot reload (`engine/runtime`)

Gameplay lives in a shared library (`spes_gameplay`) separate from the engine. The host owns the `scene::World` and all component storage; the module only receives an opaque `void*` world handle and a table of C host functions. Reloading therefore replaces behavior without destroying world state.

## C ABI

`engine/runtime/include/spes/runtime/gameplay_api.h` is C-compatible: no C++ types, name mangling, exceptions or RTTI cross the boundary. The module exports exactly one symbol:

```c
SPES_GAMEPLAY_EXPORT const SpesGameplayApi* spes_gameplay_api(void);
```

`SpesGameplayApi` carries `abiVersion` (currently `SPES_GAMEPLAY_ABI_VERSION = 1`) and function pointers `registerComponents`, `onLoad`, `onUpdate(dt)`, `onUnload`. `SpesHostApi`, passed to every callback along with the opaque `world` context, provides `registerComponent`, `entityCount`, `entityIndex`, `getTransform`/`setTransform`, and `addComponent`/`getComponent`/`setComponent`. All host calls return `1` on success and `0` on failure. Dynamic components are described by `SpesComponentDesc` (name, version, byte size and typed field offsets), so gameplay data serializes into the scene file like built-in components.

## Reload sequence

`GameplayModule::load(path, hostApi, context)` loads the library through `DynamicLibrary` (`LoadLibraryW`/`GetProcAddress` on Windows, `dlopen(path, RTLD_NOW | RTLD_LOCAL)`/`dlsym` on Linux — `RTLD_NOW` fails fast on unresolved symbols and `RTLD_LOCAL` keeps module symbols private). If `spes_gameplay_api()` is missing or `abiVersion` differs, loading fails with an error and the host keeps running.

`pollReload(dt)` checks the source library's modification time every **0.5 s** (no file watcher). On a change:

1. Copy the library to a unique temporary file (Windows locks loaded DLLs, so the original must stay writable for the build to overwrite it).
2. Load the copy and check its ABI version and entry point.
3. Call `onUnload` on the old module, `onLoad` on the new one, then unload the old handle and remove its temp copy.
4. If the new module fails to load or `onLoad` fails, keep the old module running and report the error through the log sink (shown in the editor's Log panel).

## State rules

Gameplay must not keep pointers or function pointers into its own module's memory across callbacks or reloads. Persistent state belongs in components (host-owned storage) or in a host-owned component blob accessed by name. The sample module `samples/editor/gameplay/spinner.cpp` registers a `Spinner` component holding its rotation speed; changing the speed constant and rebuilding updates the running editor while the spinner state survives.

## Deferred

Shader hot reload is **not** part of v0.11.0. It is moved to Milestone 2/3; `engine/shader` already provides compilation, caching and minimal reflection building blocks.
