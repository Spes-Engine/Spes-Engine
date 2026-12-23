#pragma once

#include "spes/math/vec.h"
#include "spes/rhi/types.h"

namespace spes::render {

// Interleaved vertex: position (3), normal (3), uv (2) = 32 bytes.
struct Vertex {
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
};

static_assert(sizeof(Vertex) == 32, "unexpected vertex size");

// Fills the vertex binding and attribute arrays of a graphics pipeline description for Vertex:
// location 0 = position (RGB32Float), 1 = normal (RGB32Float), 2 = uv (RG32Float), binding 0.
void setupVertexLayout(rhi::GraphicsPipelineDesc& desc);

}  // namespace spes::render
