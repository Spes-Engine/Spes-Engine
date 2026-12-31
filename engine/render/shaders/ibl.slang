// Load-time image-based lighting passes. All precomputation uses fullscreen-triangle fragment passes
// (no compute shaders in this release). Face order is +X, -X, +Y, -Y, +Z, -Z (Vulkan cube layer order).

static const float kPi = 3.14159265359f;

struct PushConstants {
    uint sourceIndex;
    uint samplerIndex;
    uint face;
    uint mode;          // 0 = uniform white, 1 = procedural sky, 2 = equirectangular HDR
    float intensity;
    float roughness;
    uint sampleCount;
    uint pad;
};

[[vk::push_constant]] PushConstants g_pc;

#include "spes_bindless.slang"
#ifndef SPES_METAL
[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(1, 0)]] SamplerState g_samplers[];
[[vk::binding(2, 0)]] TextureCube g_cubes[];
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

// Vulkan cube face selection: (u, v) = (sc * 0.5 + 0.5, tc * 0.5 + 0.5), with v = 0 at the top row.
float3 directionForFace(uint face, float2 uv) {
    float s = 2.0 * uv.x - 1.0;
    float t = 2.0 * uv.y - 1.0;
    if (face == 0u) return normalize(float3(1.0, -t, -s));   // +X
    if (face == 1u) return normalize(float3(-1.0, -t, s));   // -X
    if (face == 2u) return normalize(float3(s, 1.0, t));     // +Y
    if (face == 3u) return normalize(float3(s, -1.0, -t));   // -Y
    if (face == 4u) return normalize(float3(s, -t, 1.0));    // +Z
    return normalize(float3(-s, -t, -1.0));                  // -Z
}

float2 directionToEquirect(float3 d) {
    return float2(atan2(d.z, d.x) / (2.0 * kPi) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / kPi);
}

float3 proceduralSky(float3 d, float intensity) {
    float up = saturate(d.y);
    float3 horizon = float3(0.65, 0.72, 0.82);
    float3 zenith = float3(0.18, 0.36, 0.72);
    float3 ground = float3(0.22, 0.20, 0.18);
    float3 sky = lerp(horizon, zenith, pow(up, 0.55));
    float3 color = lerp(ground, sky, smoothstep(-0.06, 0.06, d.y));
    float3 sunDir = normalize(float3(0.45, 0.72, 0.52));
    color += float3(1.0, 0.95, 0.85) * (pow(saturate(dot(d, sunDir)), 512.0) * 8.0);
    return color * intensity;
}

float3 sampleSource(float3 direction, float lod) {
    SamplerState samp = g_samplers[NonUniformResourceIndex(g_pc.samplerIndex)];
    if (g_pc.mode == 2u) {
        return g_textures[NonUniformResourceIndex(g_pc.sourceIndex)].SampleLevel(
            samp, directionToEquirect(direction), lod).rgb;
    }
    return g_cubes[NonUniformResourceIndex(g_pc.sourceIndex)].SampleLevel(samp, direction, lod).rgb;
}

[shader("fragment")]
float4 fsSkyCube(VSOutput input) : SV_Target {
    float3 dir = directionForFace(g_pc.face, input.uv);
    float3 color = g_pc.mode == 0u
                       ? float3(g_pc.intensity, g_pc.intensity, g_pc.intensity)
                       : proceduralSky(dir, g_pc.intensity);
    return float4(color, 1.0);
}

[shader("fragment")]
float4 fsEquirectToCube(VSOutput input) : SV_Target {
    float3 dir = directionForFace(g_pc.face, input.uv);
    return float4(sampleSource(dir, 0.0) * g_pc.intensity, 1.0);
}

float2 hammersley(uint index, uint count) {
    uint bits = index;
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float2(float(index) / float(count), float(bits) * 2.3283064365386963e-10);
}

void tangentBasis(float3 normal, out float3 tangent, out float3 bitangent) {
    float3 up = abs(normal.y) < 0.999f ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    tangent = normalize(cross(up, normal));
    bitangent = cross(normal, tangent);
}

float3 cosineSample(float2 xi, float3 tangent, float3 bitangent, float3 normal) {
    float r = sqrt(xi.x);
    float phi = 2.0 * kPi * xi.y;
    return normalize(tangent * (r * cos(phi)) + bitangent * (r * sin(phi)) +
                     normal * sqrt(max(0.0, 1.0 - xi.x)));
}

[shader("fragment")]
float4 fsIrradiance(VSOutput input) : SV_Target {
    float3 normal = directionForFace(g_pc.face, input.uv);
    float3 tangent, bitangent;
    tangentBasis(normal, tangent, bitangent);
    float3 sum = float3(0.0, 0.0, 0.0);
    uint samples = g_pc.sampleCount;
    for (uint i = 0u; i < samples; ++i) {
        float3 dir = cosineSample(hammersley(i, samples), tangent, bitangent, normal);
        sum += sampleSource(dir, 0.0);
    }
    return float4(sum / float(samples), 1.0);
}

float distributionGGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(kPi * d * d, 1e-6);
}

float3 ggxSample(float2 xi, float roughness, float3 tangent, float3 bitangent, float3 normal) {
    float a = roughness * roughness;
    float phi = 2.0 * kPi * xi.x;
    float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (a * a - 1.0) * xi.y));
    float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
    return normalize(tangent * (sinTheta * cos(phi)) + bitangent * (sinTheta * sin(phi)) +
                     normal * cosTheta);
}

[shader("fragment")]
float4 fsPrefilter(VSOutput input) : SV_Target {
    float3 normal = directionForFace(g_pc.face, input.uv);
    float3 tangent, bitangent;
    tangentBasis(normal, tangent, bitangent);
    float3 viewDir = normal;
    float3 sum = float3(0.0, 0.0, 0.0);
    float weightSum = 0.0;
    uint samples = g_pc.sampleCount;
    for (uint i = 0u; i < samples; ++i) {
        float3 halfVec = ggxSample(hammersley(i, samples), g_pc.roughness, tangent, bitangent, normal);
        float3 lightDir = normalize(reflect(-viewDir, halfVec));
        float NdotL = saturate(dot(normal, lightDir));
        if (NdotL > 0.0) {
            float weight = distributionGGX(saturate(dot(normal, halfVec)), g_pc.roughness) * NdotL;
            sum += sampleSource(lightDir, 0.0) * weight;
            weightSum += weight;
        }
    }
    return float4(weightSum > 0.0 ? sum / weightSum : float3(0.0, 0.0, 0.0), 1.0);
}

float smithGGX(float NdotX, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotX / (NdotX * (1.0 - k) + k);
}

float smithVisibility(float NdotV, float NdotL, float roughness) {
    return smithGGX(NdotV, roughness) * smithGGX(NdotL, roughness);
}

// Environment-independent split-sum scale (R) and bias (G) over (NdotV, roughness).
[shader("fragment")]
float4 fsBrdfLut(VSOutput input) : SV_Target {
    float NdotV = clamp(input.uv.x, 1e-4, 1.0);
    float roughness = clamp(input.uv.y, 1e-4, 1.0);
    float3 normal = float3(0.0, 0.0, 1.0);
    float3 viewDir = float3(sqrt(max(0.0, 1.0 - NdotV * NdotV)), 0.0, NdotV);
    float3 tangent = float3(1.0, 0.0, 0.0);
    float3 bitangent = float3(0.0, 1.0, 0.0);
    float scaleSum = 0.0;
    float biasSum = 0.0;
    uint samples = g_pc.sampleCount;
    for (uint i = 0u; i < samples; ++i) {
        float3 halfVec = ggxSample(hammersley(i, samples), roughness, tangent, bitangent, normal);
        float3 lightDir = normalize(reflect(-viewDir, halfVec));
        float NdotL = saturate(lightDir.z);
        float NdotH = saturate(halfVec.z);
        float VdotH = saturate(dot(viewDir, halfVec));
        if (NdotL > 0.0) {
            float Vis = smithVisibility(NdotV, NdotL, roughness) * VdotH / max(NdotH * NdotV, 1e-5);
            float fresnel = pow(1.0 - VdotH, 5.0);
            scaleSum += (1.0 - fresnel) * Vis;
            biasSum += fresnel * Vis;
        }
    }
    return float4(scaleSum / float(samples), biasSum / float(samples), 0.0, 1.0);
}
