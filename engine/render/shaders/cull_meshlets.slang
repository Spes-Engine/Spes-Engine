// GPU meshlet culling compute pass: one thread per (instance, meshlet) candidate. Tests the
// candidate's world bounding sphere against six reverse-Z frustum planes and its world normal cone
// against the view ray, then appends a 20-byte DrawIndexedIndirectCommand (into the meshlet flat
// index buffer), the candidate index into the compacted visible list (read by meshlet_task.slang),
// and atomically increments the visible meshlet count.

#ifndef SPES_METAL
struct GpuMeshletCandidate {
    float4 worldSphere;  // xyz = world center, w = world radius
    float4 worldCone;    // xyz = unit world cone axis, w = sin(maxAngle) or 2.0f to disable
    uint instanceIndex;  // index into GpuInstance array -> firstInstance
    uint meshletIndex;
    uint triangleCount;
    uint flatFirstIndex; // first u32 index in the meshlet flat index buffer
    int vertexOffset;    // merged vertex buffer base offset for this mesh
    uint pad0;
    uint pad1;
    uint pad2;
};
#endif

struct PushConstants {
    uint candidateBufferIndex;   // set 0 binding 3
    uint commandBufferIndex;     // set 0 binding 7
    uint countBufferIndex;       // set 0 binding 8
    uint visibleBufferIndex;     // set 0 binding 9
    float3 cameraPosition;       // offset 16: xyz = world camera position
    uint candidateCount;         // offset 28: exact candidate count
    float4 planes[6];            // offset 32: (normal.xyz, distance), inward normal
};

[[vk::push_constant]] PushConstants g_pc;

#include "spes_bindless.slang"
#ifdef SPES_METAL
#undef g_visible
#define g_visible g_spesBindless.visible
#endif

#ifndef SPES_METAL
[[vk::binding(3, 0)]] StructuredBuffer<GpuMeshletCandidate> g_candidates[];
[[vk::binding(7, 0)]] RWByteAddressBuffer g_commands[];
[[vk::binding(8, 0)]] RWByteAddressBuffer g_counters[];
[[vk::binding(9, 0)]] RWByteAddressBuffer g_visible[];
#endif

[shader("compute")][numthreads(64, 1, 1)] void csMain(uint3 dispatchThreadId : SV_DispatchThreadID) {
    uint index = dispatchThreadId.x;
    if (index >= g_pc.candidateCount) {
        return;
    }

    GpuMeshletCandidate c =
        g_candidates[NonUniformResourceIndex(g_pc.candidateBufferIndex)][index];
    float3 center = c.worldSphere.xyz;
    float radius = c.worldSphere.w;
    [unroll] for (uint i = 0u; i < 6u; ++i) {
        float4 plane = g_pc.planes[i];
        // Conservative: a sphere touching a plane is kept (>= 0).
        if (dot(plane.xyz, center) + plane.w + radius < 0.0f) {
            return;
        }
    }

    // Normal cone backface test, identical op-for-op to cullMeshletsReference() on the CPU.
    if (c.worldCone.w <= 1.0f) {
        float dx = center.x - g_pc.cameraPosition.x;
        float dy = center.y - g_pc.cameraPosition.y;
        float dz = center.z - g_pc.cameraPosition.z;
        float distSq = dx * dx + dy * dy + dz * dz;
        float ax = c.worldCone.x;
        float ay = c.worldCone.y;
        float az = c.worldCone.z;
        float axisLen = sqrt(ax * ax + ay * ay + az * az);
        if (distSq > 1e-12f && axisLen > 1e-12f) {
            float invDist = 1.0f / sqrt(distSq);
            dx *= invDist;
            dy *= invDist;
            dz *= invDist;
            float nx = ax / axisLen;
            float ny = ay / axisLen;
            float nz = az / axisLen;
            float dotValue = nx * dx + ny * dy + nz * dz;
            if (dotValue > c.worldCone.w) {
                return;  // Back-facing: cone axis points away from the camera past sin(maxAngle).
            }
        }
    }

    uint slot;
    g_counters[NonUniformResourceIndex(g_pc.countBufferIndex)].InterlockedAdd(0u, 1u, slot);

    RWByteAddressBuffer commands = g_commands[NonUniformResourceIndex(g_pc.commandBufferIndex)];
    const uint base = slot * 20u;
    commands.Store(base + 0u, c.triangleCount * 3u);
    commands.Store(base + 4u, 1u);  // instanceCount
    commands.Store(base + 8u, c.flatFirstIndex);
    commands.Store(base + 12u, asuint(c.vertexOffset));
    commands.Store(base + 16u, c.instanceIndex);  // firstInstance = SV_VulkanInstanceID

    g_visible[NonUniformResourceIndex(g_pc.visibleBufferIndex)].Store(slot * 4u, index);
}
