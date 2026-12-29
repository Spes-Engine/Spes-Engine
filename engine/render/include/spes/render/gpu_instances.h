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

private:
    struct UploadSlot {
        rhi::BufferHandle buffer;
        u32 bindlessIndex = rhi::kInvalidBindlessIndex;
        usize capacity = 0;
    };

    void destroyBuffers();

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
};

}  // namespace spes::render
