#pragma once

#include <fstream>
#include <string>
#include <vector>

#include "spes/core/result.h"
#include "spes/core/types.h"
#include "spes/rhi/device.h"

namespace spes::render {

// Loads a SPIR-V module compiled by spes_compile_slang() into engine/render/shaders/. The directory is
// provided by the SPES_RENDER_SHADER_DIR compile definition; when shaders were not compiled (no slangc),
// readRenderSpirv() returns ErrorCode::Unsupported so dependent targets can skip cleanly.
inline Result<std::vector<u32>> readRenderSpirv(const char* stem) {
#ifndef SPES_RENDER_SHADER_DIR
    (void)stem;
    return makeError(ErrorCode::Unsupported, "render shaders were not compiled (no slangc)");
#else
    const std::string path = std::string(SPES_RENDER_SHADER_DIR) + "/" + stem + ".spv";
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.good()) {
        return makeError(ErrorCode::IoError, "cannot open compiled render shader");
    }
    const std::streamsize size = file.tellg();
    if (size <= 0 || size % static_cast<std::streamsize>(sizeof(u32)) != 0) {
        return makeError(ErrorCode::InvalidData, "compiled render shader has an invalid size");
    }
    std::vector<u32> code(static_cast<usize>(size) / sizeof(u32));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), size);
    if (!file.good()) {
        return makeError(ErrorCode::IoError, "cannot read compiled render shader");
    }
    return code;
#endif
}

inline Result<rhi::ShaderHandle> loadRenderShader(rhi::Device& device, const char* stem,
                                                  const char* debugName) {
    Result<std::vector<u32>> code = readRenderSpirv(stem);
    if (!code) {
        return code.error();
    }
    return device.createShader({.code = code.value().data(),
                                .codeSizeBytes = code.value().size() * sizeof(u32),
                                .debugName = debugName});
}

}  // namespace spes::render
