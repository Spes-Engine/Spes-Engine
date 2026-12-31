// Fullscreen-triangle skybox pass: reconstructs a view ray from the inverse view-projection matrix
// and samples the environment cube (linear HDR). Drawn first with depth test and write disabled.

#ifndef SPES_METAL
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
#endif

struct PushConstants {
    uint frameBufferIndex;
    uint envCubeIndex;
    uint samplerIndex;
    uint pad;
};

[[vk::push_constant]] PushConstants g_pc;

#include "spes_bindless.slang"
#ifndef SPES_METAL
[[vk::binding(1, 0)]] SamplerState g_samplers[];
[[vk::binding(2, 0)]] TextureCube g_cubes[];
[[vk::binding(3, 0)]] StructuredBuffer<FrameConstants> g_frames[];
#endif

struct VSOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOutput vsFullscreen(uint vertexId : SV_VertexID) {
    static const float2 positions[3] = {float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0)};
    VSOutput output;
    output.position = float4(positions[vertexId], 0.0, 1.0);
    output.uv = (positions[vertexId] + 1.0) * 0.5;
    return output;
}

[shader("fragment")]
float4 fsSkybox(VSOutput input) : SV_Target {
    FrameConstants frame = g_frames[NonUniformResourceIndex(g_pc.frameBufferIndex)][0];
    float4x4 invViewProj = transpose(float4x4(frame.invViewProjCols[0], frame.invViewProjCols[1],
                                              frame.invViewProjCols[2], frame.invViewProjCols[3]));
    float2 ndc = 2.0 * input.uv - 1.0;
    float4 farPoint = mul(invViewProj, float4(ndc, 0.0, 1.0));  // reverse-Z: z_ndc = 0 is far
    float3 direction = normalize(farPoint.xyz / farPoint.w - frame.cameraPosition.xyz);
    return float4(g_cubes[NonUniformResourceIndex(g_pc.envCubeIndex)].SampleLevel(
                      g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)], direction, 0.0).rgb *
                      frame.cameraPosition.w,
                  1.0);
}
