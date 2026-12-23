#include "spes/render/vertex.h"

#include "spes/core/assert.h"

namespace spes::render {

void setupVertexLayout(rhi::GraphicsPipelineDesc& desc) {
    SPES_ASSERT(desc.vertexBindingCount < rhi::kMaxVertexBindings, "too many vertex bindings");
    SPES_ASSERT(desc.vertexAttributeCount + 3 <= rhi::kMaxVertexAttributes, "too many vertex attributes");
    const u32 binding = desc.vertexBindingCount;
    desc.vertexBindings[binding] = {.stride = sizeof(Vertex)};
    ++desc.vertexBindingCount;

    desc.vertexAttributes[desc.vertexAttributeCount++] = {.location = 0,
                                                          .binding = binding,
                                                          .format = rhi::Format::RGB32Float,
                                                          .offset = offsetof(Vertex, position)};
    desc.vertexAttributes[desc.vertexAttributeCount++] = {.location = 1,
                                                          .binding = binding,
                                                          .format = rhi::Format::RGB32Float,
                                                          .offset = offsetof(Vertex, normal)};
    desc.vertexAttributes[desc.vertexAttributeCount++] = {
        .location = 2, .binding = binding, .format = rhi::Format::RG32Float, .offset = offsetof(Vertex, uv)};
}

}  // namespace spes::render
