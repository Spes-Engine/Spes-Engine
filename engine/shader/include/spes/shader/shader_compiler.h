#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "spes/core/result.h"
#include "spes/core/types.h"

namespace spes::shader {

enum class ShaderStage : u8 {
    Vertex,
    Fragment,
    Compute,
};

const char* shaderStageName(ShaderStage stage);

struct ShaderCompileRequest {
    // Path to a .slang source file (UTF-8 path).
    std::filesystem::path sourcePath;
    // Entry point name inside the Slang module (e.g. "vertexMain").
    std::string entryPoint;
    ShaderStage stage = ShaderStage::Vertex;

    // Optional explicit slangc executable path. When empty, the compiler uses
    // SPES_SLANGC if set, otherwise looks for "slangc" on PATH.
    std::filesystem::path slangcPath;

    // Extra include search directories (-I).
    std::vector<std::filesystem::path> includeDirs;

    // Preprocessor defines (NAME or NAME=VALUE).
    std::vector<std::string> defines;

    // Target profile, e.g. "spirv_1_5". Default chosen per stage when empty.
    std::string profile;
};

struct ShaderBinding {
    std::string name;
    u32 binding = 0;
    u32 set = 0;
    std::string kind;  // e.g. "uniformBuffer", "combinedTextureSampler", "storageBuffer"
};

struct ShaderReflection {
    std::string entryPoint;
    std::string stage;
    std::vector<ShaderBinding> bindings;
    // Raw reflection JSON emitted by slangc (empty when reflection wasn't requested/emitted).
    std::string rawJson;
};

struct ShaderCompileResult {
    std::vector<u32> spirv;
    ShaderReflection reflection;
    std::string diagnostics;  // compiler stdout/stderr
};

// Compute a stable cache key for a compile request. The key changes when the source contents or
// compile options change. (Include-file dependency tracking is not yet included.)
Result<u64> shaderCacheKey(const ShaderCompileRequest& request);

// Load/compile with an on-disk cache. Cache files: <cacheDir>/<key>.spv and <key>.json (reflection).
// On cache hit, SPIR-V and reflection are loaded from disk and slangc is not invoked.
// On miss, compiles via slangc and writes the cache (best-effort).
Result<ShaderCompileResult> compileSlangToSpirvCached(const ShaderCompileRequest& request,
                                                      const std::filesystem::path& cacheDir);

// Compile a Slang shader to SPIR-V and extract reflection metadata.
// Requires `slangc` to be available (see ShaderCompileRequest::slangcPath / SPES_SLANGC).
// Returns ErrorCode::NotFound when slangc or the source file is missing, and
// ErrorCode::InvalidArgument on compile failure (diagnostics contain compiler output).
Result<ShaderCompileResult> compileSlangToSpirv(const ShaderCompileRequest& request);

// Convenience: read a SPIR-V file produced previously (binary .spv words).
Result<std::vector<u32>> readSpirvFile(const std::filesystem::path& path);

// Small helper for hot reload: recompiles when the source file's timestamp changes.
class ShaderHotReloader {
public:
    explicit ShaderHotReloader(ShaderCompileRequest request);

    // Compile on first call; afterwards recompiles only when the source timestamp changed.
    // Returns std::nullopt when up-to-date (no rebuild needed), otherwise the compile result.
    std::optional<Result<ShaderCompileResult>> reloadIfChanged();

    const ShaderCompileRequest& request() const { return m_request; }
    bool hasEverCompiled() const { return m_hasCompiled; }

private:
    ShaderCompileRequest m_request;
    std::filesystem::file_time_type m_lastWrite{};
    bool m_hasCompiled = false;
};

}  // namespace spes::shader
