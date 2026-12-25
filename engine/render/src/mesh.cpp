#include "spes/render/mesh.h"

#include <cmath>

#include "spes/core/assert.h"
#include "spes/math/scalar.h"
#include "spes/math/vec.h"
#include "spes/render/upload.h"

namespace spes::render {
namespace {

void addQuad(MeshData& data, Vec3 center, Vec3 axisU, Vec3 axisV, Vec3 normal) {
    const u32 base = static_cast<u32>(data.vertices.size());
    const Vec2 uvs[4] = {Vec2(0.0f, 0.0f), Vec2(1.0f, 0.0f), Vec2(1.0f, 1.0f), Vec2(0.0f, 1.0f)};
    const Vec3 corners[4] = {-axisU - axisV, axisU - axisV, axisU + axisV, -axisU + axisV};
    const Vec3 tangent = normalize(axisU);
    for (usize i = 0; i < 4; ++i) {
        data.vertices.push_back(
            {center + corners[i], normal, uvs[i], Vec4(tangent.x, tangent.y, tangent.z, 1.0f)});
    }
    data.indices.push_back(base + 0);
    data.indices.push_back(base + 1);
    data.indices.push_back(base + 2);
    data.indices.push_back(base + 0);
    data.indices.push_back(base + 2);
    data.indices.push_back(base + 3);
}

}  // namespace

MeshData createCubeMeshData(std::pmr::memory_resource& resource) {
    MeshData data(&resource);
    data.vertices.reserve(24);
    data.indices.reserve(36);

    constexpr f32 h = 0.5f;
    // For each face: center, U, V, normal; cross(U, V) == normal, so quad winding is CCW from outside.
    addQuad(data, Vec3(0.0f, 0.0f, h), Vec3(h, 0.0f, 0.0f), Vec3(0.0f, h, 0.0f), Vec3(0.0f, 0.0f, 1.0f));
    addQuad(data, Vec3(0.0f, 0.0f, -h), Vec3(-h, 0.0f, 0.0f), Vec3(0.0f, h, 0.0f), Vec3(0.0f, 0.0f, -1.0f));
    addQuad(data, Vec3(h, 0.0f, 0.0f), Vec3(0.0f, 0.0f, -h), Vec3(0.0f, h, 0.0f), Vec3(1.0f, 0.0f, 0.0f));
    addQuad(data, Vec3(-h, 0.0f, 0.0f), Vec3(0.0f, 0.0f, h), Vec3(0.0f, h, 0.0f), Vec3(-1.0f, 0.0f, 0.0f));
    addQuad(data, Vec3(0.0f, h, 0.0f), Vec3(h, 0.0f, 0.0f), Vec3(0.0f, 0.0f, -h), Vec3(0.0f, 1.0f, 0.0f));
    addQuad(data, Vec3(0.0f, -h, 0.0f), Vec3(h, 0.0f, 0.0f), Vec3(0.0f, 0.0f, h), Vec3(0.0f, -1.0f, 0.0f));
    return data;
}

MeshData createPlaneMeshData(f32 halfExtent, std::pmr::memory_resource& resource) {
    SPES_ASSERT(halfExtent > 0.0f, "plane half extent must be positive");
    MeshData data(&resource);
    addQuad(data, Vec3(0.0f, 0.0f, 0.0f), Vec3(halfExtent, 0.0f, 0.0f), Vec3(0.0f, 0.0f, -halfExtent),
            Vec3(0.0f, 1.0f, 0.0f));
    return data;
}

MeshData createSphereMeshData(f32 radius, u32 segments, u32 rings, std::pmr::memory_resource& resource) {
    SPES_ASSERT(radius > 0.0f && segments >= 3 && rings >= 3, "invalid sphere parameters");
    MeshData data(&resource);
    data.vertices.reserve(static_cast<usize>(segments + 1u) * (rings + 1u));
    data.indices.reserve(static_cast<usize>(segments) * rings * 6u);

    for (u32 r = 0; r <= rings; ++r) {
        const f32 v = static_cast<f32>(r) / static_cast<f32>(rings);
        const f32 phi = v * kPi;
        const f32 sinPhi = std::sin(phi);
        const f32 cosPhi = std::cos(phi);
        for (u32 s = 0; s <= segments; ++s) {
            const f32 u = static_cast<f32>(s) / static_cast<f32>(segments);
            const f32 theta = u * kTwoPi;
            const f32 sinTheta = std::sin(theta);
            const f32 cosTheta = std::cos(theta);
            const Vec3 normal(sinPhi * cosTheta, cosPhi, sinPhi * sinTheta);
            const Vec3 tangent(-sinTheta, 0.0f, cosTheta);
            data.vertices.push_back(
                {normal * radius, normal, Vec2(u, v), Vec4(tangent.x, tangent.y, tangent.z, 1.0f)});
        }
    }
    const u32 stride = segments + 1u;
    for (u32 r = 0; r < rings; ++r) {
        for (u32 s = 0; s < segments; ++s) {
            const u32 a = r * stride + s;
            const u32 b = a + 1u;
            const u32 c = a + stride + 1u;
            const u32 d = a + stride;
            data.indices.push_back(a);
            data.indices.push_back(b);
            data.indices.push_back(c);
            data.indices.push_back(a);
            data.indices.push_back(c);
            data.indices.push_back(d);
        }
    }
    return data;
}

Result<Mesh> uploadMesh(rhi::Device& device, const MeshData& data, const char* debugName) {
    SPES_ASSERT(!data.vertices.empty() && !data.indices.empty(), "cannot upload an empty mesh");
    const Result<rhi::BufferHandle> vertexResult =
        uploadBuffer(device, data.vertices.data(), data.vertices.size() * sizeof(Vertex),
                     rhi::BufferUsage::Vertex, debugName);
    if (!vertexResult) {
        return vertexResult.error();
    }
    const Result<rhi::BufferHandle> indexResult = uploadBuffer(
        device, data.indices.data(), data.indices.size() * sizeof(u32), rhi::BufferUsage::Index, debugName);
    if (!indexResult) {
        device.destroyBuffer(vertexResult.value());
        return indexResult.error();
    }
    return Mesh{vertexResult.value(), indexResult.value(), static_cast<u32>(data.indices.size())};
}

void destroyMesh(rhi::Device& device, Mesh& mesh) {
    device.destroyBuffer(mesh.vertexBuffer);
    device.destroyBuffer(mesh.indexBuffer);
    mesh = Mesh{};
}

MeshPushConstants makeMeshPushConstants(const Mat4& mvp, const Mat4& model, u32 textureIndex,
                                        u32 samplerIndex) {
    return MeshPushConstants{.mvp = mvp,
                             .rot0 = Vec4(model(0, 0), model(0, 1), model(0, 2), 0.0f),
                             .rot1 = Vec4(model(1, 0), model(1, 1), model(1, 2), 0.0f),
                             .rot2 = Vec4(model(2, 0), model(2, 1), model(2, 2), 0.0f),
                             .textureIndex = textureIndex,
                             .samplerIndex = samplerIndex};
}

}  // namespace spes::render
