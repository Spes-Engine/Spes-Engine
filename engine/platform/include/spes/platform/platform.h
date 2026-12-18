#pragma once

#include "spes/core/result.h"

namespace spes {

// Initializes the platform layer (SDL3 video + timer subsystems). Reference-counted and
// idempotent: every successful initializePlatform() must be matched by shutdownPlatform().
// Window creation and event polling require the platform to be initialized first.
//
// Typical application startup:
//     if (const Result<void> result = initializePlatform(); !result) { ... }
//     ... run ...
//     shutdownPlatform();
Result<void> initializePlatform();

// Releases one initializePlatform() reference. When the count reaches zero the platform is
// shut down. Calling this more times than initializePlatform() is a programming error and is
// ignored with a warning.
void shutdownPlatform();

// True while at least one initializePlatform() reference is held.
bool isPlatformInitialized();

}  // namespace spes
