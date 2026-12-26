#pragma once

#include <array>

#include "spes/math/mat.h"
#include "spes/math/vec.h"
#include "spes/render/pbr_types.h"
#include "spes/rhi/types.h"

namespace spes::render {

inline constexpr u32 kShadowCascadeCount = 4;

// Reverse-Z depth convention shared by the shadow pass and the PCF sampling code:
// depth 1 = near plane (closest to the light), depth 0 = far plane, clear 0, compare GreaterEqual.
// A receiver is lit when receiverDepth + bias >= storedOccluderDepth, so bias is added to the
// receiver's depth (equivalently subtracted from the stored occluder depth). Normal-offset bias
// moves the receiver's lookup position along the normal toward the light before projection.
inline constexpr f32 kShadowClearDepth = 0.0f;

// Flags packed as u32 bits into FrameConstants::renderParams.w (passed as a float through std430).
inline constexpr u32 kShadowFlagEnabled = 1u << 0;
inline constexpr u32 kShadowFlagDebugTint = 1u << 1;

struct ShadowSettings {
    u32 cascadeCount = kShadowCascadeCount;
    f32 shadowDistance = 60.0f;  // furthest distance from the camera that receives shadows
    f32 splitLambda = 0.8f;      // practical split scheme: 0 = uniform, 1 = logarithmic
    u32 mapSize = 1024;          // resolution of one square cascade layer
    f32 nearExtension = 20.0f;   // light-space padding toward the light so off-slice casters still shadow
    f32 farExtension = 2.0f;     // light-space padding past the far side of the slice
    f32 depthBias = 0.0002f;     // constant bias in normalized reverse-Z depth units
    f32 slopeBias = 0.0005f;     // slope-scaled bias in normalized reverse-Z depth units
    f32 normalBias = 0.03f;      // world-space normal offset scaled by (1 - NdotL)
    f32 blendFraction = 0.12f;   // fraction of a cascade's range blended with the next cascade
};

// Returns kShadowCascadeCount + 1 split planes: [0] = cameraNear, [last] = shadowDistance.
// Monotonically increasing; intermediate splits blend logarithmic and uniform spacing.
std::array<f32, kShadowCascadeCount + 1> shadowCascadeSplits(f32 cameraNear, f32 shadowDistance,
                                                             f32 splitLambda);

// World-space corners of a camera frustum slice. Order: near (BL, BR, TL, TR), then far
// (BL, BR, TL, TR), using Vulkan NDC (+Y down, depth 1 = cameraNear / splitNear).
std::array<Vec3, 8> shadowFrustumCorners(const Mat4& invViewProj, f32 cameraNear, f32 splitNear,
                                         f32 splitFar);

struct CascadeMatrices {
    Mat4 view;
    Mat4 projection;
    Mat4 viewProj;
    f32 texelDepthScale = 0.0f;  // reverse-Z depth change across one shadow texel for slope = 1
};

// Fits an axis-aligned box around the slice in light space, snaps its center to texel increments
// to stop shimmering when the camera moves, and builds a reverse-Z orthographic projection.
// `lightDirection` points toward the light.
CascadeMatrices computeShadowCascade(const Mat4& invViewProj, Vec3 lightDirection, f32 cameraNear,
                                     f32 splitNear, f32 splitFar, f32 mapSize, f32 nearExtension,
                                     f32 farExtension);

// Reverse-Z orthographic projection: depth 1 at nearZ, 0 at farZ, +Y in light space maps to -Y clip.
Mat4 orthographicReverseZ(f32 left, f32 right, f32 bottom, f32 top, f32 nearZ, f32 farZ);

// Push constants for the depth-only shadow pass: cascade light matrix and the mesh's model matrix.
struct ShadowPushConstants {
    Vec4 cascadeCols[4];
    Vec4 modelCols[4];
};
static_assert(sizeof(ShadowPushConstants) == rhi::kMaxPushConstantBytes,
              "unexpected ShadowPushConstants size");

// Fills all shadow fields of a FrameConstants block from the camera's inverse view-projection.
void fillShadowConstants(FrameConstants& frame, const Mat4& invViewProj, Vec3 lightDirection,
                         const ShadowSettings& settings, f32 cameraNear, u32 shadowArrayIndex,
                         u32 shadowSamplerIndex, bool shadowsEnabled, bool shadowDebug);

}  // namespace spes::render
