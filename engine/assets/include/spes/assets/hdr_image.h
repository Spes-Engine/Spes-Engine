#pragma once

#include <memory_resource>
#include <string_view>
#include <vector>

#include "spes/core/result.h"
#include "spes/core/types.h"
#include "spes/math/vec.h"

namespace spes::assets {

// A decoded Radiance .hdr image in linear RGB floating point, useful as an image-based lighting
// environment source. Untrusted input: invalid, truncated or oversized files return errors.
struct HdrImage {
    u32 width = 0;
    u32 height = 0;
    std::pmr::vector<Vec4> pixels;  // linear RGB, alpha = 1
    explicit HdrImage(std::pmr::memory_resource* resource) : pixels(resource) {}
};

Result<HdrImage> loadRadianceHdr(std::string_view path, std::pmr::memory_resource& resource);

}  // namespace spes::assets
