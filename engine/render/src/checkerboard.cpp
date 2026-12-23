#include "spes/render/checkerboard.h"

#include "spes/core/assert.h"

namespace spes::render {

std::pmr::vector<u8> createCheckerboardPixels(u32 size, u32 cells, std::pmr::memory_resource& resource) {
    SPES_ASSERT(size > 0 && cells > 0 && size % cells == 0, "checkerboard size must be a multiple of cells");
    std::pmr::vector<u8> pixels(&resource);
    pixels.resize(static_cast<usize>(size) * size * 4);
    const u32 cellSize = size / cells;
    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            const bool light = ((x / cellSize) + (y / cellSize)) % 2 == 0;
            const u8 value = light ? 230 : 60;
            const usize offset = (static_cast<usize>(y) * size + x) * 4;
            pixels[offset + 0] = value;
            pixels[offset + 1] = value;
            pixels[offset + 2] = value;
            pixels[offset + 3] = 255;
        }
    }
    return pixels;
}

}  // namespace spes::render
