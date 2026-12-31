// Bloom (soft-knee threshold, 13-tap dual-filter downsample, 3x3 tent upsample) and the HDR
// composite/tonemap pass. All bloom work is in linear HDR on RGBA16Float fragment targets.

#include "tonemap_common.slang"

struct PushConstants {
    uint sourceIndex;
    uint upperIndex;
    uint samplerIndex;
    float threshold;
    float knee;
    float intensity;
    float texelX;
    float texelY;
    float exposureEV;
    uint tonemapOperator;
    uint pad[2];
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

float3 sampleSrc(uint index, SamplerState samp, float2 uv) {
    return g_textures[NonUniformResourceIndex(index)].SampleLevel(samp, uv, 0.0).rgb;
}

// Soft-knee weight matching bloomThresholdWeight() in engine/render/src/bloom.cpp.
float softKneeWeight(float3 c, float threshold, float knee) {
    float br = max(c.r, max(c.g, c.b));
    if (br <= 0.0) {
        return 0.0;
    }
    if (knee <= 0.0) {
        return br > threshold ? 1.0 : 0.0;
    }
    if (br >= threshold + knee) {
        return 1.0;
    }
    float soft = clamp(br - threshold + knee, 0.0, 2.0 * knee);
    float kneeWeight = soft * soft / (4.0 * knee);
    return min(max(kneeWeight, br - threshold) / br, 1.0);
}

// 13-tap downsample (Jimenez-style dual filter): center + 4 bilinear neighbors + 4 edges + 4 corners.
float3 downsample13(uint index, SamplerState samp, float2 uv, float2 texel) {
    float3 center = sampleSrc(index, samp, uv) * 4.0;
    float3 cardinal = (sampleSrc(index, samp, uv + texel * float2(-1.0, -1.0)) +
                       sampleSrc(index, samp, uv + texel * float2(1.0, -1.0)) +
                       sampleSrc(index, samp, uv + texel * float2(-1.0, 1.0)) +
                       sampleSrc(index, samp, uv + texel * float2(1.0, 1.0))) * 2.0;
    float3 edges = sampleSrc(index, samp, uv + texel * float2(-2.0, 0.0)) +
                   sampleSrc(index, samp, uv + texel * float2(0.0, -2.0)) +
                   sampleSrc(index, samp, uv + texel * float2(2.0, 0.0)) +
                   sampleSrc(index, samp, uv + texel * float2(0.0, 2.0));
    float3 corners = (sampleSrc(index, samp, uv + texel * float2(-2.0, -2.0)) +
                      sampleSrc(index, samp, uv + texel * float2(2.0, -2.0)) +
                      sampleSrc(index, samp, uv + texel * float2(-2.0, 2.0)) +
                      sampleSrc(index, samp, uv + texel * float2(2.0, 2.0))) * 0.5;
    return (center + cardinal + edges + corners) / 18.0;
}

[shader("fragment")]
float4 fsPrefilter(VSOutput input) : SV_Target {
    SamplerState samp = g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)];
    float3 c = downsample13(g_pc.sourceIndex, samp, input.uv, float2(g_pc.texelX, g_pc.texelY));
    return float4(c * softKneeWeight(c, g_pc.threshold, g_pc.knee), 1.0);
}

[shader("fragment")]
float4 fsDownsample(VSOutput input) : SV_Target {
    SamplerState samp = g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)];
    return float4(downsample13(g_pc.sourceIndex, samp, input.uv,
                               float2(g_pc.texelX, g_pc.texelY)), 1.0);
}

float3 tent3x3(uint index, SamplerState samp, float2 uv, float2 texel) {
    float3 sum = sampleSrc(index, samp, uv) * 4.0;
    sum += (sampleSrc(index, samp, uv + float2(-texel.x, 0.0)) +
            sampleSrc(index, samp, uv + float2(texel.x, 0.0)) +
            sampleSrc(index, samp, uv + float2(0.0, -texel.y)) +
            sampleSrc(index, samp, uv + float2(0.0, texel.y))) * 2.0;
    sum += sampleSrc(index, samp, uv + float2(-texel.x, -texel.y)) +
           sampleSrc(index, samp, uv + float2(texel.x, -texel.y)) +
           sampleSrc(index, samp, uv + float2(-texel.x, texel.y)) +
           sampleSrc(index, samp, uv + float2(texel.x, texel.y));
    return sum / 16.0;
}

[shader("fragment")]
float4 fsUpsample(VSOutput input) : SV_Target {
    SamplerState samp = g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)];
    float2 texel = float2(g_pc.texelX, g_pc.texelY);
    float3 result = tent3x3(g_pc.sourceIndex, samp, input.uv, texel);
    if (g_pc.upperIndex != 0xFFFFFFFFu) {
        result = (result + tent3x3(g_pc.upperIndex, samp, input.uv, texel)) * 0.5;
    }
    return float4(result, 1.0);
}

[shader("fragment")]
float4 fsComposite(VSOutput input) : SV_Target {
    SamplerState samp = g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)];
    float3 hdr = sampleSrc(g_pc.sourceIndex, samp, input.uv);
    float3 bloom = sampleSrc(g_pc.upperIndex, samp, input.uv);
    // intensity 0 leaves hdr unchanged (no visible bloom).
    hdr += bloom * max(g_pc.intensity, 0.0);
    return float4(applyTonemap(hdr, g_pc.exposureEV, g_pc.tonemapOperator), 1.0);
}
