#pragma once

#include "spes/math/vec.h"
#include "spes/rhi/types.h"

namespace spes::render {

// Interleaved vertex: position (3), normal (3), uv (2), tangent (4) = 48 bytes.
// tangent.xyz is the unit tangent along +U and tangent.w is the handedness (+1 or -1).
struct Vertex {
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
    Vec4 tangent;
};

static_assert(sizeof(Vertex) == 48, "unexpected vertex size");

// Fills the vertex binding and attribute arrays of a graphics pipeline description for Vertex:
// location 0 = position (RGB32Float), 1 = normal (RGB32Float), 2 = uv (RG32Float),
// 3 = tangent (RGBA32Float, only when includeTangent), binding 0. The stride is always sizeof(Vertex);
// a shader that does not declare the tangent input must pass includeTangent = false, because Vulkan
// reports unconsumed vertex attributes as validation warnings.
void setupVertexLayout(rhi::GraphicsPipelineDesc& desc, bool includeTangent = true);

}  // namespace spes::render
