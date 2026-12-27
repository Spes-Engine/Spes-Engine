#include "spes/runtime/gameplay_module.h"

#include <cstdio>
#include <cstdlib>
#include <span>
#include <utility>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "spes/core/log.h"
#include "spes/core/memory.h"
#include "spes/core/memory_resource.h"
#include "spes/platform/filesystem.h"

namespace spes::runtime {

namespace {

constexpr f32 kPollIntervalSeconds = 0.5f;

std::string envValue(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
        return {};
    }
    std::string result(value);
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

std::string tempDirectory() {
    std::string value = envValue("TMPDIR");
    if (value.empty()) {
        value = envValue("TEMP");
    }
    return value.empty() ? std::string(".") : value;
}

u32 processId() {
#if defined(_WIN32)
    return static_cast<u32>(GetCurrentProcessId());
#else
    return static_cast<u32>(getpid());
#endif
}

std::string fileExtension(std::string_view path) {
    const usize slash = path.find_last_of("/\\");
    const usize dot = path.find_last_of('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
        return {};
    }
    return std::string(path.substr(dot));
}

std::string uniqueTempPath(std::string_view sourcePath, u64 timestamp) {
    char suffix[64];
    std::snprintf(suffix, sizeof(suffix), "_%u_%llu", processId(),
                  static_cast<unsigned long long>(timestamp));
    return tempDirectory() + "/spes_gameplay" + suffix + fileExtension(sourcePath);
}

}  // namespace

GameplayModule::~GameplayModule() {
    unload();
}

GameplayModule::GameplayModule(GameplayModule&& other) noexcept
    : m_library(std::move(other.m_library)), m_api(other.m_api), m_hostApi(other.m_hostApi),
      m_context(other.m_context), m_sourcePath(std::move(other.m_sourcePath)),
      m_tempPath(std::move(other.m_tempPath)), m_timestamp(other.m_timestamp), m_pollTimer(other.m_pollTimer),
      m_reloadCount(other.m_reloadCount) {
    other.m_api = nullptr;
    other.m_context = nullptr;
}

GameplayModule& GameplayModule::operator=(GameplayModule&& other) noexcept {
    if (this != &other) {
        unload();
        m_library = std::move(other.m_library);
        m_api = other.m_api;
        m_hostApi = other.m_hostApi;
        m_context = other.m_context;
        m_sourcePath = std::move(other.m_sourcePath);
        m_tempPath = std::move(other.m_tempPath);
        m_timestamp = other.m_timestamp;
        m_pollTimer = other.m_pollTimer;
        m_reloadCount = other.m_reloadCount;
        other.m_api = nullptr;
        other.m_context = nullptr;
    }
    return *this;
}

Result<GameplayModule::Instance> GameplayModule::loadCopy(std::string_view sourcePath, u64 timestamp,
                                                          const SpesHostApi& host, void* context,
                                                          bool callOnLoad) {
    const std::string tempPath = uniqueTempPath(sourcePath, timestamp);
    AllocatorResource resource(defaultAllocator());
    std::pmr::vector<u8> bytes(&resource);
    Result<void> read = readFileBytes(sourcePath, bytes);
    if (!read) {
        return read.error();
    }
    Result<void> written = writeFileBytes(tempPath, std::span<const u8>(bytes.data(), bytes.size()));
    if (!written) {
        return written.error();
    }
    Result<DynamicLibrary> library = DynamicLibrary::open(tempPath.c_str());
    if (!library) {
        removeFile(tempPath);
        return library.error();
    }
    auto entry = reinterpret_cast<SpesGameplayApiFn>(library.value().symbol("spes_gameplay_api"));
    if (entry == nullptr) {
        removeFile(tempPath);
        return makeError(ErrorCode::InvalidData, "gameplay library does not export spes_gameplay_api");
    }
    const SpesGameplayApi* api = entry();
    if (api == nullptr || api->abiVersion != SPES_GAMEPLAY_ABI_VERSION || api->onUpdate == nullptr) {
        removeFile(tempPath);
        return makeError(ErrorCode::Unsupported, "gameplay ABI version mismatch");
    }
    if (api->registerComponents != nullptr && !api->registerComponents(&host, context)) {
        removeFile(tempPath);
        return makeError(ErrorCode::InvalidData, "gameplay registerComponents failed");
    }
    if (callOnLoad && api->onLoad != nullptr && !api->onLoad(&host, context)) {
        removeFile(tempPath);
        return makeError(ErrorCode::InvalidData, "gameplay onLoad failed");
    }
    return Instance{std::move(library.value()), api, tempPath};
}

Result<GameplayModule> GameplayModule::load(std::string_view sourcePath, const SpesHostApi& host,
                                            void* context) {
    const Result<u64> timestamp = fileModifiedTime(sourcePath);
    if (!timestamp) {
        return timestamp.error();
    }
    Result<Instance> instance = loadCopy(sourcePath, timestamp.value(), host, context, true);
    if (!instance) {
        return instance.error();
    }
    GameplayModule module;
    module.m_library = std::move(instance.value().library);
    module.m_api = instance.value().api;
    module.m_hostApi = host;
    module.m_context = context;
    module.m_sourcePath = std::string(sourcePath);
    module.m_tempPath = std::move(instance.value().tempPath);
    module.m_timestamp = timestamp.value();
    SPES_LOG_INFO("hot-reload", "loaded gameplay library '%s'", module.m_sourcePath.c_str());
    return module;
}

Result<void> GameplayModule::pollReload(f32 dt) {
    if (m_api == nullptr || m_context == nullptr) {
        return makeError(ErrorCode::Unsupported, "no gameplay module loaded");
    }
    m_pollTimer += dt;
    if (m_pollTimer < kPollIntervalSeconds) {
        return {};
    }
    m_pollTimer = 0.0f;
    const Result<u64> timestamp = fileModifiedTime(m_sourcePath);
    if (!timestamp) {
        return timestamp.error();
    }
    if (timestamp.value() == m_timestamp) {
        return {};
    }
    Result<Instance> fresh = loadCopy(m_sourcePath, timestamp.value(), m_hostApi, m_context, true);
    if (!fresh) {
        SPES_LOG_ERROR("hot-reload", "reload failed, keeping the previous module: %s", fresh.error().message);
        return fresh.error();
    }
    if (m_api->onUnload != nullptr) {
        m_api->onUnload(&m_hostApi, m_context);
    }
    m_library.close();
    removeFile(m_tempPath);
    m_library = std::move(fresh.value().library);
    m_api = fresh.value().api;
    m_tempPath = std::move(fresh.value().tempPath);
    m_timestamp = timestamp.value();
    ++m_reloadCount;
    SPES_LOG_INFO("hot-reload", "reloaded gameplay library '%s' (reload #%u)", m_sourcePath.c_str(),
                  m_reloadCount);
    return {};
}

void GameplayModule::update(f32 dt) {
    if (m_api != nullptr && m_api->onUpdate != nullptr) {
        m_api->onUpdate(&m_hostApi, m_context, dt);
    }
}

void GameplayModule::unload() {
    if (m_api != nullptr && m_context != nullptr && m_api->onUnload != nullptr) {
        m_api->onUnload(&m_hostApi, m_context);
    }
    m_api = nullptr;
    m_context = nullptr;
    m_library.close();
    if (!m_tempPath.empty()) {
        removeFile(m_tempPath);
        m_tempPath.clear();
    }
}

}  // namespace spes::runtime
