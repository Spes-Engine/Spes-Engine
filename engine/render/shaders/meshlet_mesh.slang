// Meshlet mesh shader: one workgroup (32 threads) draws one meshlet, selected by payload index
// groupId.x. Writes VSOutput with the exact semantic/location layout of pbr.slang's vsMain output
// (worldPosition TEXCOORD0 ... flags TEXCOORD5) so the pipeline reuses pbr.slang's fsMain unchanged.
// PushConstants matches MeshletPushConstants in pbr_types.h (128 bytes; offsets 64..80 match
// PbrPushConstants, and modelCols at 0..63 is never read by fsMain).

struct VSOutput {
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 tangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
    nointerpolation uint materialIndex : TEXCOORD4;
    nointerpolation uint flags : TEXCOORD5;
};

// Prefix of pbr_types.h FrameConstants: element [0] offset 0 and viewProjCols offsets 0..63 match.
#ifndef SPES_METAL
struct FrameConstants {
    float4 viewProjCols[4];
};
#endif

#ifndef SPES_METAL
struct GpuInstance {
    float4 modelCols[4];
    float4 boundingSphere;
    uint meshIndex;
    uint materialIndex;
    uint flags;
    uint pad;
};
#endif

// Matches assets::Meshlet (48 bytes, std430).
#ifndef SPES_METAL
struct GpuMeshlet {
    uint vertexOffset;     // offset into g_meshletVertIndices
    uint triangleOffset;   // byte offset into per-triangle list (3 bytes per triangle)
    uint vertexCount;      // <= 64
    uint triangleCount;    // <= 124
    float4 boundingSphere;
    float4 cone;
};
#endif

struct TaskPayload {
    uint meshletIds[32];
    uint instanceIds[32];
    uint vertexOffsets[32];
    uint count;
};

struct PushConstants {
    uint candidateCount;
    uint candidateBufferIndex;
    uint visibleBufferIndex;
    uint countBufferIndex;
    uint meshletBufferIndex;              // binding 7 (g_meshlets)
    uint meshletVertIndexBufferIndex;     // binding 8 (g_meshletVertIndices)
    uint meshletTriWordBufferIndex;       // binding 9 (g_packedTris)
    uint meshletSourceVertexBufferIndex;  // binding 4 (g_sourceVerts)
    uint padHead[8];
    uint frameBufferIndex;       // offset 64 -> g_frames (binding 3)
    uint materialBufferIndex;    // offset 68 (used by pbr.slang fsMain)
    uint materialIndex;          // offset 72
    uint flags;                  // offset 76
    uint instanceBufferIndex;    // offset 80 -> g_instances (binding 6)
    uint pad[11];
};

[[vk::push_constant]] PushConstants g_pc;

#include "spes_bindless.slang"
// Binding numbers match pbr.slang for shared arrays (g_frames = 3, g_materials = 4 in fragment,
// g_instances = 6); remaining storage arrays use 7, 8, 9 and ByteAddressBuffer 4. Every storage
// binding slot is backed by the same bindless buffer table in rhi_vulkan, and each stage indexes
// with its own buffer's bindless index.
#ifndef SPES_METAL
[[vk::binding(7, 0)]] StructuredBuffer<GpuMeshlet> g_meshlets[];
[[vk::binding(3, 0)]] StructuredBuffer<FrameConstants> g_frames[];
[[vk::binding(6, 0)]] StructuredBuffer<GpuInstance> g_instances[];
[[vk::binding(8, 0)]] StructuredBuffer<uint> g_meshletVertIndices[];
[[vk::binding(9, 0)]] StructuredBuffer<uint> g_packedTris[];
[[vk::binding(4, 0)]] ByteAddressBuffer g_sourceVerts[];
#endif

float4 mulCols(float4 c0, float4 c1, float4 c2, float4 c3, float4 v) {
    return c0 * v.x + c1 * v.y + c2 * v.z + c3 * v.w;
}

[shader("mesh")][numthreads(32, 1, 1)][outputtopology("triangle")] void msMain(
    out vertices VSOutput verts[64], out indices uint3 tris[124], in payload TaskPayload payload,
    uint groupId : SV_GroupID, uint gtid : SV_GroupThreadID) {
    const uint meshletIdx = payload.meshletIds[groupId.x];
    const uint instIdx = payload.instanceIds[groupId.x];
    const uint vBase = payload.vertexOffsets[groupId.x];
    const GpuMeshlet m =
        g_meshlets[NonUniformResourceIndex(g_pc.meshletBufferIndex)][meshletIdx];
    const GpuInstance inst = g_instances[NonUniformResourceIndex(g_pc.instanceBufferIndex)][instIdx];
    const FrameConstants frame = g_frames[NonUniformResourceIndex(g_pc.frameBufferIndex)][0];

    SetMeshOutputCounts(m.vertexCount, m.triangleCount);

    ByteAddressBuffer src = g_sourceVerts[NonUniformResourceIndex(g_pc.meshletSourceVertexBufferIndex)];
    StructuredBuffer<uint> vidx =
        g_meshletVertIndices[NonUniformResourceIndex(g_pc.meshletVertIndexBufferIndex)];
    StructuredBuffer<uint> ptris =
        g_packedTris[NonUniformResourceIndex(g_pc.meshletTriWordBufferIndex)];

    const float4 c0 = inst.modelCols[0];
    const float4 c1 = inst.modelCols[1];
    const float4 c2 = inst.modelCols[2];
    const float4 c3 = inst.modelCols[3];

    for (uint v = gtid; v < m.vertexCount; v += 32u) {
        const uint mv = vidx[m.vertexOffset + v];  // mesh-local vertex index
        const uint b = (vBase + mv) * 48u;         // sizeof(Vertex) == 48
        const float3 pos = asfloat(src.Load3(b));
        const float3 nrm = asfloat(src.Load3(b + 12u));
        const float2 uv = asfloat(src.Load2(b + 24u));
        const float4 tg = asfloat(src.Load4(b + 32u));

        const float4 w = mulCols(c0, c1, c2, c3, float4(pos, 1.0));
        VSOutput o;
        o.position = mulCols(frame.viewProjCols[0], frame.viewProjCols[1], frame.viewProjCols[2],
                             frame.viewProjCols[3], w);
        o.worldPosition = w.xyz;
        o.normal = normalize(mulCols(c0, c1, c2, c3, float4(nrm, 0.0)).xyz);
        o.tangent = float4(normalize(mulCols(c0, c1, c2, c3, float4(tg.xyz, 0.0)).xyz), tg.w);
        o.uv = uv;
        o.materialIndex = inst.materialIndex;
        o.flags = inst.flags;
        verts[v] = o;
    }

    for (uint t = gtid; t < m.triangleCount; t += 32u) {
        const uint word = ptris[m.triangleOffset / 3u + t];
        tris[t] = uint3(word & 0xFFu, (word >> 8u) & 0xFFu, (word >> 16u) & 0xFFu);
    }
}
