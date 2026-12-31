// Writes one DrawIndexedIndirectCommand and the visible-draw counter for an indirect draw from the GPU.
// Lone compute entry point: Slang emits its SPIR-V entry name as "main".

struct PushConstants {
    uint argsIndex;
    uint countIndex;
    uint indexCount;
    uint firstIndex;
};

[[vk::push_constant]] PushConstants g_pc;

#include "../../../engine/render/shaders/spes_bindless.slang"
#ifndef SPES_METAL
[[vk::binding(7, 0)]] RWByteAddressBuffer g_commands[];
[[vk::binding(8, 0)]] RWByteAddressBuffer g_counters[];
#endif

[shader("compute")][numthreads(1, 1, 1)] void csMain() {
    RWByteAddressBuffer commands = g_commands[NonUniformResourceIndex(g_pc.argsIndex)];
    commands.Store(0u, g_pc.indexCount);
    commands.Store(4u, 1u);  // instanceCount
    commands.Store(8u, g_pc.firstIndex);
    commands.Store(12u, 0u);                                             // vertexOffset
    commands.Store(16u, 0u);                                             // firstInstance
    g_counters[NonUniformResourceIndex(g_pc.countIndex)].Store(0u, 1u);  // drawCount for *IndirectCount
}
