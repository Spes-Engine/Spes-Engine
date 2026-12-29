#include "spes/render/gpu_instances.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "spes/render/upload.h"
#include "spes/rhi/types.h"

namespace spes::render {
namespace {

void destroyTrackedBuffer(rhi::Device& device, rhi::BufferHandle& handle, u32* bindlessIndex = nullptr) {
    if (handle.isValid()) {
        device.destroyBuffer(handle);
        handle = {};
    }
    if (bindlessIndex != nullptr) {
        *bindlessIndex = rhi::kInvalidBindlessIndex;
    }
}

Result<rhi::BufferHandle> createMappedStorage(rhi::Device& device, const void* data, usize bytes,
                                              u32& bindlessOut, const char* debugName) {
    const Result<rhi::BufferHandle> buffer = device.createBuffer({.size = std::max<usize>(bytes, 16u),
                                                                  .usage = rhi::BufferUsage::Storage,
                                                                  .memory = rhi::MemoryType::Upload,
                                                                  .debugName = debugName});
    if (!buffer) {
        return buffer.error();
    }
    const u32 idx = device.bindlessIndex(buffer.value());
    if (idx == rhi::kInvalidBindlessIndex) {
        device.destroyBuffer(buffer.value());
        return makeError(ErrorCode::OutOfRange, "storage buffer has no bindless index");
    }
    void* mapped = device.mapBuffer(buffer.value());
    if (mapped == nullptr) {
        device.destroyBuffer(buffer.value());
        return makeError(ErrorCode::OutOfMemory, "could not map storage buffer");
    }
    if (bytes > 0) {
        std::memcpy(mapped, data, bytes);
        device.flushBuffer(buffer.value());
    }
    bindlessOut = idx;
    return buffer.value();
}

bool validLocalMeshlets(const MeshData& mesh) {
    if (mesh.meshletVertices.size() > mesh.vertices.size() * assets::kMaxMeshletVertices) {
        return false;
    }
    for (const assets::Meshlet& ml : mesh.meshlets) {
        if (ml.vertexCount == 0 || ml.vertexCount > assets::kMaxMeshletVertices || ml.triangleCount == 0 ||
            ml.triangleCount > assets::kMaxMeshletTriangles || ml.triangleOffset % 3u != 0) {
            return false;
        }
        const usize vEnd = static_cast<usize>(ml.vertexOffset) + ml.vertexCount;
        const usize tEnd = static_cast<usize>(ml.triangleOffset) + static_cast<usize>(ml.triangleCount) * 3u;
        if (vEnd > mesh.meshletVertices.size() || tEnd > mesh.meshletTriangles.size()) {
            return false;
        }
        for (usize k = static_cast<usize>(ml.triangleOffset); k < tEnd; ++k) {
            if (mesh.meshletTriangles[k] >= ml.vertexCount) {
                return false;
            }
        }
    }
    if (mesh.meshletVertices.empty()) {
        return false;
    }
    for (const u32 v : mesh.meshletVertices) {
        if (static_cast<usize>(v) >= mesh.vertices.size()) {
            return false;
        }
    }
    return true;
}

}  // namespace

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
      m_cpuInstances(&resource), m_slots(&resource), m_gpuMeshlets(&resource), m_meshMeshletRanges(&resource),
      m_meshletVertIndices(&resource), m_meshletPackedTris(&resource), m_cpuCandidates(&resource),
      m_meshletFlatFirstIndices(&resource), m_meshletCandidateSlots(&resource) {
    m_slots.resize(std::max(1u, device.framesInFlight()));
    m_meshletCandidateSlots.resize(m_slots.size());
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
    for (UploadSlot& slot : m_meshletCandidateSlots) {
        destroyTrackedBuffer(m_device, slot.buffer);
        slot = UploadSlot{};
    }
    destroyTrackedBuffer(m_device, m_meshletVisibleBuffer, &m_meshletVisibleBufferIndex);
    destroyTrackedBuffer(m_device, m_meshletCommandBuffer, &m_meshletCommandBufferIndex);
    destroyTrackedBuffer(m_device, m_meshletCountBuffer, &m_meshletCountBufferIndex);
    m_meshletCommandCapacity = 0;
    destroyMeshletStaticBuffers();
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

void GpuInstances::destroyMeshletStaticBuffers() {
    destroyTrackedBuffer(m_device, m_meshletTableBuffer, &m_meshletTableBufferIndex);
    destroyTrackedBuffer(m_device, m_meshletVertIndexBuffer, &m_meshletVertIndexBufferIndex);
    destroyTrackedBuffer(m_device, m_meshletPackedTriBuffer, &m_meshletPackedTriBufferIndex);
    destroyTrackedBuffer(m_device, m_meshletSourceVertexBuffer, &m_meshletSourceVertexBufferIndex);
    destroyTrackedBuffer(m_device, m_meshletFlatIndexBuffer);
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

    // Build meshlet tables (meshlet records, unique local vertex indices, packed triangle words and
    // flat fallback index list) plus per-mesh ranges for candidate expansion.
    m_gpuMeshlets.clear();
    m_meshMeshletRanges.clear();
    m_meshletVertIndices.clear();
    m_meshletPackedTris.clear();
    m_meshletFlatFirstIndices.clear();
    std::pmr::vector<u32> flatIndices(&m_resource);
    std::pmr::vector<assets::Meshlet> localMeshlets(&m_resource);
    std::pmr::vector<u32> localMlVerts(&m_resource);
    std::pmr::vector<u8> localMlTris(&m_resource);
    std::pmr::vector<Vec3> positions(&m_resource);

    for (const MeshData& mesh : meshes) {
        localMeshlets.clear();
        localMlVerts.clear();
        localMlTris.clear();
        if (!mesh.meshlets.empty()) {
            if (!validLocalMeshlets(mesh)) {
                return makeError(ErrorCode::InvalidData, "MeshData has invalid meshlets");
            }
            localMeshlets.assign(mesh.meshlets.begin(), mesh.meshlets.end());
            localMlVerts.assign(mesh.meshletVertices.begin(), mesh.meshletVertices.end());
            localMlTris.assign(mesh.meshletTriangles.begin(), mesh.meshletTriangles.end());
        } else {
            positions.clear();
            positions.reserve(mesh.vertices.size());
            for (const Vertex& v : mesh.vertices) {
                positions.push_back(v.position);
            }
            const Result<void> generated = assets::generateMeshletsFromArrays(
                localMeshlets, localMlVerts, localMlTris, positions, {}, mesh.indices);
            if (!generated) {
                return generated.error();
            }
        }

        const u32 baseMlVert = static_cast<u32>(m_meshletVertIndices.size());
        const u32 baseTriByte = static_cast<u32>(m_meshletPackedTris.size() * 3u);
        m_meshMeshletRanges.push_back(
            MeshMeshletRange{static_cast<u32>(m_gpuMeshlets.size()), static_cast<u32>(localMeshlets.size())});
        for (const assets::Meshlet& ml : localMeshlets) {
            assets::Meshlet gm = ml;
            gm.vertexOffset = baseMlVert + ml.vertexOffset;
            gm.triangleOffset = baseTriByte + ml.triangleOffset;
            m_gpuMeshlets.push_back(gm);
            m_meshletFlatFirstIndices.push_back(static_cast<u32>(flatIndices.size()));
            const usize tBytes = static_cast<usize>(ml.triangleCount) * 3u;
            for (usize k = 0; k < tBytes; k += 3u) {
                const usize corner = static_cast<usize>(ml.triangleOffset) + k;
                const u32 s0 = static_cast<u32>(localMlTris[corner]);
                const u32 s1 = static_cast<u32>(localMlTris[corner + 1u]);
                const u32 s2 = static_cast<u32>(localMlTris[corner + 2u]);
                m_meshletPackedTris.push_back(s0 | (s1 << 8u) | (s2 << 16u));
                const usize vBase = static_cast<usize>(ml.vertexOffset);
                flatIndices.push_back(localMlVerts[vBase + s0]);
                flatIndices.push_back(localMlVerts[vBase + s1]);
                flatIndices.push_back(localMlVerts[vBase + s2]);
            }
        }
        m_meshletVertIndices.insert(m_meshletVertIndices.end(), localMlVerts.begin(), localMlVerts.end());
    }

    destroyMeshletStaticBuffers();
    const Result<rhi::BufferHandle> mlTable =
        createMappedStorage(m_device, m_gpuMeshlets.data(), m_gpuMeshlets.size() * sizeof(assets::Meshlet),
                            m_meshletTableBufferIndex, "meshlet_table");
    if (!mlTable) {
        return mlTable.error();
    }
    m_meshletTableBuffer = mlTable.value();

    const Result<rhi::BufferHandle> mlVertIdx =
        createMappedStorage(m_device, m_meshletVertIndices.data(), m_meshletVertIndices.size() * sizeof(u32),
                            m_meshletVertIndexBufferIndex, "meshlet_vert_indices");
    if (!mlVertIdx) {
        return mlVertIdx.error();
    }
    m_meshletVertIndexBuffer = mlVertIdx.value();

    const Result<rhi::BufferHandle> mlPacked =
        createMappedStorage(m_device, m_meshletPackedTris.data(), m_meshletPackedTris.size() * sizeof(u32),
                            m_meshletPackedTriBufferIndex, "meshlet_packed_tris");
    if (!mlPacked) {
        return mlPacked.error();
    }
    m_meshletPackedTriBuffer = mlPacked.value();

    const Result<rhi::BufferHandle> mlSrc =
        createMappedStorage(m_device, vertices.data(), vertices.size() * sizeof(Vertex),
                            m_meshletSourceVertexBufferIndex, "meshlet_source_verts");
    if (!mlSrc) {
        return mlSrc.error();
    }
    m_meshletSourceVertexBuffer = mlSrc.value();

    const Result<rhi::BufferHandle> mlFlat =
        uploadBuffer(m_device, flatIndices.data(), flatIndices.size() * sizeof(u32), rhi::BufferUsage::Index,
                     "meshlet_flat_indices");
    if (!mlFlat) {
        return mlFlat.error();
    }
    m_meshletFlatIndexBuffer = mlFlat.value();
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
    if (instances.data() != m_cpuInstances.data()) {
        m_cpuInstances.assign(instances.begin(), instances.end());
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

    // Build world-space meshlet candidates (instance-major, meshlet-local order) and upload them to
    // this frame slot's persistent Storage buffer.
    m_cpuCandidates.clear();
    const auto colLenSq = [](const Vec4& c) { return c.x * c.x + c.y * c.y + c.z * c.z; };
    for (u32 i = 0; i < static_cast<u32>(m_cpuInstances.size()); ++i) {
        const GpuInstance& inst = m_cpuInstances[i];
        const MeshMeshletRange range = m_meshMeshletRanges[inst.meshIndex];
        const Mat4 model(inst.modelCols[0], inst.modelCols[1], inst.modelCols[2], inst.modelCols[3]);
        const f32 l0 = colLenSq(model.cols[0]);
        const f32 l1 = colLenSq(model.cols[1]);
        const f32 l2 = colLenSq(model.cols[2]);
        const f32 maxScale = std::sqrt(std::max(l0, std::max(l1, l2)));
        const f32 maxSq = maxScale * maxScale;
        const f32 tol = maxSq * 1e-3f;
        const Vec4 c0 = model.cols[0];
        const Vec4 c1 = model.cols[1];
        const Vec4 c2 = model.cols[2];
        const f32 det = c0.x * (c1.y * c2.z - c1.z * c2.y) - c1.x * (c0.y * c2.z - c0.z * c2.y) +
                        c2.x * (c0.y * c1.z - c0.z * c1.y);
        // Cone culling is only exact under rotation + uniform positive scale without shear.
        const bool coneOk = maxScale > 1e-6f && maxSq > 0.0f && std::fabs(l0 - l1) <= tol &&
                            std::fabs(l1 - l2) <= tol && std::fabs(l0 - l2) <= tol && det > 0.0f;
        for (u32 local = 0; local < range.meshletCount; ++local) {
            const u32 gIdx = range.firstMeshlet + local;
            const assets::Meshlet& ml = m_gpuMeshlets[gIdx];
            const Vec4 wc = model * Vec4(ml.boundingSphere.x, ml.boundingSphere.y, ml.boundingSphere.z, 1.0f);
            GpuMeshletCandidate cand{};
            cand.worldSphere = Vec4(wc.x, wc.y, wc.z, ml.boundingSphere.w * maxScale);
            if (coneOk && ml.cone.w <= 1.0f) {
                const Vec4 wa = model * Vec4(ml.cone.x, ml.cone.y, ml.cone.z, 0.0f);
                const f32 alen = std::sqrt(wa.x * wa.x + wa.y * wa.y + wa.z * wa.z);
                if (alen > 1e-12f) {
                    cand.worldCone = Vec4(wa.x / alen, wa.y / alen, wa.z / alen, ml.cone.w);
                }
            }
            cand.instanceIndex = i;
            cand.meshletIndex = gIdx;
            cand.triangleCount = ml.triangleCount;
            cand.flatFirstIndex = m_meshletFlatFirstIndices[gIdx];
            cand.vertexOffset = m_meshInfos[inst.meshIndex].vertexOffset;
            m_cpuCandidates.push_back(cand);
        }
    }

    const usize candidateBytes = m_cpuCandidates.size() * sizeof(GpuMeshletCandidate);
    UploadSlot& candSlot = m_meshletCandidateSlots[slotIndex];
    if (!candSlot.buffer.isValid() || candSlot.capacity < candidateBytes) {
        destroyTrackedBuffer(m_device, candSlot.buffer);
        candSlot = UploadSlot{};
        const usize capacity = std::max<usize>(candidateBytes, sizeof(GpuMeshletCandidate) * 64u);
        const Result<rhi::BufferHandle> buffer = m_device.createBuffer({.size = capacity,
                                                                        .usage = rhi::BufferUsage::Storage,
                                                                        .memory = rhi::MemoryType::Upload,
                                                                        .debugName = "meshlet_candidates"});
        if (!buffer) {
            return buffer.error();
        }
        const u32 bindless = m_device.bindlessIndex(buffer.value());
        if (bindless == rhi::kInvalidBindlessIndex) {
            m_device.destroyBuffer(buffer.value());
            return makeError(ErrorCode::OutOfRange, "meshlet candidate buffer has no bindless index");
        }
        candSlot.buffer = buffer.value();
        candSlot.bindlessIndex = bindless;
        candSlot.capacity = capacity;
    }
    if (candidateBytes > 0) {
        void* mapped = m_device.mapBuffer(candSlot.buffer);
        if (mapped == nullptr) {
            return makeError(ErrorCode::OutOfMemory, "could not map the meshlet candidate buffer");
        }
        std::memcpy(mapped, m_cpuCandidates.data(), candidateBytes);
        m_device.flushBuffer(candSlot.buffer);
    }

    const u32 mlNeeded = std::max(1u, static_cast<u32>(m_cpuCandidates.size()));
    if (m_meshletCommandCapacity < mlNeeded) {
        const u32 capacity = std::max(mlNeeded, m_meshletCommandCapacity * 2u);
        destroyTrackedBuffer(m_device, m_meshletVisibleBuffer, &m_meshletVisibleBufferIndex);
        const Result<rhi::BufferHandle> visible = m_device.createBuffer(
            {.size = static_cast<usize>(capacity) * sizeof(u32),
             .usage = rhi::BufferUsage::Storage | rhi::BufferUsage::CopyDest | rhi::BufferUsage::CopySource,
             .memory = m_options.readback ? rhi::MemoryType::Readback : rhi::MemoryType::GpuOnly,
             .debugName = "meshlet_visible_indices"});
        if (!visible) {
            return visible.error();
        }
        const u32 visibleIndex = m_device.bindlessIndex(visible.value());
        if (visibleIndex == rhi::kInvalidBindlessIndex) {
            m_device.destroyBuffer(visible.value());
            return makeError(ErrorCode::OutOfRange, "meshlet visible buffer has no bindless index");
        }
        m_meshletVisibleBuffer = visible.value();
        m_meshletVisibleBufferIndex = visibleIndex;

        destroyTrackedBuffer(m_device, m_meshletCommandBuffer, &m_meshletCommandBufferIndex);
        const Result<rhi::BufferHandle> commands = m_device.createBuffer(
            {.size = static_cast<usize>(capacity) * sizeof(rhi::DrawIndexedIndirectCommand),
             .usage = rhi::BufferUsage::Storage | rhi::BufferUsage::Indirect | rhi::BufferUsage::CopyDest |
                      rhi::BufferUsage::CopySource,
             .memory = m_options.readback ? rhi::MemoryType::Readback : rhi::MemoryType::GpuOnly,
             .debugName = "meshlet_cull_commands"});
        if (!commands) {
            return commands.error();
        }
        const u32 commandsIndex = m_device.bindlessIndex(commands.value());
        if (commandsIndex == rhi::kInvalidBindlessIndex) {
            m_device.destroyBuffer(commands.value());
            return makeError(ErrorCode::OutOfRange, "meshlet command buffer has no bindless index");
        }
        m_meshletCommandBuffer = commands.value();
        m_meshletCommandBufferIndex = commandsIndex;
        m_meshletCommandCapacity = capacity;
    }
    if (!m_meshletCountBuffer.isValid()) {
        const Result<rhi::BufferHandle> count = m_device.createBuffer(
            {.size = sizeof(u32),
             .usage = rhi::BufferUsage::Storage | rhi::BufferUsage::Indirect | rhi::BufferUsage::CopyDest |
                      rhi::BufferUsage::CopySource,
             .memory = m_options.readback ? rhi::MemoryType::Readback : rhi::MemoryType::GpuOnly,
             .debugName = "meshlet_visible_count"});
        if (!count) {
            return count.error();
        }
        const u32 countIndex = m_device.bindlessIndex(count.value());
        if (countIndex == rhi::kInvalidBindlessIndex) {
            m_device.destroyBuffer(count.value());
            return makeError(ErrorCode::OutOfRange, "meshlet count buffer has no bindless index");
        }
        m_meshletCountBuffer = count.value();
        m_meshletCountBufferIndex = countIndex;
    }
    return {};
}

rhi::BufferHandle GpuInstances::instanceBuffer() const {
    return m_slots[m_device.frameSlot() % static_cast<u32>(m_slots.size())].buffer;
}

u32 GpuInstances::instanceBufferIndex() const {
    return m_slots[m_device.frameSlot() % static_cast<u32>(m_slots.size())].bindlessIndex;
}

rhi::BufferHandle GpuInstances::meshletCandidateBuffer() const {
    return m_meshletCandidateSlots[m_device.frameSlot() % static_cast<u32>(m_meshletCandidateSlots.size())]
        .buffer;
}

u32 GpuInstances::meshletCandidateBufferIndex() const {
    return m_meshletCandidateSlots[m_device.frameSlot() % static_cast<u32>(m_meshletCandidateSlots.size())]
        .bindlessIndex;
}

}  // namespace spes::render
