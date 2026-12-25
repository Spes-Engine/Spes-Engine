#pragma once

#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/math/vec.h"
#include "spes/rhi/device.h"

namespace spes::render {

// Load-time input for building an image-based lighting environment. A Radiance .hdr file can be decoded
// with spes::assets::loadRadianceHdr() and passed as EquirectHdr; the other two modes need no file so CI
// and the default sample run without external assets. All colors are linear.
struct IblSource {
    enum class Kind : u8 { UniformWhite, ProceduralSky, EquirectHdr };

    Kind kind = Kind::ProceduralSky;
    f32 intensity = 1.0f;          // multiplier applied to all three modes
    u32 width = 0;                 // EquirectHdr only
    u32 height = 0;                // EquirectHdr only
    const Vec4* pixels = nullptr;  // EquirectHdr only: width * height linear RGBA floats
};

// GPU textures and bindless indices produced by buildIblEnvironment(). `brdfLut` is environment
// independent: build it once with buildBrdfLut() and pass it to subsequent builds, keeping ownership
// in the caller. destroyIblEnvironment() destroys only the three environment textures unless
// `ownsBrdfLut` is true.
struct IblEnvironment {
    rhi::TextureHandle environmentCube;  // RGBA16F, full mip chain; also used as the skybox
    rhi::TextureHandle irradianceCube;   // 32x32 RGBA16F, cosine-weighted diffuse irradiance
    rhi::TextureHandle prefilteredCube;  // 128x128 RGBA16F, GGX prefiltered specular
    rhi::TextureHandle brdfLut;          // 256x256 RG16F, split-sum scale/bias
    u32 environmentIndex = rhi::kInvalidBindlessIndex;
    u32 irradianceIndex = rhi::kInvalidBindlessIndex;
    u32 prefilteredIndex = rhi::kInvalidBindlessIndex;
    u32 brdfLutIndex = rhi::kInvalidBindlessIndex;
    u32 prefilteredMipCount = 5;
    bool ownsBrdfLut = false;

    bool valid() const {
        return environmentCube.isValid() && irradianceCube.isValid() && prefilteredCube.isValid() &&
               brdfLut.isValid();
    }
};

// Builds the environment-independent split-sum BRDF lookup table with a fullscreen-triangle fragment
// pass. Create it once per device and reuse it for all IblEnvironment instances.
Result<rhi::TextureHandle> buildBrdfLut(rhi::Device& device, Allocator& allocator = defaultAllocator());

// Builds the environment cube, diffuse irradiance cube and prefiltered specular cube at load time.
// Uses blocking Device::submit() calls: this is a load-time utility, never a per-frame operation.
// Because the render graph has no cube-face resource type, this builder is the documented exception
// that drives CommandList directly, transitioning each whole texture between RenderTarget and
// ShaderRead (see docs/render-graph.md and docs/rendering.md).
Result<IblEnvironment> buildIblEnvironment(rhi::Device& device, const IblSource& source,
                                           rhi::TextureHandle brdfLut = {},
                                           Allocator& allocator = defaultAllocator());

void destroyIblEnvironment(rhi::Device& device, IblEnvironment& environment);

}  // namespace spes::render
