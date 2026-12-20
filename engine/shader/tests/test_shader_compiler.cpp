#include <doctest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "spes/shader/shader_compiler.h"

namespace {

namespace fs = std::filesystem;

fs::path makeTempDir(const std::string& name) {
    const auto base = fs::temp_directory_path() / "spes_shader_tests";
    std::error_code ec;
    fs::create_directories(base, ec);
    const auto dir = base / name;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void writeTextFile(const fs::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary);
    REQUIRE(out.good());
    out << content;
    REQUIRE(out.good());
}

void writeBinaryFile(const fs::path& path, const void* data, size_t size) {
    std::ofstream out(path, std::ios::binary);
    REQUIRE(out.good());
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    REQUIRE(out.good());
}

TEST_CASE("readSpirvFile reads a valid SPIR-V binary") {
    const fs::path dir = makeTempDir("read_spirv");
    const fs::path file = dir / "test.spv";
    const std::uint32_t words[] = {0x07230203u, 0x00010000u, 0x00000000u, 0x00000001u};
    writeBinaryFile(file, words, sizeof(words));

    auto result = spes::shader::readSpirvFile(file);
    REQUIRE(result.hasValue());
    CHECK(result.value().size() == 4);
    CHECK(result.value()[0] == 0x07230203u);
}

TEST_CASE("readSpirvFile rejects invalid files") {
    const fs::path dir = makeTempDir("read_spirv_invalid");

    SUBCASE("missing file") {
        auto result = spes::shader::readSpirvFile(dir / "missing.spv");
        CHECK_FALSE(result.hasValue());
    }

    SUBCASE("bad magic") {
        const fs::path file = dir / "bad.spv";
        const std::uint32_t words[] = {0x00000000u, 0x00000001u};
        writeBinaryFile(file, words, sizeof(words));
        auto result = spes::shader::readSpirvFile(file);
        CHECK_FALSE(result.hasValue());
    }

    SUBCASE("size not multiple of 4") {
        const fs::path file = dir / "odd.spv";
        const unsigned char bytes[] = {0x03, 0x02, 0x23, 0x07, 0x00};
        writeBinaryFile(file, bytes, sizeof(bytes));
        auto result = spes::shader::readSpirvFile(file);
        CHECK_FALSE(result.hasValue());
    }
}

TEST_CASE("compileSlangToSpirv reports missing source") {
    spes::shader::ShaderCompileRequest req;
    req.sourcePath = makeTempDir("missing_source") / "nope.slang";
    req.entryPoint = "main";
    req.stage = spes::shader::ShaderStage::Vertex;
    // Force a bogus slangc so we don't accidentally pick a real one; missing source is checked first.
    req.slangcPath = "definitely-not-slangc";

    auto result = spes::shader::compileSlangToSpirv(req);
    REQUIRE_FALSE(result.hasValue());
    CHECK(result.error().code == spes::ErrorCode::NotFound);
}

TEST_CASE("compileSlangToSpirv reports missing slangc") {
    const fs::path dir = makeTempDir("missing_slangc");
    const fs::path src = dir / "test.slang";
    writeTextFile(src, "[shader(\"vertex\")] float4 main() : SV_Position { return float4(0,0,0,1); }\n");

    spes::shader::ShaderCompileRequest req;
    req.sourcePath = src;
    req.entryPoint = "main";
    req.stage = spes::shader::ShaderStage::Vertex;
    req.slangcPath = dir / "no-such-slangc";

    auto result = spes::shader::compileSlangToSpirv(req);
    REQUIRE_FALSE(result.hasValue());
    // explicit missing path -> NotFound
    CHECK(result.error().code == spes::ErrorCode::NotFound);
}

TEST_CASE("shaderCacheKey changes with source and options") {
    const fs::path dir = makeTempDir("cache_key");
    const fs::path src = dir / "a.slang";
    writeTextFile(src, "// a\n");

    spes::shader::ShaderCompileRequest req;
    req.sourcePath = src;
    req.entryPoint = "main";
    req.stage = spes::shader::ShaderStage::Vertex;

    auto k1 = spes::shader::shaderCacheKey(req);
    REQUIRE(k1.hasValue());

    auto k1b = spes::shader::shaderCacheKey(req);
    REQUIRE(k1b.hasValue());
    CHECK(k1.value() == k1b.value());

    req.entryPoint = "other";
    auto k2 = spes::shader::shaderCacheKey(req);
    REQUIRE(k2.hasValue());
    CHECK(k2.value() != k1.value());

    req.entryPoint = "main";
    writeTextFile(src, "// b\n");
    auto k3 = spes::shader::shaderCacheKey(req);
    REQUIRE(k3.hasValue());
    CHECK(k3.value() != k1.value());
}

std::optional<std::string> getEnv(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    size_t len = 0;
    if (_dupenv_s(&value, &len, name) != 0 || value == nullptr) {
        return std::nullopt;
    }
    std::string out(value);
    std::free(value);
    if (out.empty())
        return std::nullopt;
    return out;
#else
    if (const char* v = std::getenv(name)) {
        if (*v != '\0')
            return std::string(v);
    }
    return std::nullopt;
#endif
}

std::optional<std::string> findSlangcForTest() {
    if (auto env = getEnv("SPES_SLANGC")) {
        return env;
    }
#if defined(SPES_TEST_SLANGC)
    return std::string(SPES_TEST_SLANGC);
#else
    return std::nullopt;
#endif
}

TEST_CASE("compileSlangToSpirv compiles a real shader when slangc is available") {
    const auto slangc = findSlangcForTest();
    if (!slangc.has_value()) {
        MESSAGE("Skipping: SPES_SLANGC not set and no test slangc configured");
        return;
    }

    const fs::path dir = makeTempDir("compile_real");
    const fs::path src = dir / "triangle.slang";

    // Simple vertex shader. Uses Slang syntax.
    writeTextFile(src,
                  "struct VSOutput { float4 position : SV_Position; float3 color : COLOR; };\n"
                  "[shader(\"vertex\")]\n"
                  "VSOutput vertexMain(uint vertexId : SV_VertexID) {\n"
                  "    float2 positions[3] = { float2(0.0, -0.5), float2(0.5, 0.5), float2(-0.5, 0.5) };\n"
                  "    float3 colors[3] = { float3(1,0,0), float3(0,1,0), float3(0,0,1) };\n"
                  "    VSOutput o;\n"
                  "    o.position = float4(positions[vertexId], 0.0, 1.0);\n"
                  "    o.color = colors[vertexId];\n"
                  "    return o;\n"
                  "}\n");

    spes::shader::ShaderCompileRequest req;
    req.sourcePath = src;
    req.entryPoint = "vertexMain";
    req.stage = spes::shader::ShaderStage::Vertex;
    req.slangcPath = *slangc;

    auto result = spes::shader::compileSlangToSpirv(req);
    if (!result.hasValue()) {
        MESSAGE("slangc compile failed");
    }
    REQUIRE(result.hasValue());
    CHECK(result.value().spirv.size() > 0);
    CHECK(result.value().spirv[0] == 0x07230203u);
    CHECK(result.value().reflection.entryPoint == "vertexMain");
    CHECK(result.value().reflection.stage == "vertex");
}

TEST_CASE("ShaderHotReloader recompiles when source changes") {
    const auto slangc = findSlangcForTest();
    if (!slangc.has_value()) {
        MESSAGE("Skipping: SPES_SLANGC not set and no test slangc configured");
        return;
    }

    const fs::path dir = makeTempDir("hot_reload");
    const fs::path src = dir / "simple.slang";
    writeTextFile(src, "[shader(\"vertex\")]\n"
                       "float4 main(uint vid : SV_VertexID) : SV_Position { return float4(0,0,0,1); }\n");

    spes::shader::ShaderCompileRequest req;
    req.sourcePath = src;
    req.entryPoint = "main";
    req.stage = spes::shader::ShaderStage::Vertex;
    req.slangcPath = *slangc;

    spes::shader::ShaderHotReloader reloader(req);

    auto first = reloader.reloadIfChanged();
    REQUIRE(first.has_value());
    if (first.has_value()) {
        CHECK(first->hasValue());
    }
    CHECK(reloader.hasEverCompiled());

    auto second = reloader.reloadIfChanged();
    CHECK_FALSE(second.has_value());  // up to date

    // Ensure mtime changes (filesystem timestamp granularity can be coarse).
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    writeTextFile(src, "[shader(\"vertex\")]\n"
                       "float4 main(uint vid : SV_VertexID) : SV_Position { return float4(1,0,0,1); }\n");

    auto third = reloader.reloadIfChanged();
    REQUIRE(third.has_value());
    if (third.has_value()) {
        CHECK(third->hasValue());
    }
}

TEST_CASE("compileSlangToSpirvCached reuses cached SPIR-V") {
    const auto slangc = findSlangcForTest();
    if (!slangc.has_value()) {
        MESSAGE("Skipping: SPES_SLANGC not set and no test slangc configured");
        return;
    }

    const fs::path dir = makeTempDir("cache_compile");
    const fs::path src = dir / "simple.slang";
    const fs::path cache = dir / "cache";
    writeTextFile(src, "[shader(\"vertex\")]\n"
                       "float4 main(uint vid : SV_VertexID) : SV_Position { return float4(0,0,0,1); }\n");

    spes::shader::ShaderCompileRequest req;
    req.sourcePath = src;
    req.entryPoint = "main";
    req.stage = spes::shader::ShaderStage::Vertex;
    req.slangcPath = *slangc;

    auto miss = spes::shader::compileSlangToSpirvCached(req, cache);
    REQUIRE(miss.hasValue());
    CHECK(miss.value().spirv.size() > 0);
    CHECK(miss.value().spirv[0] == 0x07230203u);

    // Break slangc path: a cache hit must still succeed without invoking slangc.
    req.slangcPath = dir / "slangc-missing";
    auto hit = spes::shader::compileSlangToSpirvCached(req, cache);
    REQUIRE(hit.hasValue());
    CHECK(hit.value().spirv == miss.value().spirv);
    CHECK(hit.value().reflection.entryPoint == "main");
}

}  // namespace
