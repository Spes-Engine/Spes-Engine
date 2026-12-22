#include "spes/shader/shader_compiler.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

#include "spes/core/hash.h"
#include "spes/core/log.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace spes::shader {
namespace {

namespace fs = std::filesystem;

constexpr const char* kLogCategory = "shader";

std::string pathToUtf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

fs::path utf8ToPath(std::string_view s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

bool fileExists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec) && !ec;
}

Result<std::vector<u8>> readBinaryFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) {
        return makeError(ErrorCode::NotFound, "file not found");
    }
    const std::streamoff size = in.tellg();
    if (size < 0) {
        return makeError(ErrorCode::IoError, "failed to read file size");
    }
    std::vector<u8> data(static_cast<size_t>(size));
    in.seekg(0, std::ios::beg);
    if (!data.empty()) {
        in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!in) {
            return makeError(ErrorCode::IoError, "failed to read file");
        }
    }
    return data;
}

struct ProcessResult {
    int exitCode = -1;
    std::string output;
    bool started = false;
    std::string startError;
};

#if defined(_WIN32)

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty())
        return {};
    const int len =
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0)
        return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty())
        return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0)
        return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string quoteArg(const std::string& arg) {
    // Simple quoting for CreateProcess command line.
    if (arg.empty()) {
        return "\"\"";
    }
    const bool needsQuote = arg.find_first_of(" \t\"") != std::string::npos;
    if (!needsQuote) {
        return arg;
    }
    std::string out = "\"";
    size_t backslashes = 0;
    for (char c : arg) {
        if (c == '\\') {
            ++backslashes;
        } else if (c == '"') {
            out.append(backslashes * 2 + 1, '\\');
            out.push_back('"');
            backslashes = 0;
        } else {
            if (backslashes > 0) {
                out.append(backslashes, '\\');
                backslashes = 0;
            }
            out.push_back(c);
        }
    }
    if (backslashes > 0) {
        out.append(backslashes * 2, '\\');
    }
    out.push_back('"');
    return out;
}

ProcessResult runProcess(const std::vector<std::string>& args) {
    ProcessResult result;
    if (args.empty()) {
        result.startError = "no command";
        return result;
    }

    std::string cmdLine;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i != 0)
            cmdLine.push_back(' ');
        cmdLine += quoteArg(args[i]);
    }
    std::wstring cmdWide = utf8ToWide(cmdLine);
    if (cmdWide.empty()) {
        result.startError = "failed to encode command line";
        return result;
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = nullptr;

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        result.startError = "CreatePipe failed";
        return result;
    }
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmdWide.begin(), cmdWide.end());
    cmdBuf.push_back(L'\0');
    const BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                   nullptr, &si, &pi);
    CloseHandle(writePipe);
    if (!ok) {
        CloseHandle(readPipe);
        result.startError = "CreateProcessW failed";
        return result;
    }
    result.started = true;

    std::string output;
    char buffer[4096];
    DWORD bytesRead = 0;
    while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0) {
        output.append(buffer, buffer + bytesRead);
        if (output.size() > 1024 * 1024) {
            output += "\n... (output truncated) ...\n";
            // drain
            while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0) {
            }
            break;
        }
    }
    CloseHandle(readPipe);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    result.exitCode = static_cast<int>(exitCode);
    result.output = std::move(output);
    return result;
}

#else

ProcessResult runProcess(const std::vector<std::string>& args) {
    ProcessResult result;
    if (args.empty()) {
        result.startError = "no command";
        return result;
    }

    int pipeFd[2] = {-1, -1};
    if (pipe(pipeFd) != 0) {
        result.startError = "pipe() failed";
        return result;
    }

    // Build argv before forking: between fork() and exec() a child of a multithreaded process may only
    // call async-signal-safe functions, which excludes allocating memory.
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const auto& a : args) {
        argv.push_back(const_cast<char*>(a.c_str()));
    }
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        close(pipeFd[0]);
        close(pipeFd[1]);
        result.startError = "fork() failed";
        return result;
    }

    if (pid == 0) {
        // child
        dup2(pipeFd[1], STDOUT_FILENO);
        dup2(pipeFd[1], STDERR_FILENO);
        close(pipeFd[0]);
        close(pipeFd[1]);
        execvp(argv[0], argv.data());
        // exec failed; the parent sees exit code 127 and this message in the captured output.
        static const char kMessage[] = "execvp failed\n";
        if (write(STDERR_FILENO, kMessage, sizeof(kMessage) - 1) < 0) {
            _exit(127);
        }
        _exit(127);
    }

    // parent
    close(pipeFd[1]);
    result.started = true;
    std::string output;
    char buffer[4096];
    for (;;) {
        const ssize_t n = read(pipeFd[0], buffer, sizeof(buffer));
        if (n > 0) {
            output.append(buffer, buffer + n);
            if (output.size() > static_cast<size_t>(1024) * 1024) {
                output += "\n... (output truncated) ...\n";
                // drain
                while (read(pipeFd[0], buffer, sizeof(buffer)) > 0) {
                }
                break;
            }
        } else if (n == 0 || errno != EINTR) {
            break;
        }
    }
    close(pipeFd[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            result.exitCode = -1;
            result.output = std::move(output);
            return result;
        }
    }
    if (WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
    } else {
        result.exitCode = -1;
    }
    result.output = std::move(output);
    return result;
}

#endif

std::string defaultProfileForStage(ShaderStage /*stage*/) {
    // Vulkan 1.2 baseline (Step 1 backend) -> SPIR-V 1.5 is a safe default for all stages.
    return "spirv_1_5";
}

const char* stageName(ShaderStage stage) {
    switch (stage) {
    case ShaderStage::Vertex:
        return "vertex";
    case ShaderStage::Fragment:
        return "fragment";
    case ShaderStage::Compute:
        return "compute";
    }
    return "unknown";
}

std::optional<std::string> getEnvVar(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    size_t len = 0;
    if (_dupenv_s(&value, &len, name) != 0 || value == nullptr) {
        return std::nullopt;
    }
    std::string result(value);
    std::free(value);
    if (result.empty()) {
        return std::nullopt;
    }
    return result;
#else
    if (const char* value = std::getenv(name)) {
        if (*value != '\0') {
            return std::string(value);
        }
    }
    return std::nullopt;
#endif
}

std::filesystem::path resolveSlangc(const ShaderCompileRequest& request) {
    if (!request.slangcPath.empty()) {
        return request.slangcPath;
    }
    if (const auto env = getEnvVar("SPES_SLANGC")) {
        return utf8ToPath(*env);
    }
#if defined(_WIN32)
    return fs::path("slangc.exe");
#else
    return fs::path("slangc");
#endif
}

// Minimal JSON string-field extractor for reflection: looks for "name":"..." pairs in a very
// small, predictable slangc reflection JSON shape. This is intentionally conservative; we also
// keep raw JSON so callers can do full parsing later.
void extractBindingsFromJson(const std::string& json, std::vector<ShaderBinding>& out) {
    // Look for objects containing "name" and "binding" and optionally "kind"/"category".
    // This is not a full JSON parser; it captures the common flat case.
    size_t pos = 0;
    while (pos < json.size()) {
        const size_t namePos = json.find("\"name\"", pos);
        if (namePos == std::string::npos)
            break;
        const size_t colon = json.find(':', namePos);
        if (colon == std::string::npos)
            break;
        const size_t q1 = json.find('"', colon + 1);
        if (q1 == std::string::npos)
            break;
        const size_t q2 = json.find('"', q1 + 1);
        if (q2 == std::string::npos)
            break;
        const std::string name = json.substr(q1 + 1, q2 - (q1 + 1));

        ShaderBinding b;
        b.name = name;

        // scan forward a bit for binding/set/kind within the same object neighborhood
        const size_t windowEnd = std::min(json.size(), q2 + 400);
        auto findUint = [&](const char* key) -> std::optional<u32> {
            const size_t k = json.find(key, q2);
            if (k == std::string::npos || k > windowEnd)
                return std::nullopt;
            const size_t c = json.find(':', k);
            if (c == std::string::npos || c > windowEnd)
                return std::nullopt;
            size_t i = c + 1;
            while (i < windowEnd && std::isspace(static_cast<unsigned char>(json[i])))
                ++i;
            if (i >= windowEnd || !std::isdigit(static_cast<unsigned char>(json[i])))
                return std::nullopt;
            u32 v = 0;
            while (i < windowEnd && std::isdigit(static_cast<unsigned char>(json[i]))) {
                v = v * 10u + static_cast<u32>(json[i] - '0');
                ++i;
            }
            return v;
        };
        auto findString = [&](const char* key) -> std::string {
            const size_t k = json.find(key, q2);
            if (k == std::string::npos || k > windowEnd)
                return {};
            const size_t c = json.find(':', k);
            if (c == std::string::npos || c > windowEnd)
                return {};
            const size_t a = json.find('"', c + 1);
            if (a == std::string::npos || a > windowEnd)
                return {};
            const size_t bq = json.find('"', a + 1);
            if (bq == std::string::npos || bq > windowEnd)
                return {};
            return json.substr(a + 1, bq - (a + 1));
        };

        if (auto binding = findUint("\"binding\""))
            b.binding = *binding;
        if (auto set = findUint("\"set\""))
            b.set = *set;
        b.kind = findString("\"kind\"");
        if (b.kind.empty())
            b.kind = findString("\"category\"");

        // Only keep entries that look like resource bindings (have a binding number or a kind).
        if (b.kind.empty() && json.find("\"binding\"", q2) > windowEnd) {
            pos = q2 + 1;
            continue;
        }
        // avoid duplicates from repeated names by simple check
        const bool dup = std::any_of(out.begin(), out.end(), [&](const ShaderBinding& e) {
            return e.name == b.name && e.binding == b.binding && e.set == b.set && e.kind == b.kind;
        });
        if (!dup) {
            out.push_back(std::move(b));
        }
        pos = q2 + 1;
    }
}

}  // namespace

const char* shaderStageName(ShaderStage stage) {
    return stageName(stage);
}

static std::string hexU64(u64 value) {
    static const char* kHex = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<size_t>(i)] = kHex[value & 0xFu];
        value >>= 4;
    }
    return out;
}

static Result<std::string> readTextFileResult(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        return makeError(ErrorCode::NotFound, "file not found");
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (!in.good() && !in.eof()) {
        return makeError(ErrorCode::IoError, "failed to read file");
    }
    return ss.str();
}

static Result<void> writeBinaryFileResult(const fs::path& p, const void* data, size_t size) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) {
        return makeError(ErrorCode::IoError, "failed to open file for writing");
    }
    if (size > 0) {
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!out) {
            return makeError(ErrorCode::IoError, "failed to write file");
        }
    }
    return Result<void>{};
}

static Result<void> writeTextFileResult(const fs::path& p, std::string_view text) {
    return writeBinaryFileResult(p, text.data(), text.size());
}

static u64 hashFileContents(const fs::path& path) {
    auto bytes = readBinaryFile(path);
    if (!bytes.hasValue()) {
        return 0;
    }
    const auto& b = bytes.value();
    const std::string_view sv(reinterpret_cast<const char*>(b.data()), b.size());
    return hashFnv1a64(sv);
}

Result<u64> shaderCacheKey(const ShaderCompileRequest& request) {
    if (request.sourcePath.empty()) {
        return makeError(ErrorCode::InvalidArgument, "sourcePath is empty");
    }
    if (!fileExists(request.sourcePath)) {
        return makeError(ErrorCode::NotFound, "shader source file not found");
    }
    u64 h = kFnvOffsetBasis64;
    auto mixStr = [&](std::string_view s) {
        h = hashCombine(h, hashFnv1a64(s));
        h = hashCombine(h, static_cast<u64>(s.size()));
    };
    const u64 contentHash = hashFileContents(request.sourcePath);
    h = hashCombine(h, contentHash);
    mixStr(request.entryPoint);
    mixStr(stageName(request.stage));
    mixStr(request.profile.empty() ? defaultProfileForStage(request.stage) : request.profile);
    for (const auto& inc : request.includeDirs) {
        mixStr(pathToUtf8(inc));
    }
    for (const auto& def : request.defines) {
        mixStr(def);
    }
    // Include a small format version so cache can be invalidated when layout changes.
    h = hashCombine(h, 1ull);
    return h;
}

Result<std::vector<u32>> readSpirvFile(const std::filesystem::path& path) {
    auto bytesResult = readBinaryFile(path);
    if (!bytesResult.hasValue()) {
        return bytesResult.error();
    }
    const auto& bytes = bytesResult.value();
    if (bytes.size() % 4 != 0) {
        return makeError(ErrorCode::InvalidArgument, "SPIR-V file size is not a multiple of 4");
    }
    std::vector<u32> words(bytes.size() / 4);
    if (!bytes.empty()) {
        std::memcpy(words.data(), bytes.data(), bytes.size());
    }
    if (words.empty() || words[0] != 0x07230203u) {
        return makeError(ErrorCode::InvalidArgument, "file is not a SPIR-V binary");
    }
    return words;
}

Result<ShaderCompileResult> compileSlangToSpirv(const ShaderCompileRequest& request) {
    if (request.sourcePath.empty()) {
        return makeError(ErrorCode::InvalidArgument, "sourcePath is empty");
    }
    if (request.entryPoint.empty()) {
        return makeError(ErrorCode::InvalidArgument, "entryPoint is empty");
    }
    if (!fileExists(request.sourcePath)) {
        SPES_LOG_WARN(kLogCategory, "Shader source not found: %s", pathToUtf8(request.sourcePath).c_str());
        return makeError(ErrorCode::NotFound, "shader source file not found");
    }

    const fs::path slangc = resolveSlangc(request);
    // If it's an explicit path, verify it exists. If it's a bare name, let the OS resolve.
    if (slangc.has_parent_path() && !fileExists(slangc)) {
        SPES_LOG_WARN(kLogCategory, "slangc not found at: %s", pathToUtf8(slangc).c_str());
        return makeError(ErrorCode::NotFound, "slangc executable not found");
    }

    static std::atomic<unsigned long long> s_counter{0};
    const auto stamp = std::to_string(s_counter.fetch_add(1, std::memory_order_relaxed));
    const fs::path tempDir = fs::temp_directory_path();
    const fs::path outSpv = tempDir / fs::path("spes_shader_" + stamp + ".spv");
    const fs::path outJson = tempDir / fs::path("spes_shader_" + stamp + ".reflection.json");

    std::error_code ec;
    fs::remove(outSpv, ec);
    fs::remove(outJson, ec);

    std::vector<std::string> args;
    args.push_back(pathToUtf8(slangc));
    args.push_back(pathToUtf8(request.sourcePath));
    args.push_back("-target");
    args.push_back("spirv");
    args.push_back("-profile");
    args.push_back(request.profile.empty() ? defaultProfileForStage(request.stage) : request.profile);
    args.push_back("-entry");
    args.push_back(request.entryPoint);
    args.push_back("-stage");
    args.push_back(stageName(request.stage));
    args.push_back("-o");
    args.push_back(pathToUtf8(outSpv));
    // reflection
    args.push_back("-reflection-json");
    args.push_back(pathToUtf8(outJson));
    for (const auto& inc : request.includeDirs) {
        args.push_back("-I");
        args.push_back(pathToUtf8(inc));
    }
    for (const auto& def : request.defines) {
        args.push_back("-D");
        args.push_back(def);
    }

    SPES_LOG_INFO(kLogCategory, "Compiling shader: %s (%s:%s)", pathToUtf8(request.sourcePath).c_str(),
                  request.entryPoint.c_str(), stageName(request.stage));

    const ProcessResult proc = runProcess(args);
    ShaderCompileResult result;
    result.diagnostics = proc.output;

    if (!proc.started) {
        std::string msg = "failed to start slangc";
        if (!proc.startError.empty()) {
            msg += ": " + proc.startError;
        }
        SPES_LOG_WARN(kLogCategory, "%s", msg.c_str());
        // If it was a bare command name, this usually means not installed/on PATH.
        if (!slangc.has_parent_path()) {
            return makeError(ErrorCode::NotFound, "slangc not found (install Slang or set SPES_SLANGC)");
        }
        return makeError(ErrorCode::IoError, "failed to start slangc");
    }

    if (proc.exitCode != 0) {
        SPES_LOG_WARN(kLogCategory, "slangc failed (exit %d) for %s", proc.exitCode,
                      pathToUtf8(request.sourcePath).c_str());
        if (!proc.output.empty()) {
            SPES_LOG_WARN(kLogCategory, "slangc output:\n%s", proc.output.c_str());
        }
        return makeError(ErrorCode::InvalidArgument, "shader compilation failed");
    }

    auto spirv = readSpirvFile(outSpv);
    if (!spirv.hasValue()) {
        // Some slangc versions may emit to a different named file; keep diagnostics.
        SPES_LOG_WARN(kLogCategory, "slangc succeeded but SPIR-V output was not readable: %s",
                      spirv.error().message);
        return makeError(ErrorCode::IoError, "compiled SPIR-V output was not readable");
    }
    result.spirv = std::move(spirv.value());

    if (const auto json = readTextFileResult(outJson); json.hasValue()) {
        result.reflection.rawJson = json.value();
        result.reflection.entryPoint = request.entryPoint;
        result.reflection.stage = stageName(request.stage);
        extractBindingsFromJson(result.reflection.rawJson, result.reflection.bindings);
    } else {
        result.reflection.entryPoint = request.entryPoint;
        result.reflection.stage = stageName(request.stage);
    }

    fs::remove(outSpv, ec);
    fs::remove(outJson, ec);

    SPES_LOG_INFO(kLogCategory, "Shader compiled: %s (%zu SPIR-V words, %zu reflected bindings)",
                  request.entryPoint.c_str(), result.spirv.size(), result.reflection.bindings.size());
    return result;
}

Result<ShaderCompileResult> compileSlangToSpirvCached(const ShaderCompileRequest& request,
                                                      const std::filesystem::path& cacheDir) {
    auto keyResult = shaderCacheKey(request);
    if (!keyResult.hasValue()) {
        return keyResult.error();
    }
    const std::string key = hexU64(keyResult.value());
    const fs::path spvPath = cacheDir / fs::path(key + ".spv");
    const fs::path jsonPath = cacheDir / fs::path(key + ".json");

    if (fileExists(spvPath)) {
        auto spirv = readSpirvFile(spvPath);
        if (spirv.hasValue()) {
            ShaderCompileResult out;
            out.spirv = std::move(spirv.value());
            out.reflection.entryPoint = request.entryPoint;
            out.reflection.stage = stageName(request.stage);
            if (auto json = readTextFileResult(jsonPath); json.hasValue()) {
                out.reflection.rawJson = json.value();
                extractBindingsFromJson(out.reflection.rawJson, out.reflection.bindings);
            }
            SPES_LOG_INFO(kLogCategory, "Shader cache hit: %s (%s)", request.entryPoint.c_str(), key.c_str());
            return out;
        }
        // Corrupt cache entry: fall through to recompile.
        SPES_LOG_WARN(kLogCategory, "Shader cache entry unreadable, recompiling: %s", key.c_str());
    }

    auto compiled = compileSlangToSpirv(request);
    if (!compiled.hasValue()) {
        return compiled;
    }

    // Best-effort cache write.
    const auto& spv = compiled.value().spirv;
    if (!spv.empty()) {
        (void)writeBinaryFileResult(spvPath, spv.data(), spv.size() * sizeof(u32));
    }
    if (!compiled.value().reflection.rawJson.empty()) {
        (void)writeTextFileResult(jsonPath, compiled.value().reflection.rawJson);
    }
    return compiled;
}

ShaderHotReloader::ShaderHotReloader(ShaderCompileRequest request) : m_request(std::move(request)) {}

std::optional<Result<ShaderCompileResult>> ShaderHotReloader::reloadIfChanged() {
    std::error_code ec;
    const auto writeTime = fs::last_write_time(m_request.sourcePath, ec);
    if (ec) {
        if (!m_hasCompiled) {
            return compileSlangToSpirv(m_request);
        }
        return std::optional<Result<ShaderCompileResult>>{
            makeError(ErrorCode::NotFound, "shader source file not found")};
    }

    if (m_hasCompiled && writeTime == m_lastWrite) {
        return std::nullopt;
    }

    auto compiled = compileSlangToSpirv(m_request);
    if (compiled.hasValue()) {
        m_lastWrite = writeTime;
        m_hasCompiled = true;
    }
    return compiled;
}

}  // namespace spes::shader
