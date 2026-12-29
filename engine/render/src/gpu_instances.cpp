#include "spes/render/gpu_instances.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "spes/render/upload.h"
#include "spes/rhi/types.h"

namespace spes::render {

GpuInstance makeGpuInstance(const Mat4& model, u32 meshIndex, u32 materialIndex, u32 flags, Vec3 localCenter,
                            f32 localRadius) {
    GpuInstance instance;
    for (u32 i = 0; i < 4; ++i) {
        instance.modelCols[i] = model.cols[i];
    }
    const Vec4 world = model * Vec4(localCenter, 1.0f);
    f32 maxScale = 0.0f;
    for (u32 i = 0; i < 3; ++i) {
        const Vec3 col(model.cols[i].x, model.cols[i].y, model.cols[i].z);
        maxScale = std::max(maxScale, std::sqrt(col.x * col.x + col.y * col.y + col.z * col.z));
    }
    instance.boundingSphere = Vec4(world.x, world.y, world.z, localRadius * maxScale);
    instance.meshIndex = meshIndex;
    instance.materialIndex = materialIndex;
    instance.flags = flags;
    return instance;
}

GpuInstances::GpuInstances(rhi::Device& device, std::pmr::memory_resource& resource)
    : GpuInstances(device, resource, Options{}) {}

GpuInstances::GpuInstances(rhi::Device& device, std::pmr::memory_resource& resource, Options options)
    : m_device(device), m_resource(resource), m_options(options), m_meshInfos(&resource),
      m_cpuInstances(&resource), m_slots(&resource) {
    m_slots.resize(std::max(1u, device.framesInFlight()));
}

GpuInstances::~GpuInstances() {
    destroyBuffers();
}

void GpuInstances::destroyBuffers() {
    for (UploadSlot& slot : m_slots) {
        if (slot.buffer.isValid()) {
            m_device.destroyBuffer(slot.buffer);
        }
        slot = UploadSlot{};
    }
    if (m_mergedMesh.vertexBuffer.isValid() || m_mergedMesh.indexBuffer.isValid()) {
        destroyMesh(m_device, m_mergedMesh);
    }
    if (m_meshBuffer.isValid()) {
        m_device.destroyBuffer(m_meshBuffer);
        m_meshBuffer = {};
        m_meshBufferIndex = rhi::kInvalidBindlessIndex;
    }
    if (m_commandBuffer.isValid()) {
        m_device.destroyBuffer(m_commandBuffer);
        m_commandBuffer = {};
        m_commandBufferIndex = rhi::kInvalidBindlessIndex;
    }
    if (m_countBuffer.isValid()) {
        m_device.destroyBuffer(m_countBuffer);
        m_countBuffer = {};
        m_countBufferIndex = rhi::kInvalidBindlessIndex;
    }
    m_commandCapacity = 0;
}

Result<void> GpuInstances::setMeshes(std::span<const MeshData> meshes) {
    if (meshes.empty()) {
        return makeError(ErrorCode::InvalidArgument, "GpuInstances::setMeshes needs at least one mesh");
    }
    std::pmr::vector<Vertex> vertices(&m_resource);
    std::pmr::vector<u32> indices(&m_resource);
    m_meshInfos.clear();
    m_meshInfos.reserve(meshes.size());
    for (const MeshData& mesh : meshes) {
        if (mesh.vertices.empty() || mesh.indices.empty()) {
            return makeError(ErrorCode::InvalidArgument, "GpuInstances::setMeshes got an empty mesh");
        }
        const u32 vertexOffset = static_cast<u32>(vertices.size());
        const u32 firstIndex = static_cast<u32>(indices.size());
        GpuMeshInfo info{};
        info.vertexOffset = static_cast<i32>(vertexOffset);
        info.firstIndex = firstIndex;
        info.indexCount = static_cast<u32>(mesh.indices.size());
        m_meshInfos.push_back(info);
        vertices.insert(vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
        // Vertex offsets are applied by the GPU from GpuMeshInfo::vertexOffset; do not bake them in.
        indices.insert(indices.end(), mesh.indices.begin(), mesh.indices.end());
    }

    if (m_mergedMesh.vertexBuffer.isValid() || m_mergedMesh.indexBuffer.isValid()) {
        destroyMesh(m_device, m_mergedMesh);
    }
    Result<rhi::BufferHandle> vertexBuffer =
        uploadBuffer(m_device, vertices.data(), vertices.size() * sizeof(Vertex), rhi::BufferUsage::Vertex,
                     "gpu_instances_vertices");
    if (!vertexBuffer) {
        return vertexBuffer.error();
    }
    Result<rhi::BufferHandle> indexBuffer =
        uploadBuffer(m_device, indices.data(), indices.size() * sizeof(u32), rhi::BufferUsage::Index,
                     "gpu_instances_indices");
    if (!indexBuffer) {
        m_device.destroyBuffer(vertexBuffer.value());
        return indexBuffer.error();
    }
    m_mergedMesh = Mesh{vertexBuffer.value(), indexBuffer.value(), static_cast<u32>(indices.size())};

    const usize meshInfoBytes = m_meshInfos.size() * sizeof(GpuMeshInfo);
    if (m_meshBuffer.isValid()) {
        m_device.destroyBuffer(m_meshBuffer);
    }
    const Result<rhi::BufferHandle> meshBuffer =
        m_device.createBuffer({.size = meshInfoBytes,
                               .usage = rhi::BufferUsage::Storage,
                               .memory = rhi::MemoryType::Upload,
                               .debugName = "gpu_instances_mesh_info"});
    if (!meshBuffer) {
        return meshBuffer.error();
    }
    const u32 meshIndex = m_device.bindlessIndex(meshBuffer.value());
    if (meshIndex == rhi::kInvalidBindlessIndex) {
        m_device.destroyBuffer(meshBuffer.value());
        return makeError(ErrorCode::OutOfRange, "mesh info buffer has no bindless index");
    }
    void* mapped = m_device.mapBuffer(meshBuffer.value());
    if (mapped == nullptr) {
        m_device.destroyBuffer(meshBuffer.value());
        return makeError(ErrorCode::OutOfMemory, "could not map the mesh info buffer");
    }
    std::memcpy(mapped, m_meshInfos.data(), meshInfoBytes);
    m_device.flushBuffer(meshBuffer.value());
    m_meshBuffer = meshBuffer.value();
    m_meshBufferIndex = meshIndex;
    return {};
}

Result<void> GpuInstances::upload(std::span<const GpuInstance> instances) {
    if (m_meshBuffer.isValid() == false || m_meshInfos.empty()) {
        return makeError(ErrorCode::InvalidArgument, "GpuInstances::setMeshes must be called before upload");
    }
    for (const GpuInstance& instance : instances) {
        if (instance.meshIndex >= m_meshInfos.size()) {
            return makeError(ErrorCode::InvalidArgument, "GpuInstance::meshIndex is out of range");
        }
    }

    const u32 slotIndex = m_device.frameSlot() % static_cast<u32>(m_slots.size());
    UploadSlot& slot = m_slots[slotIndex];
    const usize instanceBytes = instances.size() * sizeof(GpuInstance);
    if (!slot.buffer.isValid() || slot.capacity < instanceBytes) {
        if (slot.buffer.isValid()) {
            m_device.destroyBuffer(slot.buffer);
            slot = UploadSlot{};
        }
        const usize capacity = std::max<usize>(instanceBytes, sizeof(GpuInstance) * 64u);
        const Result<rhi::BufferHandle> buffer = m_device.createBuffer({.size = capacity,
                                                                        .usage = rhi::BufferUsage::Storage,
                                                                        .memory = rhi::MemoryType::Upload,
                                                                        .debugName = "gpu_instances"});
        if (!buffer) {
            return buffer.error();
        }
        const u32 bindless = m_device.bindlessIndex(buffer.value());
        if (bindless == rhi::kInvalidBindlessIndex) {
            m_device.destroyBuffer(buffer.value());
            return makeError(ErrorCode::OutOfRange, "instance buffer has no bindless index");
        }
        slot.buffer = buffer.value();
        slot.bindlessIndex = bindless;
        slot.capacity = capacity;
    }
    if (instanceBytes > 0) {
        void* mapped = m_device.mapBuffer(slot.buffer);
        if (mapped == nullptr) {
            return makeError(ErrorCode::OutOfMemory, "could not map the instance buffer");
        }
        std::memcpy(mapped, instances.data(), instanceBytes);
        m_device.flushBuffer(slot.buffer);
    }

    const u32 needed = std::max(1u, static_cast<u32>(instances.size()));
    if (m_commandCapacity < needed) {
        const u32 capacity = std::max(needed, m_commandCapacity * 2u);
        if (m_commandBuffer.isValid()) {
            m_device.destroyBuffer(m_commandBuffer);
        }
        const Result<rhi::BufferHandle> commands = m_device.createBuffer(
            {.size = static_cast<usize>(capacity) * sizeof(rhi::DrawIndexedIndirectCommand),
             .usage = rhi::BufferUsage::Storage | rhi::BufferUsage::Indirect | rhi::BufferUsage::CopyDest |
                      rhi::BufferUsage::CopySource,
             .memory = m_options.readback ? rhi::MemoryType::Readback : rhi::MemoryType::GpuOnly,
             .debugName = "gpu_cull_commands"});
        if (!commands) {
            return commands.error();
        }
        const u32 commandsIndex = m_device.bindlessIndex(commands.value());
        if (commandsIndex == rhi::kInvalidBindlessIndex) {
            m_device.destroyBuffer(commands.value());
            return makeError(ErrorCode::OutOfRange, "indirect command buffer has no bindless index");
        }
        m_commandBuffer = commands.value();
        m_commandBufferIndex = commandsIndex;
        m_commandCapacity = capacity;
    }
    if (!m_countBuffer.isValid()) {
        const Result<rhi::BufferHandle> count = m_device.createBuffer(
            {.size = sizeof(u32),
             .usage = rhi::BufferUsage::Storage | rhi::BufferUsage::Indirect | rhi::BufferUsage::CopyDest |
                      rhi::BufferUsage::CopySource,
             .memory = m_options.readback ? rhi::MemoryType::Readback : rhi::MemoryType::GpuOnly,
             .debugName = "gpu_cull_visible_count"});
        if (!count) {
            return count.error();
        }
        const u32 countIndex = m_device.bindlessIndex(count.value());
        if (countIndex == rhi::kInvalidBindlessIndex) {
            m_device.destroyBuffer(count.value());
            return makeError(ErrorCode::OutOfRange, "visible count buffer has no bindless index");
        }
        m_countBuffer = count.value();
        m_countBufferIndex = countIndex;
    }

    m_cpuInstances.assign(instances.begin(), instances.end());
    return {};
}

rhi::BufferHandle GpuInstances::instanceBuffer() const {
    return m_slots[m_device.frameSlot() % static_cast<u32>(m_slots.size())].buffer;
}

u32 GpuInstances::instanceBufferIndex() const {
    return m_slots[m_device.frameSlot() % static_cast<u32>(m_slots.size())].bindlessIndex;
}

}  // namespace spes::render
