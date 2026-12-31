// FXAA 3.11-style luma edge detection and directional search on the tonemapped LDR image.
// Flat regions return the center pixel unchanged; detected edges blend toward the searched endpoints.

struct PushConstants {
    uint ldrIndex;
    uint samplerIndex;
    uint enabled;
    uint pad0;
    float texelX;
    float texelY;
    float quality;
    uint pad1;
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

float luma(float3 c) {
    return dot(c, float3(0.299, 0.587, 0.114));
}

float3 fetch(SamplerState samp, float2 uv) {
    return g_textures[NonUniformResourceIndex(g_pc.ldrIndex)].SampleLevel(samp, uv, 0.0).rgb;
}

[shader("fragment")]
float4 fsFxaa(VSOutput input) : SV_Target {
    SamplerState samp = g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)];
    float2 texel = float2(g_pc.texelX, g_pc.texelY);
    float3 center = fetch(samp, input.uv);
    if (g_pc.enabled == 0u) {
        return float4(center, 1.0);  // plain copy when FXAA is disabled
    }
    float lumaM = luma(center);
    float lumaNW = luma(fetch(samp, input.uv + float2(-texel.x, -texel.y)));
    float lumaNE = luma(fetch(samp, input.uv + float2(texel.x, -texel.y)));
    float lumaSW = luma(fetch(samp, input.uv + float2(-texel.x, texel.y)));
    float lumaSE = luma(fetch(samp, input.uv + float2(texel.x, texel.y)));

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    float range = lumaMax - lumaMin;

    // Quality scales the edge detection threshold and the maximum search span.
    float q = clamp(g_pc.quality, 0.0, 1.0);
    float minThreshold = lerp(0.125, 0.0312, q);
    float relativeThreshold = lerp(0.25, 0.125, q);
    int maxSpan = int(lerp(3.0, 8.0, q) + 0.5);
    if (range < max(minThreshold, lumaMax * relativeThreshold)) {
        return float4(center, 1.0);  // flat region: unchanged
    }

    // Choose the direction perpendicular to the dominant edge orientation.
    bool verticalEdge = abs((lumaNW + lumaSW) - (lumaNE + lumaSE)) >=
                        abs((lumaNW + lumaNE) - (lumaSW + lumaSE));
    float2 step = verticalEdge ? float2(texel.x, 0.0) : float2(0.0, texel.y);

    float3 rgbA = center;
    float3 rgbB = center;
    for (int i = 1; i <= 8; ++i) {
        if (i > maxSpan) {
            break;
        }
        float2 offset = step * float(i);
        float3 a = fetch(samp, input.uv - offset);
        if (abs(luma(a) - lumaM) > 0.5 * range) {
            rgbA = a;
            break;
        }
        float3 b = fetch(samp, input.uv + offset);
        if (abs(luma(b) - lumaM) > 0.5 * range) {
            rgbB = b;
            break;
        }
    }

    float3 average = (rgbA + rgbB) * 0.5;
    float spanContrast = abs(luma(rgbA) - luma(rgbB));
    float blend = clamp(0.25 + 0.5 * (1.0 - spanContrast / max(range, 1e-4)), 0.25, 0.75);
    return float4(lerp(center, average, blend), 1.0);
}
