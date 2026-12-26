#include "spes/render/shadows.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "spes/core/assert.h"

namespace spes::render {

std::array<f32, kShadowCascadeCount + 1> shadowCascadeSplits(f32 cameraNear, f32 shadowDistance,
                                                             f32 splitLambda) {
    SPES_ASSERT(cameraNear > 0.0f && shadowDistance > cameraNear, "invalid shadow split range");
    const f32 lambda = std::clamp(splitLambda, 0.0f, 1.0f);
    const f32 range = shadowDistance - cameraNear;
    const f32 ratio = shadowDistance / cameraNear;
    std::array<f32, kShadowCascadeCount + 1> splits{};
    splits[0] = cameraNear;
    for (u32 i = 1; i < kShadowCascadeCount; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(kShadowCascadeCount);
        const f32 logarithmic = cameraNear * std::pow(ratio, t);
        const f32 uniform = cameraNear + range * t;
        splits[i] =
            std::clamp(lambda * logarithmic + (1.0f - lambda) * uniform, splits[i - 1], shadowDistance);
    }
    splits[kShadowCascadeCount] = shadowDistance;
    return splits;
}

std::array<Vec3, 8> shadowFrustumCorners(const Mat4& invViewProj, f32 cameraNear, f32 splitNear,
                                         f32 splitFar) {
    SPES_ASSERT(cameraNear > 0.0f && splitNear > 0.0f && splitFar >= splitNear, "invalid frustum slice");
    // perspectiveReverseZ maps a point at view depth d (along -Z) to NDC z = cameraNear / d.
    const f32 zNear = std::clamp(cameraNear / splitNear, 0.0f, 1.0f);
    const f32 zFar = std::clamp(cameraNear / std::max(splitFar, cameraNear), 0.0f, zNear);
    const f32 x[2] = {-1.0f, 1.0f};
    const f32 y[2] = {-1.0f, 1.0f};  // Vulkan NDC: -1 = top, +1 = bottom
    const f32 z[2] = {zNear, zFar};
    std::array<Vec3, 8> corners{};
    u32 k = 0;
    for (u32 slice = 0; slice < 2; ++slice) {
        for (u32 top = 0; top < 2; ++top) {
            for (u32 left = 0; left < 2; ++left) {
                const Vec4 h = invViewProj * Vec4(x[left], y[top], z[slice], 1.0f);
                corners[k++] = h.xyz() / h.w;
            }
        }
    }
    return corners;
}

Mat4 orthographicReverseZ(f32 left, f32 right, f32 bottom, f32 top, f32 nearZ, f32 farZ) {
    SPES_ASSERT(right > left && top > bottom && farZ > nearZ && nearZ > 0.0f,
                "invalid orthographic reverse-Z projection");
    // Column-vector transform with Vulkan's Y-down clip space (matching perspectiveReverseZ).
    // z_clip = z_view / (farZ - nearZ) + farZ / (farZ - nearZ), so z_view = -nearZ -> 1 and
    // z_view = -farZ -> 0 (the same reverse-Z convention as the scene projection).
    const f32 invWidth = 1.0f / (right - left);
    const f32 invHeight = 1.0f / (top - bottom);
    const f32 invDepth = 1.0f / (farZ - nearZ);
    return Mat4(Vec4(2.0f * invWidth, 0.0f, 0.0f, 0.0f), Vec4(0.0f, -2.0f * invHeight, 0.0f, 0.0f),
                Vec4(0.0f, 0.0f, invDepth, 0.0f),
                Vec4(-(right + left) * invWidth, (top + bottom) * invHeight, farZ * invDepth, 1.0f));
}

CascadeMatrices computeShadowCascade(const Mat4& invViewProj, Vec3 lightDirection, f32 cameraNear,
                                     f32 splitNear, f32 splitFar, f32 mapSize, f32 nearExtension,
                                     f32 farExtension) {
    SPES_ASSERT(mapSize > 0 && nearExtension >= 0.0f && farExtension >= 0.0f,
                "invalid shadow cascade parameters");
    const std::array<Vec3, 8> corners = shadowFrustumCorners(invViewProj, cameraNear, splitNear, splitFar);
    Vec3 center(0.0f);
    for (const Vec3& corner : corners) {
        center += corner;
    }
    center /= 8.0f;

    const Vec3 L = normalize(lightDirection);  // toward the light
    const Vec3 up = std::abs(L.y) > 0.99f ? Vec3(0.0f, 0.0f, 1.0f) : Vec3(0.0f, 1.0f, 0.0f);
    const Vec3 eye = center + L * (splitFar * 2.0f + 50.0f);
    const Mat4 view = lookAt(eye, center, up);

    f32 minX = 1.0e30f, maxX = -1.0e30f;
    f32 minY = 1.0e30f, maxY = -1.0e30f;
    f32 minD = 1.0e30f, maxD = -1.0e30f;
    for (const Vec3& corner : corners) {
        const Vec3 p = transformPoint(view, corner);
        minX = std::min(minX, p.x);
        maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
        // In light view space the light looks down -Z, so distance along the light direction is -z.
        const f32 d = -p.z;
        minD = std::min(minD, d);
        maxD = std::max(maxD, d);
    }

    // Use a square light-space box sized by the larger frustum extent plus a small margin, then snap
    // its center to whole texels. This keeps the shadow texel grid stationary as the camera moves.
    f32 extent = std::max(maxX - minX, maxY - minY) * 0.5f;
    extent = extent * 1.02f + 0.01f;
    const f32 texelSize = (2.0f * extent) / static_cast<f32>(mapSize);
    const f32 snappedX = std::floor((minX + maxX) * 0.5f / texelSize) * texelSize;
    const f32 snappedY = std::floor((minY + maxY) * 0.5f / texelSize) * texelSize;
    const f32 left = snappedX - extent;
    const f32 right = snappedX + extent;
    const f32 bottom = snappedY - extent;
    const f32 top = snappedY + extent;
    // Extend the near plane toward the light (smaller d) so casters just outside the slice still
    // project into the shadow map; pad the far plane slightly so slice corners stay inside [0, 1].
    const f32 nearZ = std::max(0.01f, minD - nearExtension);
    const f32 farZ = std::max(maxD + farExtension, nearZ + 0.02f);
    const Mat4 projection = orthographicReverseZ(left, right, bottom, top, nearZ, farZ);
    const f32 texelDepthScale = texelSize / (farZ - nearZ);
    return CascadeMatrices{view, projection, projection * view, texelDepthScale};
}

void fillShadowConstants(FrameConstants& frame, const Mat4& invViewProj, Vec3 lightDirection,
                         const ShadowSettings& settings, f32 cameraNear, u32 shadowArrayIndex,
                         u32 shadowSamplerIndex, bool shadowsEnabled, bool shadowDebug) {
    const std::array<f32, kShadowCascadeCount + 1> splits =
        shadowCascadeSplits(cameraNear, settings.shadowDistance, settings.splitLambda);
    frame.cascadeCount = settings.cascadeCount;
    frame.shadowArrayIndex = shadowArrayIndex;
    frame.shadowSamplerIndex = shadowSamplerIndex;
    frame.cascadePlanes[0] = Vec4(splits[0], splits[1], splits[2], splits[3]);
    frame.cascadePlanes[1] = Vec4(splits[kShadowCascadeCount], static_cast<f32>(settings.mapSize),
                                  settings.depthBias, settings.slopeBias);
    frame.shadowParams = Vec4(settings.normalBias, settings.blendFraction, 0.0f, 0.0f);
    u32 flags = 0;
    flags = shadowsEnabled ? (flags | kShadowFlagEnabled) : (flags & ~kShadowFlagEnabled);
    flags = shadowDebug ? (flags | kShadowFlagDebugTint) : (flags & ~kShadowFlagDebugTint);
    // The shader reads these bits with asuint(); reinterpret the u32 flags without float conversion.
    frame.renderParams.w = std::bit_cast<f32>(flags);

    f32 texelDepthScale[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (u32 i = 0; i < settings.cascadeCount && i < kShadowCascadeCount; ++i) {
        const CascadeMatrices cascade = computeShadowCascade(
            invViewProj, lightDirection, cameraNear, splits[i], splits[i + 1],
            static_cast<f32>(settings.mapSize), settings.nearExtension, settings.farExtension);
        for (u32 c = 0; c < 4; ++c) {
            frame.cascadeViewProjCols[i][c] = cascade.viewProj.cols[c];
        }
        texelDepthScale[i] = cascade.texelDepthScale;
    }
    frame.cascadeTexelDepthScale =
        Vec4(texelDepthScale[0], texelDepthScale[1], texelDepthScale[2], texelDepthScale[3]);
}

}  // namespace spes::render
