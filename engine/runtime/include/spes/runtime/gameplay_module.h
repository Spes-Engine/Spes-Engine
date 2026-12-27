#pragma once

#include <string>

#include "spes/core/result.h"
#include "spes/runtime/dynamic_library.h"
#include "spes/runtime/gameplay_api.h"

namespace spes::runtime {

// Loads a gameplay shared library, runs its C entry point and polls the source file's modification
// timestamp every 0.5 s. On change it copies the library to a unique temporary path, loads the copy
// (Windows locks loaded DLLs), calls onLoad on the new module, then onUnload on the old one and frees
// the old handle. If loading or onLoad fails, the old module stays active and an error is returned.
class GameplayModule {
public:
    GameplayModule() = default;
    ~GameplayModule();

    GameplayModule(GameplayModule&&) noexcept;
    GameplayModule& operator=(GameplayModule&&) noexcept;
    GameplayModule(const GameplayModule&) = delete;
    GameplayModule& operator=(const GameplayModule&) = delete;

    // `context` is passed unchanged to every gameplay callback, which passes it back to SpesHostApi.
    // For GameplayHost it must be the GameplayHost* (see gameplay_host.h).
    static Result<GameplayModule> load(std::string_view sourcePath, const SpesHostApi& host, void* context);

    // Returns success with no action when nothing changed; returns an error (and keeps the old module
    // running) when a reload was attempted and failed.
    Result<void> pollReload(f32 dt);
    void update(f32 dt);
    void unload();

    bool loaded() const { return m_api != nullptr; }
    u32 reloadCount() const { return m_reloadCount; }
    const std::string& sourcePath() const { return m_sourcePath; }

private:
    struct Instance {
        DynamicLibrary library;
        const SpesGameplayApi* api = nullptr;
        std::string tempPath;
    };

    static Result<Instance> loadCopy(std::string_view sourcePath, u64 timestamp, const SpesHostApi& host,
                                     void* context, bool callOnLoad);

    DynamicLibrary m_library;
    const SpesGameplayApi* m_api = nullptr;
    SpesHostApi m_hostApi{};
    void* m_context = nullptr;
    std::string m_sourcePath;
    std::string m_tempPath;
    u64 m_timestamp = 0;
    f32 m_pollTimer = 0.0f;
    u32 m_reloadCount = 0;
};

}  // namespace spes::runtime
