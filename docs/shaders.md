# Shaders (Slang)

Phase B step 2 foundation: compile Slang shaders to SPIR-V and capture reflection metadata.

## Module

- `engine/shader` (`spes::shader`) - depends on `core` only.
- Public API: `spes/shader/shader_compiler.h`.

## Compile

`compileSlangToSpirv(ShaderCompileRequest)` invokes `slangc` as a subprocess:

- source: `.slang` file (`sourcePath`) + `entryPoint` + `stage` (`vertex`/`fragment`/`compute`)
- output: SPIR-V words (`std::vector<u32>`) and reflection (`entryPoint`, `stage`, `bindings`, raw JSON)
- `slangc` resolution: `request.slangcPath`, else `SPES_SLANGC` env var, else `slangc`/`slangc.exe` on `PATH`
  (the CMake build resolves its own compiler separately, see below)
- profile defaults to `spirv_1_5` when not set

Errors are reported as `spes::Result` (no exceptions): missing source/slangc -> `NotFound`; compile failure/unreadable SPIR-V -> `InvalidArgument`/`IoError`. Compiler diagnostics are logged and returned in `ShaderCompileResult::diagnostics`.

## Cache

`compileSlangToSpirvCached(request, cacheDir)` stores compiled output on disk:

- key: FNV-1a hash of source contents + entry point + stage + profile + defines/includes (`shaderCacheKey`)
- files: `<cacheDir>/<key>.spv` and `<cacheDir>/<key>.json` (reflection)
- cache hit loads SPIR-V/reflection from disk and does not invoke `slangc`
- cache writes are best-effort

Note: include-file dependency tracking is not included in the key yet (a change only in an included file requires a manual cache invalidation for now).

## Hot reload

`ShaderHotReloader` recompiles when the source file's `last_write_time` changes. It is a small building block; wiring it to a file watcher/shader cache is follow-up work.

## Tests

`spes_shader_tests` validates SPIR-V reading, cache key behavior, and error paths. Real Slang compile/cache/hot-reload cases run when `slangc` is available: CMake passes the compiler it resolved as `SPES_TEST_SLANGC`, or set the `SPES_SLANGC` env var. CI requires Slang (`-DSPES_REQUIRE_SLANG=ON`), so these cases cannot be skipped silently there.

Example (local):

```powershell
$env:SPES_SLANGC='C:\path\to\slangc.exe'
ctest --preset windows-msvc-debug -R spes_shader --output-on-failure
```

## Notes / follow-ups

- **Getting Slang:** `cmake/SpesSlang.cmake` finds `slangc` in this order: `-DSPES_SLANGC=...`, the `SPES_SLANGC` environment variable, the pinned release it downloads and SHA-256-verifies (Linux x86-64, Windows x86-64 and macOS x86-64/arm64; `-DSPES_FETCH_SLANG=OFF` disables it), then `PATH`. `spes_compile_slang()` compiles shaders to SPIR-V at build time.
- **Metal target (macOS):** the same `.slang` sources compile with `slangc -target metal -D SPES_METAL`, then `xcrun metal -sdk macosx -std=metal3.0` and `xcrun metallib`, producing `<stem>.metallib`. Shim files are loaded by extension through `SPES_SHADER_EXT` (`.spv` or `.metallib`) using `spes/rhi/shader_metadata.h`. Since `.metallib` does not embed `[numthreads]`, CMake also writes `<stem>.workgroup` with the compute workgroup X size into `rhi::ShaderDesc::computeThreadGroupSize`.
- **Per-API shader branch:** `SPES_METAL` is the only `#ifdef` in shared shaders. It exists for Vulkan's `gl_InstanceIndex`/`gl_DeviceIndex`-style builtins and other constructs Slang translates differently for MSL; see `engine/render/shaders/spes_bindless.slang` for the shared argument-buffer / descriptor-set declaration.
- The command-line front end is `spes_shaderc` (`tools/shaderc`); its smoke test is `spes_shaderc` in CTest.
- Reflection extraction is intentionally minimal (names/binding/set/kind + raw JSON kept). Replace/extend with full JSON parsing when materials/pipeline layout need it.
- Next renderer-facing step: feed compiled SPIR-V into the RHI pipeline creation and wire the cache/hot-reload into the shader/asset pipeline.
