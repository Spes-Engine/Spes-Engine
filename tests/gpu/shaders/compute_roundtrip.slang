// Minimal compute shader for GPU test coverage: dispatch, dispatchIndirect and storage barriers.

struct PushConstants {
    uint bufferIndex;
    uint count;
    uint pad0;
    uint pad1;
};

[[vk::push_constant]] PushConstants g_pc;

#include "../../../engine/render/shaders/spes_bindless.slang"

#ifndef SPES_METAL
[[vk::binding(6, 0)]] RWStructuredBuffer<uint> g_values[];
#endif

[shader("compute")][numthreads(64, 1, 1)] void csMain(uint3 dispatchThreadId : SV_DispatchThreadID) {
    uint index = dispatchThreadId.x;
    if (index < g_pc.count) {
        RWStructuredBuffer<uint> values = g_values[NonUniformResourceIndex(g_pc.bufferIndex)];
        values[index] = values[index] * 2u + 1u;
    }
}
