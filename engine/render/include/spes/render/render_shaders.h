#pragma once

#include <fstream>
#include <string>
#include <vector>

#include "spes/core/result.h"
#include "spes/core/types.h"
#include "spes/rhi/device.h"
#include "spes/rhi/shader_metadata.h"

namespace spes::render {

// Loads a compiled shader module produced by spes_compile_slang() from engine/render/shaders/:
// SPIR-V (.spv) on Linux/Windows, a Metal library (.metallib) on macOS. The directory is provided
// by the SPES_RENDER_SHADER_DIR compile definition; when shaders were not compiled (no slangc),
// readRenderShaderCode() returns ErrorCode::Unsupported so dependent targets can skip cleanly.
inline Result<std::vector<u8>> readRenderShaderCode(const char* stem) {
#ifndef SPES_RENDER_SHADER_DIR
    (void)stem;
    return makeError(ErrorCode::Unsupported, "render shaders were not compiled (no slangc)");
#else
    const std::string base = std::string(SPES_RENDER_SHADER_DIR) + "/" + stem;
    std::vector<u8> code;
    if (!rhi::readShaderModule(base, code)) {
        return makeError(ErrorCode::IoError, "cannot read compiled render shader");
    }
    return code;
#endif
}

inline Result<rhi::ShaderHandle> loadRenderShader(rhi::Device& device, const char* stem,
                                                  const char* debugName) {
    Result<std::vector<u8>> code = readRenderShaderCode(stem);
    if (!code) {
        return code.error();
    }
#ifdef SPES_RENDER_SHADER_DIR
    const std::string base = std::string(SPES_RENDER_SHADER_DIR) + "/" + stem;
    const u32 threadGroupSize = rhi::readComputeThreadGroupSize(base);
#else
    const u32 threadGroupSize = 0;
#endif
    return device.createShader({.code = reinterpret_cast<const u32*>(code.value().data()),
                                .codeSizeBytes = code.value().size(),
                                .computeThreadGroupSize = threadGroupSize,
                                .debugName = debugName});
}

}  // namespace spes::render
