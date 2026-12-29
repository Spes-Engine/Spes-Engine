#pragma once

#include <cstddef>
#include <memory_resource>
#include <span>
#include <vector>

#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/math/mat.h"
#include "spes/math/vec.h"
#include "spes/render/mesh.h"
#include "spes/rhi/device.h"

namespace spes::render {

// GPU instance layout (std430, 96 bytes). Shared by the cull compute shader and the PBR vertex
// shader: boundingSphere is world-space (xyz = center, w = radius) and modelCols is the model matrix.
struct alignas(16) GpuInstance {
    Vec4 modelCols[4]{};
    Vec4 boundingSphere{};
    u32 meshIndex = 0;
    u32 materialIndex = 0;
    u32 flags = 0;
    u32 pad = 0;
};
static_assert(sizeof(GpuInstance) == 96, "unexpected GpuInstance size");

// Per-mesh indirect draw metadata (std430, 16 bytes).
struct alignas(16) GpuMeshInfo {
    u32 indexCount = 0;
    u32 firstIndex = 0;
    i32 vertexOffset = 0;
    u32 pad = 0;
};
static_assert(sizeof(GpuMeshInfo) == 16, "unexpected GpuMeshInfo size");

// One meshlet candidate = one (instance, meshlet) pair tested per frame (std430, 64 bytes).
// worldSphere is world-space (xyz center, w radius); worldCone.xyz is the unit world cone axis and
// worldCone.w is sin(maxAngle) (< 1) or 2.0f to disable cone culling (non-uniform scale / mirror).
struct alignas(16) GpuMeshletCandidate {
    Vec4 worldSphere{};
    Vec4 worldCone{0.0f, 1.0f, 0.0f, 2.0f};
    u32 instanceIndex = 0;   // index into GpuInstance array (also written to firstInstance)
    u32 meshletIndex = 0;    // global index into the GPU meshlet table
    u32 triangleCount = 0;   // meshlet triangle count (indirect indexCount = 3 * triangleCount)
    u32 flatFirstIndex = 0;  // u32 index of this meshlet's first index in meshletFlatIndexBuffer
    i32 vertexOffset = 0;    // merged vertex buffer base offset of this instance's mesh
    u32 pad0 = 0;
    u32 pad1 = 0;
    u32 pad2 = 0;
};
static_assert(sizeof(GpuMeshletCandidate) == 64, "unexpected GpuMeshletCandidate size");

// Builds a world-space GpuInstance from a local bounding sphere and a model matrix. The radius is
// scaled by the longest model basis vector so non-uniform scale remains conservative.
GpuInstance makeGpuInstance(const Mat4& model, u32 meshIndex, u32 materialIndex, u32 flags, Vec3 localCenter,
                            f32 localRadius);

// Owns the persistent GPU buffers used by GPU frustum culling and indirect scene drawing:
//   - a merged vertex/index buffer for all meshes referenced by instances (so one bindVertexBuffer /
//     bindIndexBuffer pair covers every indirect draw),
//   - a mesh-info storage buffer indexed by GpuInstance::meshIndex,
//   - a per-frame-slot upload ring of instance storage buffers (CPU writes are never in flight),
//   - a storage+indirect command buffer and a storage+indirect visible-count buffer.
// The command and count buffers grow on demand; all buffers are owned by this object (imported into
// the RenderGraph as persistent resources, not graph-managed transients).
class GpuInstances {
public:
    // CPU-readback option for tests/tools: places the count and command buffers in host-visible
    // Readback memory instead of GpuOnly memory.
    struct Options {
        bool readback = false;
    };

    GpuInstances(rhi::Device& device, std::pmr::memory_resource& resource);
    GpuInstances(rhi::Device& device, std::pmr::memory_resource& resource, Options options);
    ~GpuInstances();

    GpuInstances(const GpuInstances&) = delete;
    GpuInstances& operator=(const GpuInstances&) = delete;

    // Merges the meshes into one vertex/index buffer and uploads their indirect draw metadata.
    // Call once before upload(); meshes must remain valid only for the duration of this call.
    Result<void> setMeshes(std::span<const MeshData> meshes);

    // Uploads this frame's instances into the current frame slot's storage buffer and grows the
    // indirect command / count buffers when needed. Call once per frame before recording commands.
    Result<void> upload(std::span<const GpuInstance> instances);

    const Mesh& mergedMesh() const { return m_mergedMesh; }
    std::span<const GpuInstance> instances() const { return m_cpuInstances; }
    u32 instanceCount() const { return static_cast<u32>(m_cpuInstances.size()); }

    rhi::BufferHandle meshBuffer() const { return m_meshBuffer; }
    rhi::BufferHandle instanceBuffer() const;
    rhi::BufferHandle commandBuffer() const { return m_commandBuffer; }
    rhi::BufferHandle countBuffer() const { return m_countBuffer; }

    u32 meshBufferIndex() const { return m_meshBufferIndex; }
    u32 instanceBufferIndex() const;
    u32 commandBufferIndex() const { return m_commandBufferIndex; }
    u32 countBufferIndex() const { return m_countBufferIndex; }

    // Meshlet buffers. Mesh tables are built by setMeshes(); candidates, visible-index and command
    // buffers are sized by upload() (upload() builds instance-major meshlet candidates from each
    // instance's world transform and each mesh's meshlets).
    rhi::BufferHandle meshletTableBuffer() const { return m_meshletTableBuffer; }
    rhi::BufferHandle meshletVertexIndexBuffer() const { return m_meshletVertIndexBuffer; }
    rhi::BufferHandle meshletPackedTriangleBuffer() const { return m_meshletPackedTriBuffer; }
    rhi::BufferHandle meshletSourceVertexBuffer() const { return m_meshletSourceVertexBuffer; }
    rhi::BufferHandle meshletFlatIndexBuffer() const { return m_meshletFlatIndexBuffer; }
    rhi::BufferHandle meshletCandidateBuffer() const;
    rhi::BufferHandle meshletVisibleBuffer() const { return m_meshletVisibleBuffer; }
    rhi::BufferHandle meshletCommandBuffer() const { return m_meshletCommandBuffer; }
    rhi::BufferHandle meshletCountBuffer() const { return m_meshletCountBuffer; }

    u32 meshletTableBufferIndex() const { return m_meshletTableBufferIndex; }
    u32 meshletVertexIndexBufferIndex() const { return m_meshletVertIndexBufferIndex; }
    u32 meshletPackedTriangleBufferIndex() const { return m_meshletPackedTriBufferIndex; }
    u32 meshletSourceVertexBufferIndex() const { return m_meshletSourceVertexBufferIndex; }
    u32 meshletCandidateBufferIndex() const;
    u32 meshletVisibleBufferIndex() const { return m_meshletVisibleBufferIndex; }
    u32 meshletCommandBufferIndex() const { return m_meshletCommandBufferIndex; }
    u32 meshletCountBufferIndex() const { return m_meshletCountBufferIndex; }

    u32 meshletCandidateCount() const { return static_cast<u32>(m_cpuCandidates.size()); }
    std::span<const GpuMeshletCandidate> meshletCandidates() const { return m_cpuCandidates; }
    u32 totalMeshletCount() const { return static_cast<u32>(m_gpuMeshlets.size()); }

private:
    struct UploadSlot {
        rhi::BufferHandle buffer;
        u32 bindlessIndex = rhi::kInvalidBindlessIndex;
        usize capacity = 0;
    };

    void destroyBuffers();
    void destroyMeshletStaticBuffers();

    struct MeshMeshletRange {
        u32 firstMeshlet = 0;
        u32 meshletCount = 0;
    };

    rhi::Device& m_device;
    std::pmr::memory_resource& m_resource;
    Options m_options{};
    std::pmr::vector<GpuMeshInfo> m_meshInfos;
    std::pmr::vector<GpuInstance> m_cpuInstances;
    std::pmr::vector<UploadSlot> m_slots;
    Mesh m_mergedMesh{};
    rhi::BufferHandle m_meshBuffer;
    rhi::BufferHandle m_commandBuffer;
    rhi::BufferHandle m_countBuffer;
    u32 m_meshBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_commandBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_countBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_commandCapacity = 0;

    std::pmr::vector<assets::Meshlet> m_gpuMeshlets;
    std::pmr::vector<MeshMeshletRange> m_meshMeshletRanges;
    std::pmr::vector<u32> m_meshletVertIndices;
    std::pmr::vector<u32> m_meshletPackedTris;
    std::pmr::vector<GpuMeshletCandidate> m_cpuCandidates;
    std::pmr::vector<u32> m_meshletFlatFirstIndices;
    rhi::BufferHandle m_meshletTableBuffer;
    rhi::BufferHandle m_meshletVertIndexBuffer;
    rhi::BufferHandle m_meshletPackedTriBuffer;
    rhi::BufferHandle m_meshletSourceVertexBuffer;
    rhi::BufferHandle m_meshletFlatIndexBuffer;
    rhi::BufferHandle m_meshletVisibleBuffer;
    rhi::BufferHandle m_meshletCommandBuffer;
    rhi::BufferHandle m_meshletCountBuffer;
    u32 m_meshletTableBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_meshletVertIndexBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_meshletPackedTriBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_meshletSourceVertexBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_meshletVisibleBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_meshletCommandBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_meshletCountBufferIndex = rhi::kInvalidBindlessIndex;
    u32 m_meshletCommandCapacity = 0;
    std::pmr::vector<UploadSlot> m_meshletCandidateSlots;
};

}  // namespace spes::render
