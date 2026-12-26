// Shared tonemap function matching tonemapReference() in engine/render/src/pbr_types.cpp.
// Both the legacy tonemap pass and the bloom composite pass include this file so the operators
// stay in sync. Exposure multiplies linear HDR before the curve; the result is linear [0, 1]
// (the sRGB backbuffer encodes on write).

float3 applyTonemap(float3 hdr, float exposureEV, uint tonemapOperator) {
    float3 x = max(hdr * pow(2.0, exposureEV), float3(0.0, 0.0, 0.0));
    if (tonemapOperator == 1u) {
        return x / (float3(1.0, 1.0, 1.0) + x);
    }
    float3 a = x * (2.51 * x + float3(0.03, 0.03, 0.03));
    float3 b = x * (2.43 * x + float3(0.59, 0.59, 0.59)) + float3(0.14, 0.14, 0.14);
    return clamp(a / b, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
}
