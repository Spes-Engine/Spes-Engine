#pragma once

#include <cstddef>
#include <memory_resource>
#include <utility>
#include <vector>

#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/math/mat.h"
#include "spes/math/vec.h"
#include "spes/rhi/device.h"

namespace spes::render {

// Tonemap operators selectable at runtime; the same values are used in the shader's constants.
enum class TonemapOperator : u8 { ACES = 0, Reinhard = 1 };

// CPU reference for the tonemapping operators (linear in, linear out; the sRGB backbuffer encodes
// on write). Exposure is in EV: exposed = color * 2^exposureEV.
Vec3 tonemapReference(Vec3 hdr, f32 exposureEV, TonemapOperator op);

// Per-frame constants, read by the PBR, skybox and post shaders from a bindless storage buffer
// (set 0, binding 3). All fields follow std430/float4 alignment so the Slang struct matches exactly.
// renderParams.w packs the shadow flags (bit 0 = shadows enabled, bit 1 = cascade debug tint) as a u32.
struct alignas(16) FrameConstants {
    Vec4 viewProjCols[4];     // 64 bytes: columns of the view-projection matrix
    Vec4 invViewProjCols[4];  // 64 bytes: columns of its inverse (for skybox view rays)
    Vec4 cameraPosition;      // xyz = camera position, w = environmentIntensity
    Vec4 lightDirection;      // xyz = direction toward the light, w = lightIntensity
    Vec4 lightColor;          // rgb = linear light color, w = shadowFactor (written by pbr.slang)
    Vec4 renderParams;        // x = exposureEV, y = tonemapOperator, z = prefilteredMipCount, w = flags
    Vec4 cascadeViewProjCols[4][4];  // 256 bytes: four light-space view-projection matrices
    Vec4 cascadePlanes[2];  // [0] = (near, s1, s2, s3), [1] = (shadowDistance, mapSize, depthBias, slopeBias)
    Vec4 shadowParams;      // x = normalBias, y = blendFraction, z/w = unused
    Vec4 cascadeTexelDepthScale;  // per-cascade reverse-Z depth change across one shadow texel
    u32 shadowArrayIndex = rhi::kInvalidBindlessIndex;    // 2D-array bindless index (binding 5)
    u32 shadowSamplerIndex = rhi::kInvalidBindlessIndex;  // clamp sampler for shadow sampling
    u32 cascadeCount = 0;
    u32 pad0 = 0;
    u32 irradianceIndex;   // cube bindless index
    u32 prefilteredIndex;  // cube bindless index
    u32 brdfLutIndex;      // 2D bindless index
    u32 samplerIndex;      // linear repeat sampler for materials
    u32 skySamplerIndex;   // linear clamp sampler for the environment/skybox
    u32 pad[3] = {0, 0, 0};
};
static_assert(sizeof(FrameConstants) == 560, "unexpected FrameConstants size");

// Per-material constants, uploaded once as an array into a bindless storage buffer.
struct alignas(16) MaterialData {
    Vec4 baseColorFactor;         // rgb = linear base color, a = alphaCutoff (for MASK)
    Vec4 emissiveFactorStrength;  // rgb = linear emissive, a = occlusionStrength
    u32 baseColorTexture = rhi::kInvalidBindlessIndex;
    u32 metallicRoughnessTexture = rhi::kInvalidBindlessIndex;
    u32 normalTexture = rhi::kInvalidBindlessIndex;
    u32 occlusionTexture = rhi::kInvalidBindlessIndex;
    u32 emissiveTexture = rhi::kInvalidBindlessIndex;
    u32 pad[3] = {0, 0, 0};
    Vec4 params;  // x = metallicFactor, y = roughnessFactor, z = normalScale, w = samplerIndex
};
static_assert(sizeof(MaterialData) == 80, "unexpected MaterialData size");

// Push constants for the PBR mesh shader (<= 128 bytes). When bit 2 of `flags` is set, the vertex
// shader reads its transform, material and flags from the GPU instance buffer at `instanceBufferIndex`.
struct PbrPushConstants {
    Vec4 modelCols[4];
    u32 frameBufferIndex;
    u32 materialBufferIndex;
    u32 materialIndex;
    u32 flags;  // bit 0 = alphaMask, bit 1 = doubleSided, bit 2 = instanced (GPU culling)
    u32 instanceBufferIndex;
    u32 pad[3] = {0, 0, 0};
};
static_assert(sizeof(PbrPushConstants) == 96, "unexpected PbrPushConstants size");

// Meshlet scene draw selection: Auto uses mesh shaders when VK_EXT_mesh_shader (taskShader and
// meshShader) is available and compute cull + indirect draws otherwise; ForceMesh errors at
// creation or switch time on devices without mesh shader support; ForceFallback forces compute
// cull + indirect draws even on mesh-capable devices.
enum class MeshletPath : u8 { Auto = 0, ForceMesh = 1, ForceFallback = 2 };

inline constexpr u32 kMeshletTaskThreads = 32;

// Push constants shared by the task, mesh and fragment stages of the meshlet mesh pipeline
// (128 bytes, the Vulkan minimum maxPushConstantsSize). Byte offsets 64..92 match PbrPushConstants
// and pbr.slang's PushConstants (frameBufferIndex at 64, materialBufferIndex at 68), while bytes
// 0..63 (pbr.slang's modelCols, never read by fsMain) carry the meshlet buffer bindless indices.
// g_frames is at binding 3 in both mesh shader and fsMain, and g_instances at binding 6.
struct MeshletPushConstants {
    u32 candidateCount = 0;
    u32 candidateBufferIndex = rhi::kInvalidBindlessIndex;            // task binding 3
    u32 visibleBufferIndex = rhi::kInvalidBindlessIndex;              // task binding 4
    u32 countBufferIndex = rhi::kInvalidBindlessIndex;                // task binding 6
    u32 meshletBufferIndex = rhi::kInvalidBindlessIndex;              // mesh binding 7
    u32 meshletVertIndexBufferIndex = rhi::kInvalidBindlessIndex;     // mesh binding 8
    u32 meshletTriWordBufferIndex = rhi::kInvalidBindlessIndex;       // mesh binding 9
    u32 meshletSourceVertexBufferIndex = rhi::kInvalidBindlessIndex;  // mesh binding 4
    u32 padHead[8] = {};
    u32 frameBufferIndex = rhi::kInvalidBindlessIndex;     // offset 64; mesh/fragment g_frames binding 3
    u32 materialBufferIndex = rhi::kInvalidBindlessIndex;  // offset 68 (fragment)
    u32 materialIndex = 0;
    u32 flags = 4u;
    u32 instanceBufferIndex = rhi::kInvalidBindlessIndex;  // offset 80; mesh g_instances binding 6
    u32 pad[11] = {};
};
static_assert(sizeof(MeshletPushConstants) == 128, "unexpected MeshletPushConstants size");

// Push constants for the fullscreen-triangle skybox pass (set 0, binding 2 + 1 + 3).
struct SkyboxPushConstants {
    u32 frameBufferIndex;
    u32 envCubeIndex;
    u32 samplerIndex;
    u32 pad = 0;
};
static_assert(sizeof(SkyboxPushConstants) == 16, "unexpected SkyboxPushConstants size");

// Push constants for the fullscreen-triangle tonemap pass (set 0, binding 0 + 1).
struct TonemapPushConstants {
    u32 hdrTextureIndex;
    u32 samplerIndex;
    f32 exposureEV;
    u32 tonemapOperator;  // 0 = ACES, 1 = Reinhard
};
static_assert(sizeof(TonemapPushConstants) == 16, "unexpected TonemapPushConstants size");

// Push constants for the load-time IBL generation passes.
struct IblPushConstants {
    u32 sourceIndex;  // 2D equirect texture or cube texture bindless index
    u32 samplerIndex;
    u32 face;         // 0..5 (face order +X, -X, +Y, -Y, +Z, -Z)
    u32 mode;         // 0 = uniform white, 1 = procedural sky, 2 = equirect texture
    f32 intensity;    // uniform white intensity / procedural sky brightness
    f32 roughness;    // GGX prefilter roughness
    u32 sampleCount;  // Monte Carlo sample count
    u32 pad = 0;
};
static_assert(sizeof(IblPushConstants) == 32, "unexpected IblPushConstants size");

// One HOST_VISIBLE/HOST_COHERENT storage buffer per frame slot, bump-allocated and reset when the
// slot's frame is known complete. Shader-visible structured data (frame constants and per-draw data)
// lives here; the bindless index of the active slot's buffer goes into push constants.
class FrameUploadRing {
public:
    explicit FrameUploadRing(rhi::Device& device, usize slotBytes = 4096);
    ~FrameUploadRing();

    // Resets the bump offset of the current frame slot. Call once per frame before recording, when
    // the device has completed the previous frame in this slot.
    void beginFrame();

    // Writes `sizeBytes` at a 16-byte aligned offset in the current slot's buffer. Returns the
    // bindless index of the buffer and its byte offset; nullptr/0 on failure.
    Result<std::pair<u32, usize>> write(const void* data, usize sizeBytes);

    void reset();

    FrameUploadRing(const FrameUploadRing&) = delete;
    FrameUploadRing& operator=(const FrameUploadRing&) = delete;

private:
    struct Slot {
        rhi::BufferHandle buffer;
        u32 bindlessIndex = rhi::kInvalidBindlessIndex;
        usize capacity = 0;
        usize offset = 0;
    };

    bool ensureSlot(Slot& slot, usize sizeBytes);

    AllocatorResource m_resource;
    rhi::Device& m_device;
    usize m_slotBytes;
    u32 m_currentSlot = 0;
    std::pmr::vector<Slot> m_slots;
};

}  // namespace spes::render
