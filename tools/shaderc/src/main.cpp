#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "spes/shader/shader_compiler.h"

namespace {

struct Options {
    std::filesystem::path source;
    std::string entryPoint;
    spes::shader::ShaderStage stage = spes::shader::ShaderStage::Vertex;
    std::filesystem::path output;
    std::filesystem::path reflectionOutput;
    std::filesystem::path cacheDir;
    std::filesystem::path slangc;
    std::string profile;
    std::vector<std::string> defines;
    std::vector<std::filesystem::path> includeDirs;
};

void printUsage() {
    std::cerr << "Usage: spes_shaderc --source <file.slang> --entry <name> --stage <vertex|fragment|compute> "
                 "-o <out.spv> [options]\n"
              << "Options:\n"
              << "  --reflection <out.json>   Write reflection JSON\n"
              << "  --cache-dir <dir>         Use on-disk compile cache\n"
              << "  --slangc <path>           Path to slangc (or set SPES_SLANGC)\n"
              << "  --profile <profile>       Slang profile (default: spirv_1_5)\n"
              << "  -I <dir>                  Include directory (repeatable)\n"
              << "  -D <NAME[=VALUE]>         Preprocessor define (repeatable)\n";
}

std::optional<spes::shader::ShaderStage> parseStage(std::string_view s) {
    if (s == "vertex" || s == "vert")
        return spes::shader::ShaderStage::Vertex;
    if (s == "fragment" || s == "frag" || s == "pixel")
        return spes::shader::ShaderStage::Fragment;
    if (s == "compute" || s == "comp")
        return spes::shader::ShaderStage::Compute;
    return std::nullopt;
}

bool writeBinaryFile(const std::filesystem::path& path, const void* data, size_t size) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    if (size > 0) {
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    }
    return static_cast<bool>(out);
}

bool writeTextFile(const std::filesystem::path& path, std::string_view text) {
    return writeBinaryFile(path, text.data(), text.size());
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    bool stageSet = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto needValue = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for " << name << "\n";
                return nullptr;
            }
            ++i;
            return argv[i];
        };

        if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        } else if (arg == "--source") {
            const char* v = needValue("--source");
            if (!v)
                return 2;
            opt.source = v;
        } else if (arg == "--entry") {
            const char* v = needValue("--entry");
            if (!v)
                return 2;
            opt.entryPoint = v;
        } else if (arg == "--stage") {
            const char* v = needValue("--stage");
            if (!v)
                return 2;
            auto stage = parseStage(v);
            if (!stage) {
                std::cerr << "Unknown stage: " << v << "\n";
                return 2;
            }
            opt.stage = *stage;
            stageSet = true;
        } else if (arg == "-o" || arg == "--output") {
            const char* v = needValue(arg.c_str());
            if (!v)
                return 2;
            opt.output = v;
        } else if (arg == "--reflection") {
            const char* v = needValue("--reflection");
            if (!v)
                return 2;
            opt.reflectionOutput = v;
        } else if (arg == "--cache-dir") {
            const char* v = needValue("--cache-dir");
            if (!v)
                return 2;
            opt.cacheDir = v;
        } else if (arg == "--slangc") {
            const char* v = needValue("--slangc");
            if (!v)
                return 2;
            opt.slangc = v;
        } else if (arg == "--profile") {
            const char* v = needValue("--profile");
            if (!v)
                return 2;
            opt.profile = v;
        } else if (arg == "-I") {
            const char* v = needValue("-I");
            if (!v)
                return 2;
            opt.includeDirs.emplace_back(v);
        } else if (arg == "-D") {
            const char* v = needValue("-D");
            if (!v)
                return 2;
            opt.defines.emplace_back(v);
        } else {
            std::cerr << "Unknown argument: " << arg << "\n";
            printUsage();
            return 2;
        }
    }

    if (opt.source.empty() || opt.entryPoint.empty() || !stageSet || opt.output.empty()) {
        std::cerr << "Missing required arguments.\n";
        printUsage();
        return 2;
    }

    spes::shader::ShaderCompileRequest req;
    req.sourcePath = opt.source;
    req.entryPoint = opt.entryPoint;
    req.stage = opt.stage;
    req.slangcPath = opt.slangc;
    req.profile = opt.profile;
    req.defines = opt.defines;
    req.includeDirs = opt.includeDirs;

    auto result = opt.cacheDir.empty() ? spes::shader::compileSlangToSpirv(req)
                                       : spes::shader::compileSlangToSpirvCached(req, opt.cacheDir);
    if (!result.hasValue()) {
        std::cerr << "Shader compile failed: " << result.error().message << "\n";
        return 1;
    }

    const auto& compiled = result.value();
    if (!writeBinaryFile(opt.output, compiled.spirv.data(), compiled.spirv.size() * sizeof(spes::u32))) {
        std::cerr << "Failed to write SPIR-V: " << opt.output.string() << "\n";
        return 1;
    }

    if (!opt.reflectionOutput.empty()) {
        if (!writeTextFile(opt.reflectionOutput, compiled.reflection.rawJson)) {
            std::cerr << "Failed to write reflection: " << opt.reflectionOutput.string() << "\n";
            return 1;
        }
    }

    std::cout << "Wrote " << opt.output.string() << " (" << compiled.spirv.size() << " words";
    if (!compiled.reflection.bindings.empty()) {
        std::cout << ", " << compiled.reflection.bindings.size() << " bindings";
    }
    std::cout << ")\n";
    return 0;
}
