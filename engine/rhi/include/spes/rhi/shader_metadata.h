#pragma once

// Helpers for loading compiled shader modules produced by spes_compile_slang() and their Metal
// workgroup-size sidecar. SPIR-V modules embed [numthreads] locally; Metal .metallib modules do not,
// so the compiler writes the X dimension into <stem>.workgroup on Apple.
#include <fstream>
#include <string>
#include <vector>

#include "spes/core/types.h"

namespace spes::rhi {

inline bool readShaderModule(const std::string& pathWithoutExtension, std::vector<u8>& code) {
    std::ifstream file(pathWithoutExtension + SPES_SHADER_EXT, std::ios::binary | std::ios::ate);
    if (!file.good()) {
        return false;
    }
    const std::streamsize size = file.tellg();
    if (size <= 0) {
        return false;
    }
    code.resize(static_cast<usize>(size));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), size);
    return file.good();
}

inline u32 readComputeThreadGroupSize(const std::string& pathWithoutExtension) {
#ifdef SPES_METAL_SHADERS
    std::ifstream file(pathWithoutExtension + ".workgroup");
    if (!file.good()) {
        return 0;
    }
    u32 size = 0;
    file >> size;
    return file.good() ? size : 0;
#else
    (void)pathWithoutExtension;
    return 0;
#endif
}

}  // namespace spes::rhi
