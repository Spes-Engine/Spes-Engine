// Fullscreen-triangle tonemap pass: reads the linear HDR scene color and writes linear [0, 1] color
// to the sRGB swapchain backbuffer (the hardware performs sRGB encoding). Matches tonemapReference().

#include "tonemap_common.slang"

#ifndef SPES_METAL
struct FrameConstants {
    float4 viewProjCols[4];
    float4 invViewProjCols[4];
    float4 cameraPosition;
    float4 lightDirection;
    float4 lightColor;
    float4 renderParams;  // x = exposureEV, y = tonemapOperator (0 = ACES, 1 = Reinhard), w = shadow flags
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
    uint hdrTextureIndex;
    uint samplerIndex;
    float exposureEV;
    uint tonemapOperator;
};

[[vk::push_constant]] PushConstants g_pc;

#include "spes_bindless.slang"
#ifndef SPES_METAL
[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(1, 0)]] SamplerState g_samplers[];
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
float4 fsTonemap(VSOutput input) : SV_Target {
    float3 hdr = g_textures[NonUniformResourceIndex(g_pc.hdrTextureIndex)].SampleLevel(
                     g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)], input.uv, 0.0).rgb;
    return float4(applyTonemap(hdr, g_pc.exposureEV, g_pc.tonemapOperator), 1.0);
}
