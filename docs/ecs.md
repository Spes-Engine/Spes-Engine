# Entity-component system (`engine/scene`)

The world is data-oriented: entities are generational handles, components are plain data structs, and systems are plain functions iterating over views. There is no inheritance, no virtual components, and no virtual `update()` on entities.

## Entities

`scene::Entity` is `{u32 index, u32 generation}`; `generation == 0` means invalid. `EntityRegistry::create()` reuses free indices with an incremented generation, so old handles to destroyed entities never become valid again. `destroy()`, `isAlive()`, `fromIndex()` and `aliveEntities()` manage the lifetime. `restore(index, generation)` is used only by scene loading.

## Storages and views

Each component type `T` has a sparse-set storage (`ComponentStorage<T>`) allocated from an engine `Allocator`/`std::pmr` resource: a dense array of components paired with a dense array of their `Entity` handles, plus a sparse index map. Add, remove, `get`, `has` and iteration over dense data are O(1) / linear with no holes. `World::forEach<Components...>(fn)` yields entities that own all listed components together with mutable references to each component.

Built-in components (`engine/scene/include/spes/scene/components.h`):

| Component | Fields |
|---|---|
| `Name` | fixed-size `char value[64]` |
| `Transform` | `Vec3 position`, `Quat rotation`, `Vec3 scale` |
| `MeshRenderer` | `u32 meshId`, `u32 materialId` |
| `DirectionalLight` | `Vec3 direction`, `Vec3 color`, `f32 intensity` |

## Component registry

Each component type has a stable string name, a `u32` version, a serializer and a deserializer (`ComponentTraits<T>` for built-ins; `DynamicComponentDesc` with typed fields for gameplay-registered components). Register types with `World::registerComponent<T>()` or `World::registerDynamicComponent(desc)` before loading a scene; registration order defines component order in the scene file. Gameplay modules register their components through the same registry via the C host API (`docs/hot-reload.md`), so their data is saved and loaded like built-ins.

## Scene file format

Line-based UTF-8 text, LF or CRLF, written by `saveScene(world, path)` and read by `loadScene(world, path)`:

```
spes_scene 1
component 0 Name 1
component 1 Transform 1
...
entity 0 1
  Name Ground
  Transform 0 0 0 0 0 0 1 1 1 1
...
```

- Header `spes_scene <formatVersion>` (format version 1).
- `component <id> <name> <version>` declarations in registration order, one per registered component.
- `entity <index> <generation>` lines in ascending index order (gaps for destroyed entities are omitted).
- Indented `<ComponentName> <serialized fields...>` lines in fixed component order.

Saving twice produces identical bytes. `loadScene` returns `Result` errors for a missing/unsupported header, malformed lines, out-of-order entities, duplicate components, unknown component names, component version mismatches, and undeclared registered components. An unknown component is an error, never silently dropped.
