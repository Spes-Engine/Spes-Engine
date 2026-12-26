// Depth-only vertex shader for the cascaded shadow map pass. No fragment output is needed.
// Matrix columns are applied explicitly as sum(col[i] * v[i]) to match CPU Mat4 * Vec4.

struct PushConstants {
    float4 cascadeCols[4];
    float4 modelCols[4];
};

[[vk::push_constant]] PushConstants g_pc;

float4 mulCols(float4 c0, float4 c1, float4 c2, float4 c3, float4 v) {
    return c0 * v.x + c1 * v.y + c2 * v.z + c3 * v.w;
}

[shader("vertex")]
float4 vsMain(float3 position : POSITION0) : SV_Position {
    float4 world = mulCols(g_pc.modelCols[0], g_pc.modelCols[1], g_pc.modelCols[2], g_pc.modelCols[3],
                           float4(position, 1.0));
    return mulCols(g_pc.cascadeCols[0], g_pc.cascadeCols[1], g_pc.cascadeCols[2], g_pc.cascadeCols[3],
                   world);
}

// Dummy fragment entry point is not needed: the Vulkan pipeline has zero color attachments and only
// this vertex stage.
