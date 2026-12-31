// GPU frustum culling compute pass: one thread per instance. Each thread tests the instance's world
// bounding sphere against the six CPU-extracted clip-space planes (reverse-Z aware), then appends a
// 20-byte DrawIndexedIndirectCommand and atomically increments the visible draw count.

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

#ifndef SPES_METAL
struct GpuMeshInfo {
    uint indexCount;
    uint firstIndex;
    int vertexOffset;
    uint pad;
};
#endif

struct PushConstants {
    uint instanceCount;
    uint instanceBufferIndex;
    uint meshBufferIndex;
    uint commandBufferIndex;
    uint countBufferIndex;
    uint pad0;
    float4 planes[6];  // each plane = (normal.xyz, distance), normalized, inward-pointing normal
};

[[vk::push_constant]] PushConstants g_pc;

#include "spes_bindless.slang"
#ifndef SPES_METAL
[[vk::binding(6, 0)]] StructuredBuffer<GpuInstance> g_instances[];
[[vk::binding(9, 0)]] StructuredBuffer<GpuMeshInfo> g_meshes[];
[[vk::binding(7, 0)]] RWByteAddressBuffer g_commands[];
[[vk::binding(8, 0)]] RWByteAddressBuffer g_counters[];
#endif

[shader("compute")][numthreads(64, 1, 1)] void csMain(uint3 dispatchThreadId : SV_DispatchThreadID) {
    uint index = dispatchThreadId.x;
    if (index >= g_pc.instanceCount) {
        return;
    }

    GpuInstance instance = g_instances[NonUniformResourceIndex(g_pc.instanceBufferIndex)][index];
    float3 center = instance.boundingSphere.xyz;
    float radius = instance.boundingSphere.w;
    [unroll] for (uint i = 0u; i < 6u; ++i) {
        float4 plane = g_pc.planes[i];
        // Conservative: an instance exactly on a plane is kept (>= 0).
        if (dot(plane.xyz, center) + plane.w + radius < 0.0f) {
            return;
        }
    }

    uint slot;
    g_counters[NonUniformResourceIndex(g_pc.countBufferIndex)].InterlockedAdd(0u, 1u, slot);
    GpuMeshInfo mesh = g_meshes[NonUniformResourceIndex(g_pc.meshBufferIndex)][instance.meshIndex];
    RWByteAddressBuffer commands = g_commands[NonUniformResourceIndex(g_pc.commandBufferIndex)];
    const uint base = slot * 20u;
    commands.Store(base + 0u, mesh.indexCount);
    commands.Store(base + 4u, 1u);  // instanceCount
    commands.Store(base + 8u, mesh.firstIndex);
    commands.Store(base + 12u, asuint(mesh.vertexOffset));
    commands.Store(base + 16u, index);  // firstInstance = SV_VulkanInstanceID of this instance
}
