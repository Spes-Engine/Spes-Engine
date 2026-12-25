// Fullscreen-triangle tonemap pass: reads the linear HDR scene color and writes linear [0, 1] color
// to the sRGB swapchain backbuffer (the hardware performs sRGB encoding). Matches tonemapReference().

struct FrameConstants {
    float4 viewProjCols[4];
    float4 invViewProjCols[4];
    float4 cameraPosition;
    float4 lightDirection;
    float4 lightColor;
    float4 renderParams;  // x = exposureEV, y = tonemapOperator (0 = ACES, 1 = Reinhard)
    uint irradianceIndex;
    uint prefilteredIndex;
    uint brdfLutIndex;
    uint samplerIndex;
    uint skySamplerIndex;
    uint pad[3];
};

struct PushConstants {
    uint hdrTextureIndex;
    uint samplerIndex;
    float exposureEV;
    uint tonemapOperator;
};

[[vk::push_constant]] PushConstants g_pc;

[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(1, 0)]] SamplerState g_samplers[];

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
    float3 x = max(hdr * pow(2.0, g_pc.exposureEV), float3(0.0, 0.0, 0.0));
    float3 color;
    if (g_pc.tonemapOperator == 1u) {
        color = x / (float3(1.0, 1.0, 1.0) + x);
    } else {
        float3 a = x * (2.51 * x + float3(0.03, 0.03, 0.03));
        float3 b = x * (2.43 * x + float3(0.59, 0.59, 0.59)) + float3(0.14, 0.14, 0.14);
        color = clamp(a / b, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
    }
    return float4(color, 1.0);
}
