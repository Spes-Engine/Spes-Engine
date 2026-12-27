// Dear ImGui overlay shader: clip-space vertices from ImDrawData, one bindless font/viewport texture
// per draw command, vertex color multiplied by the sampled texel. No ImGui Vulkan backend involved.

struct PushConstants {
    uint textureIndex;
    uint samplerIndex;
    uint pad0;
    uint pad1;
};

[[vk::push_constant]] PushConstants g_pc;

[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(1, 0)]] SamplerState g_samplers[];

struct VSOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

[shader("vertex")]
VSOutput vsMain(float2 pos : POSITION0, float2 uv : TEXCOORD0, float4 color : COLOR0) {
    VSOutput output;
    output.position = float4(pos, 0.0, 1.0);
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
