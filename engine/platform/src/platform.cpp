#include "spes/platform/platform.h"

#include <SDL3/SDL.h>
#include <mutex>

#include "spes/core/log.h"

namespace spes {

namespace {

std::mutex g_platformMutex;
int g_referenceCount = 0;

}  // namespace

Result<void> initializePlatform() {
    const std::lock_guard<std::mutex> lock(g_platformMutex);
    if (g_referenceCount == 0) {
        // Video includes events, keyboard, and mouse. (SDL3's timer needs no initialization.)
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            SPES_LOG_ERROR("platform", "SDL_Init failed: %s", SDL_GetError());
            return makeError(ErrorCode::IoError, "failed to initialize the SDL platform");
        }
    }
    ++g_referenceCount;
    SPES_LOG_DEBUG("platform", "platform initialized (references: %d)", g_referenceCount);
    return Result<void>{};
}

void shutdownPlatform() {
    const std::lock_guard<std::mutex> lock(g_platformMutex);
    if (g_referenceCount <= 0) {
        SPES_LOG_WARN("platform", "shutdownPlatform called without a matching initializePlatform");
        return;
    }
    if (--g_referenceCount == 0) {
        SDL_Quit();
        SPES_LOG_DEBUG("platform", "platform shut down");
    }
}

bool isPlatformInitialized() {
    const std::lock_guard<std::mutex> lock(g_platformMutex);
    return g_referenceCount > 0;
}

}  // namespace spes
