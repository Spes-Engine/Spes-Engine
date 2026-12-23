#pragma once

#include <memory_resource>
#include <vector>

#include "spes/core/types.h"

namespace spes::render {

// Generates a square RGBA8 checkerboard (alternating light/dark gray, opaque). Used as a procedural
// stand-in until image loading arrives in Phase C. Returns size*size*4 bytes; `cells` must divide `size`.
std::pmr::vector<u8> createCheckerboardPixels(u32 size, u32 cells, std::pmr::memory_resource& resource);

}  // namespace spes::render
