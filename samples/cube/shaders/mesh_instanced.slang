// Instanced textured, directionally lit cube shader for GPU frustum culling. Reads the model matrix
// from the GPU instance buffer at SV_VulkanInstanceID (SPIR-V InstanceIndex, which includes the
// indirect command's firstInstance); bindless resources come from set 0 (see docs/rhi.md).

#ifndef SPES_METAL
struct GpuInstance {
    float4 modelCols[4];
    float4 boundingSphere;  // xyz = world-space center, w = radius
    uint meshIndex;
    uint materialIndex;
    uint flags;
    uint pad;
};
#endif

struct PushConstants {
    float4 viewProjCols[4];
    uint textureIndex;
    uint samplerIndex;
    uint instanceBufferIndex;
};

[[vk::push_constant]] PushConstants g_pc;

#include "../../../engine/render/shaders/spes_bindless.slang"
#ifndef SPES_METAL
[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(1, 0)]] SamplerState g_samplers[];
[[vk::binding(6, 0)]] StructuredBuffer<GpuInstance> g_instances[];
#endif

struct VSOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float3 normal : TEXCOORD1;
};

// Column-vector transform matching the CPU Mat4 * Vec4 convention: result = sum(col[i] * v[i]).
float4 mulCols(float4 c0, float4 c1, float4 c2, float4 c3, float4 v) {
    return c0 * v.x + c1 * v.y + c2 * v.z + c3 * v.w;
}

[shader("vertex")] VSOutput vsMain(float3 position : POSITION0, float3 normal : NORMAL0,
                                   float2 uv : TEXCOORD0, uint instanceId : SV_VulkanInstanceID) {
    GpuInstance inst = g_instances[NonUniformResourceIndex(g_pc.instanceBufferIndex)][instanceId];
    float4 world = mulCols(inst.modelCols[0], inst.modelCols[1], inst.modelCols[2], inst.modelCols[3],
                           float4(position, 1.0));
    VSOutput output;
    output.position = mulCols(g_pc.viewProjCols[0], g_pc.viewProjCols[1], g_pc.viewProjCols[2],
                              g_pc.viewProjCols[3], world);
    output.uv = uv;
    float4 n = mulCols(inst.modelCols[0], inst.modelCols[1], inst.modelCols[2], inst.modelCols[3],
                       float4(normal, 0.0));
    output.normal = normalize(n.xyz);
    return output;
}

    [shader("fragment")] float4 fsMain(VSOutput input)
    : SV_Target {
    const uint textureIndex = NonUniformResourceIndex(g_pc.textureIndex);
    const uint samplerIndex = NonUniformResourceIndex(g_pc.samplerIndex);
    const float3 albedo = g_textures[textureIndex].Sample(g_samplers[samplerIndex], input.uv).rgb;

    const float3 normal = normalize(input.normal);
    const float3 lightDir = normalize(float3(0.4, 0.8, 0.5));  // world space, toward the light
    const float diffuse = max(dot(normal, lightDir), 0.0);
    return float4(albedo * (0.2 + 0.8 * diffuse), 1.0);
}
