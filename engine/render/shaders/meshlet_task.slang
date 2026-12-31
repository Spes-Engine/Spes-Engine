// Meshlet task (amplification) shader. cull_meshlets.slang has already produced the compacted
// visible candidate list and its count; each 32-thread task workgroup reads up to 32 entries and
// dispatches that many mesh workgroups via DispatchMesh. One mesh workgroup draws one meshlet.
// Layout of PushConstants matches MeshletPushConstants in pbr_types.h (128 bytes); offsets 64/68/80
// match PbrPushConstants so pbr.slang's fsMain (fragment stage of the mesh pipeline) finds
// frameBufferIndex and materialBufferIndex at their expected offsets.

#ifndef SPES_METAL
struct GpuMeshletCandidate {
    float4 worldSphere;
    float4 worldCone;
    uint instanceIndex;
    uint meshletIndex;
    uint triangleCount;
    uint flatFirstIndex;
    int vertexOffset;
    uint pad0;
    uint pad1;
    uint pad2;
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
    uint candidateBufferIndex;  // binding 3
    uint visibleBufferIndex;    // binding 4
    uint countBufferIndex;      // binding 6
    uint meshletBufferIndex;
    uint meshletVertIndexBufferIndex;
    uint meshletTriWordBufferIndex;
    uint meshletSourceVertexBufferIndex;
    uint padHead[8];
    uint frameBufferIndex;
    uint materialBufferIndex;
    uint materialIndex;
    uint flags;
    uint instanceBufferIndex;
    uint pad[11];
};

[[vk::push_constant]] PushConstants g_pc;

#include "spes_bindless.slang"
#ifdef SPES_METAL
#undef g_visible
#define g_visible g_spesBindless.visibleRead
#endif

#ifndef SPES_METAL
[[vk::binding(3, 0)]] StructuredBuffer<GpuMeshletCandidate> g_candidates[];
[[vk::binding(4, 0)]] ByteAddressBuffer g_visible[];
[[vk::binding(6, 0)]] ByteAddressBuffer g_counts[];
#endif

static groupshared TaskPayload s_payload;

[shader("task")][numthreads(32, 1, 1)] void tsMain(uint gtid : SV_GroupThreadID,
                                                   uint groupId : SV_GroupID) {
    uint visCount = g_counts[NonUniformResourceIndex(g_pc.countBufferIndex)].Load(0u);
    visCount = min(visCount, g_pc.candidateCount);
    const uint start = groupId.x * 32u;
    const uint n = start < visCount ? min(32u, visCount - start) : 0u;
    if (gtid == 0u) {
        s_payload.count = n;
    }
    if (gtid < n) {
        const uint candIdx =
            g_visible[NonUniformResourceIndex(g_pc.visibleBufferIndex)].Load((start + gtid) * 4u);
        const GpuMeshletCandidate c =
            g_candidates[NonUniformResourceIndex(g_pc.candidateBufferIndex)][candIdx];
        s_payload.meshletIds[gtid] = c.meshletIndex;
        s_payload.instanceIds[gtid] = c.instanceIndex;
        s_payload.vertexOffsets[gtid] = asuint(c.vertexOffset);
    }
    GroupMemoryBarrierWithGroupSync();
    if (s_payload.count > 0u) {
        DispatchMesh(s_payload.count, 1u, 1u, s_payload);
    }
}
