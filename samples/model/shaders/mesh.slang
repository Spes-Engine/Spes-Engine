// Textured, directionally lit mesh shader. Bindless resources come from set 0 (see docs/rhi.md);
// per-draw data fits in the 128-byte push constant block. Shared with samples/cube.

struct PushConstants {
    float4x4 mvp;
    float4 rot0;  // rows of the model rotation (for transforming the normal)
    float4 rot1;
    float4 rot2;
    uint textureIndex;
    uint samplerIndex;
    uint pad0;
    uint pad1;
};

[[vk::push_constant]] PushConstants g_pc;

#include "../../../engine/render/shaders/spes_bindless.slang"
#ifndef SPES_METAL
[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(1, 0)]] SamplerState g_samplers[];
#endif

struct VSOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float3 normal : TEXCOORD1;
};

[shader("vertex")]
VSOutput vsMain(float3 position : POSITION0, float3 normal : NORMAL0, float2 uv : TEXCOORD0) {
    VSOutput output;
    output.position = mul(g_pc.mvp, float4(position, 1.0));
    output.uv = uv;
    output.normal = float3(dot(g_pc.rot0.xyz, normal), dot(g_pc.rot1.xyz, normal),
                           dot(g_pc.rot2.xyz, normal));
    return output;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target {
    const uint textureIndex = NonUniformResourceIndex(g_pc.textureIndex);
    const uint samplerIndex = NonUniformResourceIndex(g_pc.samplerIndex);
    const float3 albedo = g_textures[textureIndex].Sample(g_samplers[samplerIndex], input.uv).rgb;

    const float3 normal = normalize(input.normal);
    const float3 lightDir = normalize(float3(0.4, 0.8, 0.5));  // world space, toward the light
    const float diffuse = max(dot(normal, lightDir), 0.0);
    return float4(albedo * (0.2 + 0.8 * diffuse), 1.0);
}
