// glTF 2.0 metallic-roughness PBR shader: Cook-Torrance GGX + height-correlated Smith visibility +
// Schlick Fresnel + Lambert diffuse, one directional light plus image-based lighting.
// All lighting is linear HDR; tonemapping and sRGB encoding happen in the tonemap pass.

static const float kPi = 3.14159265359f;
static const uint kInvalidIndex = 0xFFFFFFFFu;

struct FrameConstants {
    float4 viewProjCols[4];
    float4 invViewProjCols[4];
    float4 cameraPosition;   // xyz = camera, w = environmentIntensity
    float4 lightDirection;   // xyz = direction toward the light, w = lightIntensity
    float4 lightColor;       // rgb = linear light color, w = shadowFactor (1.0 until v0.10.0)
    float4 renderParams;     // x = exposureEV, y = tonemapOperator, z = prefilteredMipCount
    uint irradianceIndex;
    uint prefilteredIndex;
    uint brdfLutIndex;
    uint samplerIndex;
    uint skySamplerIndex;
    uint pad[3];
};

struct MaterialData {
    float4 baseColorFactor;         // rgb = linear base color, a = alphaCutoff
    float4 emissiveFactorStrength;  // rgb = linear emissive, a = occlusionStrength
    uint baseColorTexture;
    uint metallicRoughnessTexture;
    uint normalTexture;
    uint occlusionTexture;
    uint emissiveTexture;
    uint pad[3];
    float4 params;                  // x = metallicFactor, y = roughnessFactor, z = normalScale, w = samplerIndex
};

struct PushConstants {
    float4 modelCols[4];
    uint frameBufferIndex;
    uint materialBufferIndex;
    uint materialIndex;
    uint flags;  // bit 0 = alphaMask, bit 1 = doubleSided
};

[[vk::push_constant]] PushConstants g_pc;

[[vk::binding(0, 0)]] Texture2D g_textures[];
[[vk::binding(1, 0)]] SamplerState g_samplers[];
[[vk::binding(2, 0)]] TextureCube g_cubes[];
[[vk::binding(3, 0)]] StructuredBuffer<FrameConstants> g_frames[];
[[vk::binding(4, 0)]] StructuredBuffer<MaterialData> g_materials[];

struct VSOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 tangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
};

// Column-vector transform matching the CPU Mat4 * Vec4 convention: result = sum(col[i] * v[i]).
float4 mulCols(float4 c0, float4 c1, float4 c2, float4 c3, float4 v) {
    return c0 * v.x + c1 * v.y + c2 * v.z + c3 * v.w;
}

[shader("vertex")]
VSOutput vsMain(float3 position : POSITION0, float3 normal : NORMAL0, float2 uv : TEXCOORD0,
                float4 tangent : TANGENT0) {
    uint frameIndex = NonUniformResourceIndex(g_pc.frameBufferIndex);
    FrameConstants frame = g_frames[frameIndex][0];
    float4 world = mulCols(g_pc.modelCols[0], g_pc.modelCols[1], g_pc.modelCols[2], g_pc.modelCols[3],
                           float4(position, 1.0));
    VSOutput output;
    output.position = mulCols(frame.viewProjCols[0], frame.viewProjCols[1], frame.viewProjCols[2],
                              frame.viewProjCols[3], world);
    output.worldPosition = world.xyz;
    float4 n = mulCols(g_pc.modelCols[0], g_pc.modelCols[1], g_pc.modelCols[2], g_pc.modelCols[3],
                       float4(normal, 0.0));
    output.normal = normalize(n.xyz);
    float4 tg = mulCols(g_pc.modelCols[0], g_pc.modelCols[1], g_pc.modelCols[2], g_pc.modelCols[3],
                        float4(tangent.xyz, 0.0));
    output.tangent = float4(normalize(tg.xyz), tangent.w);
    output.uv = uv;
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

[shader("fragment")]
float4 fsMain(VSOutput input, bool isFrontFace : SV_IsFrontFace) : SV_Target {
    FrameConstants frame = g_frames[NonUniformResourceIndex(g_pc.frameBufferIndex)][0];
    MaterialData mat = g_materials[NonUniformResourceIndex(g_pc.materialBufferIndex)][g_pc.materialIndex];
    SamplerState samp = g_samplers[NonUniformResourceIndex(asuint(mat.params.w))];
    SamplerState envSamp = g_samplers[NonUniformResourceIndex(frame.skySamplerIndex)];

    float4 baseSample = float4(1.0, 1.0, 1.0, 1.0);
    if (mat.baseColorTexture != kInvalidIndex) {
        baseSample = g_textures[NonUniformResourceIndex(mat.baseColorTexture)].Sample(samp, input.uv);
    }
    float4 baseColor = baseSample * mat.baseColorFactor;
    if ((g_pc.flags & 1u) != 0u && baseColor.a < mat.baseColorFactor.a) {
        discard;
    }

    float3 geometricNormal = normalize(input.normal);
    if ((g_pc.flags & 2u) != 0u && !isFrontFace) {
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

    float3 F0 = lerp(float3(0.04, 0.04, 0.04), baseColor.rgb, metallic);
    float3 diffuseColor = baseColor.rgb * (1.0 - metallic);
    float3 F = fresnelSchlick(VdotH, F0);
    float3 directDiffuse = (1.0 - F) * diffuseColor / kPi;
    float3 directSpecular = distributionGGX(NdotH, roughness) *
                            visibilitySmithCorrelated(NdotV, NdotL, roughness) * F;
    float3 radiance = frame.lightColor.rgb * frame.lightDirection.w * frame.lightColor.w;
    float3 direct = (directDiffuse + directSpecular) * radiance * NdotL;

    // Image-based lighting: diffuse irradiance, GGX prefiltered specular and split-sum BRDF LUT.
    // fsIrradiance stores (1/pi) * integral(L * cos(theta) domega), so no extra 1/pi is applied here.
    float envIntensity = frame.cameraPosition.w;
    float3 irradiance = g_cubes[NonUniformResourceIndex(frame.irradianceIndex)].SampleLevel(
                            envSamp, normal, 0.0).rgb * envIntensity;
    float3 R = reflect(-V, normal);
    float prefilteredLod = roughness * max(frame.renderParams.z - 1.0, 0.0);
    float3 prefiltered = g_cubes[NonUniformResourceIndex(frame.prefilteredIndex)].SampleLevel(
                             envSamp, R, prefilteredLod).rgb * envIntensity;
    float2 brdf = g_textures[NonUniformResourceIndex(frame.brdfLutIndex)].SampleLevel(
                      envSamp, float2(NdotV, roughness), 0.0).rg;
    float3 F_ibl = fresnelSchlick(NdotV, F0);
    float3 kD = (1.0 - F_ibl) * (1.0 - metallic);
    float3 ambient = (kD * diffuseColor * irradiance +
                      prefiltered * (F0 * brdf.x + brdf.y)) * occlusion;

    return float4(direct + ambient + emissive, baseColor.a);
}
