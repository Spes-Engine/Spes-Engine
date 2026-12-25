#include <doctest.h>

#include <ostream>
#include <string_view>

#include "spes/rhi/types.h"

using namespace spes;
using namespace spes::rhi;

TEST_CASE("format sizes") {
    CHECK(formatSizeBytes(Format::Undefined) == 0);
    CHECK(formatSizeBytes(Format::R8Unorm) == 1);
    CHECK(formatSizeBytes(Format::RG8Unorm) == 2);
    CHECK(formatSizeBytes(Format::RGBA8Unorm) == 4);
    CHECK(formatSizeBytes(Format::BGRA8Srgb) == 4);
    CHECK(formatSizeBytes(Format::RGBA16Float) == 8);
    CHECK(formatSizeBytes(Format::RGB32Float) == 12);
    CHECK(formatSizeBytes(Format::RGBA32Float) == 16);
    CHECK(formatSizeBytes(Format::D32Float) == 4);
}

TEST_CASE("depth and sRGB classification") {
    CHECK(isDepthFormat(Format::D32Float));
    CHECK_FALSE(isDepthFormat(Format::RGBA8Unorm));
    CHECK(isSrgbFormat(Format::RGBA8Srgb));
    CHECK(isSrgbFormat(Format::BGRA8Srgb));
    CHECK_FALSE(isSrgbFormat(Format::RGBA8Unorm));
    CHECK_FALSE(isSrgbFormat(Format::RGBA16Float));
}

TEST_CASE("every format has a distinct name") {
    constexpr Format all[] = {Format::Undefined,  Format::R8Unorm,     Format::RG8Unorm,  Format::RGBA8Unorm,
                              Format::RGBA8Srgb,  Format::BGRA8Unorm,  Format::BGRA8Srgb, Format::R16Float,
                              Format::RG16Float,  Format::RGBA16Float, Format::R32Float,  Format::RG32Float,
                              Format::RGB32Float, Format::RGBA32Float, Format::R32Uint,   Format::D32Float};
    for (usize i = 0; i < std::size(all); ++i) {
        CHECK(std::string_view(formatName(all[i])) != "Unknown");
        for (usize j = i + 1; j < std::size(all); ++j) {
            CHECK(std::string_view(formatName(all[i])) != std::string_view(formatName(all[j])));
        }
    }
}

TEST_CASE("resource state names") {
    CHECK(std::string_view(resourceStateName(ResourceState::RenderTarget)) == "RenderTarget");
    CHECK(std::string_view(resourceStateName(ResourceState::Present)) == "Present");
}
