// Samples a bindless texture at an explicit mip level so GPU tests can check generated mips.

struct PushConstants {
    uint textureIndex;
    uint samplerIndex;
    float lod;
    float uvScale;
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
};

[shader("vertex")]
VSOutput vsMain(uint vertexId : SV_VertexID) {
    static const float2 positions[3] = {float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0)};
    VSOutput output;
    output.position = float4(positions[vertexId], 0.0, 1.0);
    output.uv = (positions[vertexId] + 1.0) * 0.5;
    return output;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target {
    return g_textures[NonUniformResourceIndex(g_pc.textureIndex)].SampleLevel(
        g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)], input.uv * g_pc.uvScale, g_pc.lod);
}
