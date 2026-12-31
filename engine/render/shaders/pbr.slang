// glTF 2.0 metallic-roughness PBR shader: Cook-Torrance GGX + height-correlated Smith visibility +
// Schlick Fresnel + Lambert diffuse, one directional light plus image-based lighting.
// All lighting is linear HDR; tonemapping and sRGB encoding happen in the tonemap pass.

static const float kPi = 3.14159265359f;
static const uint kInvalidIndex = 0xFFFFFFFFu;

#ifndef SPES_METAL
struct FrameConstants {
    float4 viewProjCols[4];
    float4 invViewProjCols[4];
    float4 cameraPosition;  // xyz = camera, w = environmentIntensity
    float4 lightDirection;  // xyz = direction toward the light, w = lightIntensity
    float4 lightColor;      // rgb = linear light color, w = shadowFactor (computed below)
    float4 renderParams;    // x = exposureEV, y = tonemapOperator, z = prefilteredMipCount, w = shadow flags
    float4 cascadeViewProjCols[4][4];  // light-space view-projection matrices, in columns
    float4
        cascadePlanes[2];  // [0] = (near, s1, s2, s3), [1] = (shadowDistance, mapSize, depthBias, slopeBias)
    float4 shadowParams;   // x = normalBias, y = blendFraction
    float4 cascadeTexelDepthScale;  // reverse-Z depth change across one shadow texel per cascade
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

#ifndef SPES_METAL
struct MaterialData {
    float4 baseColorFactor;         // rgb = linear base color, a = alphaCutoff
    float4 emissiveFactorStrength;  // rgb = linear emissive, a = occlusionStrength
    uint baseColorTexture;
    uint metallicRoughnessTexture;
    uint normalTexture;
    uint occlusionTexture;
    uint emissiveTexture;
    uint pad[3];
    float4 params;  // x = metallicFactor, y = roughnessFactor, z = normalScale, w = samplerIndex
};
#endif

// GPU instance layout (std430, 96 bytes), matching GpuInstance in spes/render/gpu_instances.h.
#ifndef SPES_METAL
struct GpuInstance {
    float4 modelCols[4];
    float4 boundingSphere;  // xyz = world-space center, w = radius
    uint meshIndex;
    uint materialIndex;
    uint flags;
    uint pad;
};
#endif

struct PushConstants {
    float4 modelCols[4];
    uint frameBufferIndex;
    uint materialBufferIndex;
    uint materialIndex;
    uint flags;  // bit 0 = alphaMask, bit 1 = doubleSided, bit 2 = instanced (GPU culling)
    uint instanceBufferIndex;
    uint pad[3];
};

[[vk::push_constant]] PushConstants g_pc;

#include "spes_bindless.slang"
#ifndef SPES_METAL
[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(1, 0)]] SamplerState g_samplers[];
[[vk::binding(2, 0)]] TextureCube g_cubes[];
[[vk::binding(3, 0)]] StructuredBuffer<FrameConstants> g_frames[];
[[vk::binding(4, 0)]] StructuredBuffer<MaterialData> g_materials[];
[[vk::binding(5, 0)]] Texture2DArray g_shadowArrays[];
[[vk::binding(6, 0)]] StructuredBuffer<GpuInstance> g_instances[];
#endif

struct VSOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 tangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
    nointerpolation uint materialIndex : TEXCOORD4;
    nointerpolation uint flags : TEXCOORD5;
};

// Column-vector transform matching the CPU Mat4 * Vec4 convention: result = sum(col[i] * v[i]).
float4 mulCols(float4 c0, float4 c1, float4 c2, float4 c3, float4 v) {
    return c0 * v.x + c1 * v.y + c2 * v.z + c3 * v.w;
}

[shader("vertex")] VSOutput vsMain(float3 position : POSITION0, float3 normal : NORMAL0,
                                   float2 uv : TEXCOORD0, float4 tangent : TANGENT0,
                                   uint instanceId : SV_VulkanInstanceID) {
    uint frameIndex = NonUniformResourceIndex(g_pc.frameBufferIndex);
    FrameConstants frame = g_frames[frameIndex][0];
    bool instanced = (g_pc.flags & 4u) != 0u;
    // SV_VulkanInstanceID is SPIR-V InstanceIndex, which includes firstInstance from the indirect
    // command (unlike SV_InstanceID, which subtracts BaseInstance).
    GpuInstance inst = {};
    if (instanced) {
        inst = g_instances[NonUniformResourceIndex(g_pc.instanceBufferIndex)][instanceId];
    }
    float4 c0 = instanced ? inst.modelCols[0] : g_pc.modelCols[0];
    float4 c1 = instanced ? inst.modelCols[1] : g_pc.modelCols[1];
    float4 c2 = instanced ? inst.modelCols[2] : g_pc.modelCols[2];
    float4 c3 = instanced ? inst.modelCols[3] : g_pc.modelCols[3];
    float4 world = mulCols(c0, c1, c2, c3, float4(position, 1.0));
    VSOutput output;
    output.position = mulCols(frame.viewProjCols[0], frame.viewProjCols[1], frame.viewProjCols[2],
                              frame.viewProjCols[3], world);
    output.worldPosition = world.xyz;
    float4 n = mulCols(c0, c1, c2, c3, float4(normal, 0.0));
    output.normal = normalize(n.xyz);
    float4 tg = mulCols(c0, c1, c2, c3, float4(tangent.xyz, 0.0));
    output.tangent = float4(normalize(tg.xyz), tangent.w);
    output.uv = uv;
    output.materialIndex = instanced ? inst.materialIndex : g_pc.materialIndex;
    output.flags = instanced ? inst.flags : g_pc.flags;
    return output;
}

float distributionGGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(kPi * d * d, 1e-6);
}

float visibilitySmithCorrelated(float NdotV, float NdotL, float roughness) {
    float a2 = roughness * roughness * roughness * roughness;
    float ggxV = NdotL * sqrt(NdotV * NdotV * (1.0 - a2) + a2);
    float ggxL = NdotV * sqrt(NdotL * NdotL * (1.0 - a2) + a2);
    return 0.5 / max(ggxV + ggxL, 1e-5);
}

float3 fresnelSchlick(float cosTheta, float3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

float3 sampleTexture(uint index, SamplerState samp, float2 uv) {
    if (index == kInvalidIndex) {
        return float4(1.0, 1.0, 1.0, 1.0).rgb;
    }
    return g_textures[NonUniformResourceIndex(index)].Sample(samp, uv).rgb;
}

// Reverse-Z shadow convention (see engine/render/include/spes/render/shadows.h):
// depth 1 = near (closest to the light), 0 = far, compare GreaterEqual. An occluder closer to the
// light than the receiver has a LARGER stored depth, so the receiver is lit when
// receiverDepth + bias >= storedDepth. Bias is added to the receiver's depth; the normal offset
// moves the lookup position along the normal toward the light before projection.
float sampleShadowCascade(FrameConstants frame, uint cascade, float3 worldPos, float3 normal, float NdotL) {
    float3 offsetPos = worldPos + normal * (frame.shadowParams.x * (1.0 - NdotL));
    float4 lightClip = mulCols(frame.cascadeViewProjCols[cascade][0], frame.cascadeViewProjCols[cascade][1],
                               frame.cascadeViewProjCols[cascade][2], frame.cascadeViewProjCols[cascade][3],
                               float4(offsetPos, 1.0));
    float3 lightNdc = lightClip.xyz / lightClip.w;  // w = 1 for the orthographic cascade projection
    float2 uv = lightNdc.xy * 0.5 + 0.5;            // Vulkan NDC Y-down matches image UV Y-down
    if (uv.x < 0.001 || uv.x > 0.999 || uv.y < 0.001 || uv.y > 0.999) {
        return 1.0;  // outside the cascade: no shadow
    }
    float receiverDepth = lightNdc.z;
    if (receiverDepth <= 0.0 || receiverDepth > 1.0) {
        return 1.0;
    }
    float slope = sqrt(max(1.0 - NdotL * NdotL, 0.0)) / max(NdotL, 0.1);
    // PCF taps offset by one texel comparison position, so the bias must cover the receiver's
    // light-space depth change across a texel in addition to the constant/slope bias knobs.
    float bias =
        frame.cascadePlanes[1].z + (frame.cascadePlanes[1].w + frame.cascadeTexelDepthScale[cascade]) * slope;
    float texel = 1.0 / max(frame.cascadePlanes[1].y, 1.0);
    Texture2DArray shadowMap = g_shadowArrays[NonUniformResourceIndex(frame.shadowArrayIndex)];
    SamplerState shadowSamp = g_samplers[NonUniformResourceIndex(frame.shadowSamplerIndex)];
    float lit = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            float2 tap = uv + float2(float(x), float(y)) * texel;
            float stored = shadowMap.SampleLevel(shadowSamp, float3(tap, float(cascade)), 0.0).r;
            lit += (receiverDepth + bias >= stored) ? 1.0 : 0.0;
        }
    }
    return lit / 9.0;
}

// viewDepth is distance along the camera's -Z axis: row 3 of viewProj dotted with (worldPos, 1).
uint selectShadowCascade(FrameConstants frame, float viewDepth, out float nextWeight) {
    nextWeight = 0.0;
    uint cascade = 0;
    for (uint i = 0u; i < frame.cascadeCount && i < 4u; ++i) {
        if (viewDepth >= frame.cascadePlanes[0][i]) {
            cascade = i;
        }
    }
    if (cascade + 1u < frame.cascadeCount && cascade < 3u) {
        float nearSplit = frame.cascadePlanes[0][cascade];
        float farSplit = frame.cascadePlanes[0][cascade + 1u];
        float bandStart = farSplit - (farSplit - nearSplit) * frame.shadowParams.y;
        nextWeight = saturate((viewDepth - bandStart) / max(farSplit - bandStart, 1e-3));
    }
    return cascade;
}

[shader("fragment")] float4 fsMain(VSOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target {
    FrameConstants frame = g_frames[NonUniformResourceIndex(g_pc.frameBufferIndex)][0];
    MaterialData mat = g_materials[NonUniformResourceIndex(g_pc.materialBufferIndex)][input.materialIndex];
    SamplerState samp = g_samplers[NonUniformResourceIndex(asuint(mat.params.w))];
    SamplerState envSamp = g_samplers[NonUniformResourceIndex(frame.skySamplerIndex)];

    float4 baseSample = float4(1.0, 1.0, 1.0, 1.0);
    if (mat.baseColorTexture != kInvalidIndex) {
        baseSample = g_textures[NonUniformResourceIndex(mat.baseColorTexture)].Sample(samp, input.uv);
    }
    float4 baseColor = baseSample * mat.baseColorFactor;
    if ((input.flags & 1u) != 0u && baseColor.a < mat.baseColorFactor.a) {
        discard;
    }

    float3 geometricNormal = normalize(input.normal);
    if ((input.flags & 2u) != 0u && !isFrontFace) {
        geometricNormal = -geometricNormal;
    }
    float3 T = normalize(input.tangent.xyz - geometricNormal * dot(geometricNormal, input.tangent.xyz));
    float3 B = cross(geometricNormal, T) * input.tangent.w;
    float3 normal = geometricNormal;
    if (mat.normalTexture != kInvalidIndex) {
        float3 tangentNormal = sampleTexture(mat.normalTexture, samp, input.uv) * 2.0 - 1.0;
        tangentNormal.xy *= mat.params.z;
        normal = normalize(T * tangentNormal.x + B * tangentNormal.y + geometricNormal * tangentNormal.z);
    }

    float2 metallicRoughness = float2(mat.params.x, mat.params.y);
    if (mat.metallicRoughnessTexture != kInvalidIndex) {
        float3 mr = sampleTexture(mat.metallicRoughnessTexture, samp, input.uv);
        metallicRoughness *= float2(mr.b, mr.g);
    }
    float metallic = saturate(metallicRoughness.x);
    float roughness = clamp(metallicRoughness.y, 0.045, 1.0);

    float occlusion = 1.0;
    if (mat.occlusionTexture != kInvalidIndex) {
        float texOcclusion = sampleTexture(mat.occlusionTexture, samp, input.uv).r;
        occlusion = lerp(1.0, texOcclusion, mat.emissiveFactorStrength.a);
    }

    float3 emissive = mat.emissiveFactorStrength.rgb;
    if (mat.emissiveTexture != kInvalidIndex) {
        emissive *= sampleTexture(mat.emissiveTexture, samp, input.uv);
    }

    float3 V = normalize(frame.cameraPosition.xyz - input.worldPosition);
    float3 L = normalize(frame.lightDirection.xyz);
    float3 H = normalize(V + L);
    float NdotV = max(dot(normal, V), 1e-4);
    float NdotL = saturate(dot(normal, L));
    float NdotH = saturate(dot(normal, H));
    float VdotH = saturate(dot(V, H));

    // Row 3 of viewProj is (0, 0, 0, -1) in view space for perspectiveReverseZ, so its dot product
    // with (worldPos, 1) is the view-space depth used for the cascade split planes.
    float4 viewDepthRow = float4(frame.viewProjCols[0].w, frame.viewProjCols[1].w, frame.viewProjCols[2].w,
                                 frame.viewProjCols[3].w);
    float viewDepth = dot(float4(input.worldPosition, 1.0), viewDepthRow);
    uint shadowFlags = asuint(frame.renderParams.w);
    float nextWeight = 0.0;
    uint cascade = selectShadowCascade(frame, viewDepth, nextWeight);
    float shadowFactor = 1.0;
    if ((shadowFlags & 1u) != 0u && frame.shadowArrayIndex != kInvalidIndex && NdotL > 0.0) {
        float own = sampleShadowCascade(frame, cascade, input.worldPosition, normal, NdotL);
        if (nextWeight > 0.0) {
            float next = sampleShadowCascade(frame, cascade + 1u, input.worldPosition, normal, NdotL);
            shadowFactor = lerp(own, next, nextWeight);
        } else {
            shadowFactor = own;
        }
    }
    frame.lightColor.w = shadowFactor;  // contract: shadow factor attenuates direct light only

    float3 F0 = lerp(float3(0.04, 0.04, 0.04), baseColor.rgb, metallic);
    float3 diffuseColor = baseColor.rgb * (1.0 - metallic);
    float3 F = fresnelSchlick(VdotH, F0);
    float3 directDiffuse = (1.0 - F) * diffuseColor / kPi;
    float3 directSpecular =
        distributionGGX(NdotH, roughness) * visibilitySmithCorrelated(NdotV, NdotL, roughness) * F;
    float3 radiance = frame.lightColor.rgb * frame.lightDirection.w * frame.lightColor.w;
    float3 direct = (directDiffuse + directSpecular) * radiance * NdotL;

    // Image-based lighting: diffuse irradiance, GGX prefiltered specular and split-sum BRDF LUT.
    // fsIrradiance stores (1/pi) * integral(L * cos(theta) domega), so no extra 1/pi is applied here.
    float envIntensity = frame.cameraPosition.w;
    float3 irradiance =
        g_cubes[NonUniformResourceIndex(frame.irradianceIndex)].SampleLevel(envSamp, normal, 0.0).rgb *
        envIntensity;
    float3 R = reflect(-V, normal);
    float prefilteredLod = roughness * max(frame.renderParams.z - 1.0, 0.0);
    float3 prefiltered =
        g_cubes[NonUniformResourceIndex(frame.prefilteredIndex)].SampleLevel(envSamp, R, prefilteredLod).rgb *
        envIntensity;
    float2 brdf = g_textures[NonUniformResourceIndex(frame.brdfLutIndex)]
                      .SampleLevel(envSamp, float2(NdotV, roughness), 0.0)
                      .rg;
    float3 F_ibl = fresnelSchlick(NdotV, F0);
    float3 kD = (1.0 - F_ibl) * (1.0 - metallic);
    float3 ambient = (kD * diffuseColor * irradiance + prefiltered * (F0 * brdf.x + brdf.y)) * occlusion;

    float3 color = direct + ambient + emissive;
    if ((shadowFlags & 2u) != 0u) {
        float3 tint = float3(1.0, 0.25, 0.25);
        if (cascade == 1u)
            tint = float3(0.3, 1.0, 0.3);
        else if (cascade == 2u)
            tint = float3(0.35, 0.55, 1.0);
        else if (cascade >= 3u)
            tint = float3(1.0, 0.9, 0.25);
        float luma = dot(color, float3(0.299, 0.587, 0.114));
        color = lerp(color, tint * max(luma, 0.2), 0.45);
    }
    return float4(color, baseColor.a);
}
