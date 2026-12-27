#pragma once

#include <string_view>

#include "spes/core/result.h"
#include "spes/scene/world.h"

namespace spes::scene {

// Line-based, human-readable scene format (version 1). Header lines declare components in registration
// order (`component <id> <name> <version>`); entity blocks follow in ascending index order with their
// components in the same order. Saving twice produces identical bytes.
//
// loadScene() clears the world first, rejects unknown component names, version mismatches, malformed
// lines, duplicate entities and out-of-order entity indices.
Result<void> saveScene(const World& world, std::string_view path);
Result<void> loadScene(World& world, std::string_view path);

}  // namespace spes::scene
