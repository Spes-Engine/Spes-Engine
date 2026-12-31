// Dear ImGui overlay shader: clip-space vertices from ImDrawData, one bindless font/viewport texture
// per draw command, vertex color multiplied by the sampled texel. No ImGui Vulkan backend involved.

struct PushConstants {
    uint textureIndex;
    uint samplerIndex;
    float2 displaySize;
};

[[vk::push_constant]] PushConstants g_pc;

#include "../../render/shaders/spes_bindless.slang"
#ifndef SPES_METAL
[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(1, 0)]] SamplerState g_samplers[];
#endif

struct VSOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

[shader("vertex")]
VSOutput vsMain(float2 pos : POSITION0, float2 uv : TEXCOORD0, float4 color : COLOR0) {
    VSOutput output;
    // ImGui vertices are in pixel coordinates (origin top-left); Vulkan NDC has y down with
    // (-1, -1) at the top-left, so map pixels straight to clip space.
    const float2 ndc = pos / g_pc.displaySize * 2.0 - 1.0;
    output.position = float4(ndc, 0.0, 1.0);
    output.uv = uv;
    output.color = color;
    return output;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target {
    float4 texel = g_textures[NonUniformResourceIndex(g_pc.textureIndex)].SampleLevel(
        g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)], input.uv, 0.0);
    return texel * input.color;
}
