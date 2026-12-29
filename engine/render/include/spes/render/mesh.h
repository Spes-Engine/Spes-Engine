#pragma once

#include <memory_resource>

#include "spes/assets/asset_format.h"
#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/math/mat.h"
#include "spes/render/vertex.h"
#include "spes/rhi/device.h"
#include "spes/rhi/types.h"

namespace spes::render {

// CPU-side mesh, stored in pmr containers so callers control its backing memory.
struct MeshData {
    explicit MeshData(std::pmr::memory_resource* resource)
        : vertices(resource), indices(resource), meshlets(resource), meshletVertices(resource),
          meshletTriangles(resource) {}

    std::pmr::vector<Vertex> vertices;
    std::pmr::vector<u32> indices;
    // Optional meshlets (48-byte records from assets, u32 mesh vertex indices, u8 local triangle
    // indices). Filled from MeshAsset on model import/load; GpuInstances generates them when empty.
    std::pmr::vector<assets::Meshlet> meshlets;
    std::pmr::vector<u32> meshletVertices;
    std::pmr::vector<u8> meshletTriangles;
};

// A unit cube centered at the origin (half extent 0.5): 24 vertices (4 per face, so each face has its
// own normal and 0..1 UVs) and 36 indices. Triangles are counter-clockwise when seen from outside.
// `resource` must outlive the returned MeshData (for example a spes::AllocatorResource).
MeshData createCubeMeshData(std::pmr::memory_resource& resource);

// A horizontal XZ plane at y = 0 with +Y normals, spanning [-halfExtent, halfExtent] on both axes.
MeshData createPlaneMeshData(f32 halfExtent, std::pmr::memory_resource& resource);

// A UV sphere of `radius` centered at the origin with analytic normals and tangents, `segments`
// longitude divisions and `rings` latitude divisions (both >= 3). Winding is CCW from outside.
MeshData createSphereMeshData(f32 radius, u32 segments, u32 rings, std::pmr::memory_resource& resource);

// GPU buffers for a MeshData, uploaded with render::uploadBuffer(). Destroy with destroyMesh().
struct Mesh {
    rhi::BufferHandle vertexBuffer;
    rhi::BufferHandle indexBuffer;
    u32 indexCount = 0;

    bool valid() const { return vertexBuffer.isValid() && indexBuffer.isValid(); }
};

Result<Mesh> uploadMesh(rhi::Device& device, const MeshData& data, const char* debugName = nullptr);
void destroyMesh(rhi::Device& device, Mesh& mesh);

// Matches the 128-byte [[vk::push_constant]] block in samples/cube/shaders/mesh.slang:
// an MVP matrix, the rows of the model's upper 3x3 rotation (for normals), and two bindless indices.
struct MeshPushConstants {
    Mat4 mvp;
    Vec4 rot0;
    Vec4 rot1;
    Vec4 rot2;
    u32 textureIndex = rhi::kInvalidBindlessIndex;
    u32 samplerIndex = rhi::kInvalidBindlessIndex;
    u32 pad0 = 0;
    u32 pad1 = 0;
};
static_assert(sizeof(MeshPushConstants) == rhi::kMaxPushConstantBytes, "push constant size mismatch");

MeshPushConstants makeMeshPushConstants(const Mat4& mvp, const Mat4& model, u32 textureIndex,
                                        u32 samplerIndex);

}  // namespace spes::render
