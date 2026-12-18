# Core conventions

How the `core` module expects the rest of the engine to handle memory, containers, errors, strings, and hashing. These rules apply to all engine code.

## Memory

- **Every engine allocation goes through an `spes::Allocator`.** Do not call `new`, `delete`, `malloc`, or `free` directly in engine code. This keeps memory trackable and budgetable from day one.
- Allocators return `nullptr` on exhaustion; they never throw. Callers decide how to react.
- `deallocate()` must receive the same size and alignment that `allocate()` was given.
- Available allocators:

| Allocator | Use it for | Thread-safe |
|---|---|---|
| `defaultAllocator()` | General purpose; the system heap with tracking | Yes |
| `SystemAllocator` | The raw heap, without tracking | Yes |
| `TrackingAllocator` | Wrapping another allocator to measure it (per subsystem budgets, tests) | If the parent is |
| `LinearAllocator` | Per-frame or per-task scratch memory; reclaimed with `reset()` / `resetTo(marker)` | No |

- Use `create<T>(allocator, args...)` and `destroy(allocator, ptr)` for single objects. Destroy with the object's exact type, not a base-class pointer.
- Objects allocated from a `LinearAllocator` must be trivially destructible, or be destroyed by hand before the reset. Individual `deallocate()` calls do nothing.
- `defaultAllocatorStats()` reports current bytes, peak bytes, and allocation counts. A leak check at shutdown is a good future addition.

## Containers

**Policy: prefer standard containers backed by engine allocators; write custom containers only when profiling shows a need.**

- Use the `std::pmr` containers (`std::pmr::vector`, `std::pmr::unordered_map`, ...) together with `spes::AllocatorResource`, which adapts any `Allocator` to the pmr interface:

```cpp
spes::AllocatorResource resource(spes::defaultAllocator());
std::pmr::vector<int> values(&resource);
```

- The resource must outlive every container that uses it.
- If the underlying allocator runs out of memory, `AllocatorResource` logs an error and aborts (the standard requires pmr resources to throw, and the engine does not use exceptions).
- Containers may be custom-built later where they clearly pay off, for example a small-buffer vector or a flat (open-addressing) hash map in hot paths. Such a type needs a benchmark that justifies it.
- Do not store raw `new`-allocated arrays in engine types; use a container or an `Allocator`.

## Errors

- The engine does **not use exceptions or RTTI** (enforced by compiler flags on engine targets, with tests as the exception).
- Recoverable failures are returned as `Result<T>` (or `Result<void>`). An `Error` is an `ErrorCode` plus a message that must be a string with static storage duration, so errors never allocate.
- Programming errors (violated preconditions) use `SPES_ASSERT`. Assertions are on in Debug builds and compiled out otherwise (the condition is then not evaluated, so it must have no side effects).
- Running out of memory is reported by returning `nullptr` from an allocator, or an `ErrorCode::OutOfMemory` result at API boundaries.

## Strings and text

- Text is UTF-8. Functions take `std::string_view` and do not allocate.
- The "Ascii" helpers (`toLowerAscii`, `equalsIgnoreCaseAscii`, ...) affect only the ASCII range. Full Unicode case folding is out of scope.
- `StringSplitter` iterates pieces without allocating. `tryParseInt` parses complete base-10 integers. `formatInto` is a bounds-checked `snprintf`. `isValidUtf8` validates untrusted text (file paths from asset files, for example).

## Hashing

- `hashFnv1a64` / `hashFnv1a32` are compile-time-capable and good for identifiers. `StringId` (and the `_sid` literal) wraps a 64-bit FNV-1a hash of a name for cheap comparisons.
- `hashCombine` mixes hashes, and `mix64` spreads the bits of integers and pointers before they are used in hash tables.
- **FNV-1a is not a content hash.** Cache keys and asset identity in the asset database will use a strong hash chosen when that module is built.

## Logging

- Use `SPES_LOG_*` macros with a short category name. Messages are printf-style and truncated at 1024 characters.
- A single sink receives all messages; sinks are called under a lock and must not log.
