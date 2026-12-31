// Metal-only bindless resource table. Under -D SPES_METAL, Slang lowers [[vk::push_constant]]
// to [[buffer(0)]] and ParameterBlock<SpesBindless> to [[buffer(1)]] with an MSL argument buffer,
// replacing the unbounded Vulkan descriptor arrays declared by individual shaders.

#pragma once

#ifdef SPES_METAL

#define SPES_METAL_TEXTURES 64
#define SPES_METAL_SAMPLERS 16
#define SPES_METAL_CUBES 16
#define SPES_METAL_ARRAY_TEXTURES 16
#define SPES_METAL_BUFFERS 32

// Exact layouts of the shared structs used by the engine shaders.

struct FrameConstants {
    float4 viewProjCols[4];
    float4 invViewProjCols[4];
    float4 cameraPosition;
    float4 lightDirection;
    float4 lightColor;
    float4 renderParams;
    float4 cascadeViewProjCols[4][4];
    float4 cascadePlanes[2];
    float4 shadowParams;
    float4 cascadeTexelDepthScale;
    uint shadowArrayIndex;
    uint shadowSamplerIndex;
    uint cascadeCount;
    uint pad0;
    uint irradianceIndex;
    uint prefilteredIndex;
    uint brdfLutIndex;
    uint samplerIndex;
    uint skySamplerIndex;
    uint pad[3];
};

struct MaterialData {
    float4 baseColorFactor;
    float4 emissiveFactorStrength;
    uint baseColorTexture;
    uint metallicRoughnessTexture;
    uint normalTexture;
    uint occlusionTexture;
    uint emissiveTexture;
    uint pad[3];
    float4 params;
};

struct GpuInstance {
    float4 modelCols[4];
    float4 boundingSphere;
    uint meshIndex;
    uint materialIndex;
    uint flags;
    uint pad;
};

struct GpuMeshInfo {
    uint indexCount;
    uint firstIndex;
    int vertexOffset;
    uint pad;
};

struct GpuMeshletCandidate {
    float4 worldSphere;
    float4 worldCone;
    uint instanceIndex;
    uint meshletIndex;
    uint triangleCount;
    uint flatFirstIndex;
    int vertexOffset;
    uint pad0;
    uint pad1;
    uint pad2;
};

struct GpuMeshlet {
    uint vertexOffset;
    uint triangleOffset;
    uint vertexCount;
    uint triangleCount;
    float4 boundingSphere;
    float4 cone;
};

// Fixed field order; comments record the Vulkan set 0 binding each array replaces.
struct SpesBindless {
    Texture2D textures[SPES_METAL_TEXTURES];                                  // 0
    SamplerState samplers[SPES_METAL_SAMPLERS];                               // 1
    TextureCube cubes[SPES_METAL_CUBES];                                      // 2
    Texture2DArray shadowArrays[SPES_METAL_ARRAY_TEXTURES];                  // 5
    StructuredBuffer<FrameConstants> frames[SPES_METAL_BUFFERS];              // 3
    StructuredBuffer<GpuMeshletCandidate> candidates[SPES_METAL_BUFFERS];     // 3
    StructuredBuffer<MaterialData> materials[SPES_METAL_BUFFERS];             // 4
    ByteAddressBuffer sourceVerts[SPES_METAL_BUFFERS];                        // 4
    ByteAddressBuffer visibleRead[SPES_METAL_BUFFERS];                        // 4
    StructuredBuffer<GpuInstance> instances[SPES_METAL_BUFFERS];              // 6
    ByteAddressBuffer counts[SPES_METAL_BUFFERS];                             // 6
    RWByteAddressBuffer commands[SPES_METAL_BUFFERS];                         // 7
    StructuredBuffer<GpuMeshlet> meshlets[SPES_METAL_BUFFERS];                // 7
    RWByteAddressBuffer counters[SPES_METAL_BUFFERS];                         // 8
    StructuredBuffer<uint> meshletVertIndices[SPES_METAL_BUFFERS];            // 8
    StructuredBuffer<GpuMeshInfo> meshes[SPES_METAL_BUFFERS];                 // 9
    StructuredBuffer<uint> packedTris[SPES_METAL_BUFFERS];                    // 9
    RWByteAddressBuffer visible[SPES_METAL_BUFFERS];                          // 9
    RWStructuredBuffer<uint> rwValues[SPES_METAL_BUFFERS];                    // 6 (GPU tests)
};

// Explicit binding 1 keeps [[vk::push_constant]] at [[buffer(0)]] and the argument buffer at [[buffer(1)]].
ParameterBlock<SpesBindless> g_spesBindless;

#define g_textures g_spesBindless.textures
#define g_samplers g_spesBindless.samplers
#define g_cubes g_spesBindless.cubes
#define g_shadowArrays g_spesBindless.shadowArrays
#define g_frames g_spesBindless.frames
#define g_candidates g_spesBindless.candidates
#define g_materials g_spesBindless.materials
#define g_sourceVerts g_spesBindless.sourceVerts
#define g_visible g_spesBindless.visible
#define g_instances g_spesBindless.instances
#define g_counts g_spesBindless.counts
#define g_commands g_spesBindless.commands
#define g_meshlets g_spesBindless.meshlets
#define g_counters g_spesBindless.counters
#define g_meshletVertIndices g_spesBindless.meshletVertIndices
#define g_meshes g_spesBindless.meshes
#define g_packedTris g_spesBindless.packedTris
#define g_values g_spesBindless.rwValues

#endif // SPES_METAL
