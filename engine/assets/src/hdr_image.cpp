#include "spes/assets/hdr_image.h"

#include <cmath>
#include <cstring>
#include <memory_resource>
#include <vector>

#include "spes/core/log.h"
#include "spes/platform/filesystem.h"

#define STBI_NO_STDIO
#include <stb_image.h>

namespace spes::assets {

Result<HdrImage> loadRadianceHdr(std::string_view path, std::pmr::memory_resource& resource) {
    std::pmr::vector<u8> fileBytes(&resource);
    const Result<void> read = readFileBytes(path, fileBytes);
    if (!read) {
        return read.error();
    }
    if (fileBytes.empty() || fileBytes.size() > static_cast<usize>(256u) * 1024u * 1024u) {
        return makeError(ErrorCode::InvalidData, "HDR file is empty or too large");
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    float* decoded =
        stbi_loadf_from_memory(reinterpret_cast<const stbi_uc*>(fileBytes.data()),
                               static_cast<int>(fileBytes.size()), &width, &height, &channels, 4);
    if (decoded == nullptr) {
        SPES_LOG_WARN("assets", "Radiance HDR decode failed: %s", stbi_failure_reason());
        return makeError(ErrorCode::InvalidData, "could not decode Radiance HDR image");
    }
    HdrImage image(&resource);
    if (width <= 0 || height <= 0 || width > 8192 || height > 8192) {
        stbi_image_free(decoded);
        return makeError(ErrorCode::InvalidData, "HDR image dimensions are invalid or too large");
    }
    image.width = static_cast<u32>(width);
    image.height = static_cast<u32>(height);
    const usize count = static_cast<usize>(image.width) * image.height;
    image.pixels.resize(count);
    for (usize i = 0; i < count; ++i) {
        const Vec4 pixel(decoded[i * 4u], decoded[i * 4u + 1u], decoded[i * 4u + 2u], 1.0f);
        if (!std::isfinite(pixel.x) || !std::isfinite(pixel.y) || !std::isfinite(pixel.z)) {
            stbi_image_free(decoded);
            return makeError(ErrorCode::InvalidData, "HDR image contains non-finite pixels");
        }
        image.pixels[i] = pixel;
    }
    stbi_image_free(decoded);
    return image;
}

}  // namespace spes::assets
