// Test helper: samples a bindless cube texture along a given direction, so GPU tests can read back
// individual directions from a converted environment cube without extending the RHI copy API.

struct PushConstants {
    float4 direction;  // xyz = sampling direction
    uint cubeIndex;
    uint samplerIndex;
    uint pad[2];
};

[[vk::push_constant]] PushConstants g_pc;

#include "../../../engine/render/shaders/spes_bindless.slang"
#ifndef SPES_METAL
[[vk::binding(1, 0)]] SamplerState g_samplers[];
[[vk::binding(2, 0)]] TextureCube g_cubes[];
#endif

struct VSOutput {
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vsFullscreen(uint vertexId : SV_VertexID) {
    static const float2 positions[3] = {float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0)};
    VSOutput output;
    output.position = float4(positions[vertexId], 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fsSampleDirection(VSOutput input) : SV_Target {
    return g_cubes[NonUniformResourceIndex(g_pc.cubeIndex)].SampleLevel(
        g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)], normalize(g_pc.direction.xyz), 0.0);
}
