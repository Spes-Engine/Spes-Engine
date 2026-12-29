#include <algorithm>
#include <cmath>
#include <limits>

#include "spes/assets/asset_format.h"

namespace spes::assets {
namespace {

constexpr u32 kInvalidSlot = 0xFFFFFFFFu;

Vec3 sub3(const Vec3& a, const Vec3& b) {
    return Vec3(a.x - b.x, a.y - b.y, a.z - b.z);
}

Vec3 scale3(const Vec3& a, f32 s) {
    return Vec3(a.x * s, a.y * s, a.z * s);
}

f32 dot3(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 cross3(const Vec3& a, const Vec3& b) {
    return Vec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

f32 length3(const Vec3& a) {
    return std::sqrt(dot3(a, a));
}

}  // namespace

Result<void> generateMeshletsFromArrays(std::pmr::vector<Meshlet>& meshlets,
                                        std::pmr::vector<u32>& meshletVertices,
                                        std::pmr::vector<u8>& meshletTriangles,
                                        std::span<const Vec3> positions, std::span<const Vec3> normals,
                                        std::span<const u32> indices) {
    (void)normals;  // Cone axes come from triangle winding (CCW front faces), matching backface culling.
    if (positions.empty() || indices.empty() || indices.size() % 3 != 0) {
        return makeError(ErrorCode::InvalidArgument,
                         "meshlet generation needs positions and non-empty triangle indices");
    }
    if (positions.size() > 5'000'000u || indices.size() > 15'000'000u) {
        return makeError(ErrorCode::OutOfRange, "meshlet generation input is too large");
    }
    for (const u32 index : indices) {
        if (static_cast<usize>(index) >= positions.size()) {
            return makeError(ErrorCode::InvalidData, "meshlet generation index is out of range");
        }
    }

    meshlets.clear();
    meshletVertices.clear();
    meshletTriangles.clear();

    auto* const resource = meshlets.get_allocator().resource();
    const usize triCount = indices.size() / 3;
    const usize vertexCount = positions.size();

    std::pmr::vector<Vec3> faceNormals(triCount, Vec3(0.0f, 0.0f, 0.0f), resource);
    for (usize t = 0; t < triCount; ++t) {
        const Vec3 p0 = positions[indices[t * 3u]];
        const Vec3 p1 = positions[indices[t * 3u + 1u]];
        const Vec3 p2 = positions[indices[t * 3u + 2u]];
        const Vec3 n = cross3(sub3(p1, p0), sub3(p2, p0));
        const f32 len = length3(n);
        if (len > 1e-20f) {
            faceNormals[t] = scale3(n, 1.0f / len);
        }
    }

    // CSR vertex -> adjacent triangles adjacency in ascending triangle order (fully deterministic).
    std::pmr::vector<u32> adjCounts(vertexCount, 0u, resource);
    for (const u32 index : indices) {
        adjCounts[index] += 1u;
    }
    std::pmr::vector<u32> adjOffsets(vertexCount + 1u, 0u, resource);
    for (usize v = 0; v < vertexCount; ++v) {
        adjOffsets[v + 1u] = adjOffsets[v] + adjCounts[v];
    }
    std::pmr::vector<u32> adjCursors(vertexCount, 0u, resource);
    std::pmr::vector<u32> adjTris(indices.size(), 0u, resource);
    for (usize t = 0; t < triCount; ++t) {
        for (u32 c = 0; c < 3u; ++c) {
            const u32 v = indices[t * 3u + c];
            const u32 pos = adjOffsets[v] + adjCursors[v];
            adjTris[pos] = static_cast<u32>(t);
            adjCursors[v] += 1u;
        }
    }

    std::pmr::vector<u8> assigned(triCount, 0u, resource);
    std::pmr::vector<u32> localSlotOfVertex(vertexCount, kInvalidSlot, resource);
    std::pmr::vector<u32> candidateStamp(triCount, 0u, resource);
    std::pmr::vector<u32> candidates;
    candidates.reserve(256);
    u32 stampCounter = 0u;

    usize remaining = triCount;
    usize seedCursor = 0u;
    while (remaining > 0u) {
        while (seedCursor < triCount && assigned[seedCursor] != 0u) {
            ++seedCursor;
        }
        if (seedCursor >= triCount) {
            break;  // Defensive; remaining == 0 keeps the loop consistent.
        }

        const usize baseVertex = meshletVertices.size();
        const usize baseTriangle = meshletTriangles.size();
        u32 localVertexCount = 0u;
        u32 localTriCount = 0u;

        auto tryAdd = [&](usize t) -> bool {
            const u32 i0 = indices[t * 3u];
            const u32 i1 = indices[t * 3u + 1u];
            const u32 i2 = indices[t * 3u + 2u];
            const u32 new0 = localSlotOfVertex[i0] == kInvalidSlot ? 1u : 0u;
            const u32 new1 = (localSlotOfVertex[i1] == kInvalidSlot && i1 != i0) ? 1u : 0u;
            const u32 new2 = (localSlotOfVertex[i2] == kInvalidSlot && i2 != i0 && i2 != i1) ? 1u : 0u;
            if (localVertexCount + new0 + new1 + new2 > kMaxMeshletVertices ||
                localTriCount >= kMaxMeshletTriangles) {
                return false;
            }
            const u32 cornerVerts[3] = {i0, i1, i2};
            for (u32 c = 0; c < 3u; ++c) {
                const u32 v = cornerVerts[c];
                u32 slot = localSlotOfVertex[v];
                if (slot == kInvalidSlot) {
                    slot = localVertexCount++;
                    localSlotOfVertex[v] = slot;
                    meshletVertices.push_back(v);
                }
                meshletTriangles.push_back(static_cast<u8>(slot));
            }
            assigned[t] = 1u;
            --remaining;
            ++localTriCount;
            return true;
        };

        if (!tryAdd(seedCursor)) {
            return makeError(ErrorCode::Unknown, "meshlet seed did not fit");
        }

        while (localTriCount < kMaxMeshletTriangles) {
            candidates.clear();
            if (stampCounter == std::numeric_limits<u32>::max()) {
                std::fill(candidateStamp.begin(), candidateStamp.end(), 0u);
                stampCounter = 0u;
            }
            ++stampCounter;
            for (u32 lv = 0; lv < localVertexCount; ++lv) {
                const u32 v = meshletVertices[baseVertex + lv];
                for (u32 ai = adjOffsets[v]; ai < adjOffsets[v + 1u]; ++ai) {
                    const u32 t = adjTris[ai];
                    if (assigned[t] != 0u || candidateStamp[t] == stampCounter) {
                        continue;
                    }
                    candidateStamp[t] = stampCounter;
                    candidates.push_back(t);
                }
            }

            // Average normal of triangles already committed to this meshlet (3 bytes per triangle).
            Vec3 avgNormal(0.0f, 0.0f, 0.0f);
            for (u32 lt = 0; lt < localTriCount; ++lt) {
                const usize corner = baseTriangle + static_cast<usize>(lt) * 3u;
                const u32 s0 = meshletTriangles[corner];
                const u32 s1 = meshletTriangles[corner + 1u];
                const u32 s2 = meshletTriangles[corner + 2u];
                const Vec3& p0 = positions[meshletVertices[baseVertex + s0]];
                const Vec3& p1 = positions[meshletVertices[baseVertex + s1]];
                const Vec3& p2 = positions[meshletVertices[baseVertex + s2]];
                const Vec3 n = cross3(sub3(p1, p0), sub3(p2, p0));
                const f32 len = length3(n);
                if (len > 1e-20f) {
                    const f32 inv = 1.0f / len;
                    avgNormal =
                        Vec3(avgNormal.x + n.x * inv, avgNormal.y + n.y * inv, avgNormal.z + n.z * inv);
                }
            }
            const f32 avgLen = length3(avgNormal);
            if (avgLen > 1e-20f) {
                avgNormal = scale3(avgNormal, 1.0f / avgLen);
            }

            usize bestT = std::numeric_limits<usize>::max();
            f32 bestScore = -std::numeric_limits<f32>::max();
            for (const u32 tcand : candidates) {
                const usize triBase = static_cast<usize>(tcand) * 3u;
                const u32 i0 = indices[triBase];
                const u32 i1 = indices[triBase + 1u];
                const u32 i2 = indices[triBase + 2u];
                const u32 new0 = localSlotOfVertex[i0] == kInvalidSlot ? 1u : 0u;
                const u32 new1 = (localSlotOfVertex[i1] == kInvalidSlot && i1 != i0) ? 1u : 0u;
                const u32 new2 = (localSlotOfVertex[i2] == kInvalidSlot && i2 != i0 && i2 != i1) ? 1u : 0u;
                if (localVertexCount + new0 + new1 + new2 > kMaxMeshletVertices) {
                    continue;
                }
                const u32 shared = (new0 == 0u ? 1u : 0u) + (new1 == 0u && i1 != i0 ? 1u : 0u) +
                                   (new2 == 0u && i2 != i0 && i2 != i1 ? 1u : 0u);
                const f32 score = static_cast<f32>(shared) * 4.0f + dot3(faceNormals[tcand], avgNormal);
                if (bestT == std::numeric_limits<usize>::max() || score > bestScore ||
                    (score == bestScore && tcand < bestT)) {
                    bestScore = score;
                    bestT = tcand;
                }
            }

            if (bestT == std::numeric_limits<usize>::max()) {
                break;  // No adjacent unassigned triangle fits; close this meshlet.
            }
            (void)tryAdd(bestT);
        }

        // Bounding sphere: vertex centroid with exact maximum distance radius.
        Vec3 center(0.0f, 0.0f, 0.0f);
        for (u32 lv = 0; lv < localVertexCount; ++lv) {
            const Vec3& p = positions[meshletVertices[baseVertex + lv]];
            center = Vec3(center.x + p.x, center.y + p.y, center.z + p.z);
        }
        center = scale3(center, 1.0f / static_cast<f32>(localVertexCount));
        f32 radius = 0.0f;
        for (u32 lv = 0; lv < localVertexCount; ++lv) {
            const f32 d = length3(sub3(positions[meshletVertices[baseVertex + lv]], center));
            radius = std::max(radius, d);
        }

        // Normal cone from unit face normals of this meshlet's triangles.
        Vec3 coneSum(0.0f, 0.0f, 0.0f);
        for (u32 lt = 0; lt < localTriCount; ++lt) {
            const usize corner = baseTriangle + static_cast<usize>(lt) * 3u;
            const Vec3& p0 = positions[meshletVertices[baseVertex + meshletTriangles[corner]]];
            const Vec3& p1 = positions[meshletVertices[baseVertex + meshletTriangles[corner + 1u]]];
            const Vec3& p2 = positions[meshletVertices[baseVertex + meshletTriangles[corner + 2u]]];
            const Vec3 n = cross3(sub3(p1, p0), sub3(p2, p0));
            coneSum = Vec3(coneSum.x + n.x, coneSum.y + n.y, coneSum.z + n.z);
        }
        Vec4 cone(0.0f, 1.0f, 0.0f, 2.0f);
        const f32 coneSumLen = length3(coneSum);
        if (coneSumLen > 1e-20f) {
            const Vec3 axis = scale3(coneSum, 1.0f / coneSumLen);
            f32 minCos = 1.0f;
            for (u32 lt = 0; lt < localTriCount; ++lt) {
                const usize corner = baseTriangle + static_cast<usize>(lt) * 3u;
                const Vec3& p0 = positions[meshletVertices[baseVertex + meshletTriangles[corner]]];
                const Vec3& p1 = positions[meshletVertices[baseVertex + meshletTriangles[corner + 1u]]];
                const Vec3& p2 = positions[meshletVertices[baseVertex + meshletTriangles[corner + 2u]]];
                const Vec3 n = cross3(sub3(p1, p0), sub3(p2, p0));
                const f32 len = length3(n);
                if (len > 1e-20f) {
                    minCos = std::min(minCos, dot3(axis, scale3(n, 1.0f / len)));
                }
            }
            if (minCos >= 0.0f) {
                const f32 sinMaxAngle = std::sqrt(std::max(0.0f, 1.0f - minCos * minCos));
                cone = Vec4(axis.x, axis.y, axis.z, std::min(sinMaxAngle, 0.999999f));
            }
        }

        meshlets.push_back(Meshlet{static_cast<u32>(baseVertex), static_cast<u32>(baseTriangle),
                                   localVertexCount, localTriCount,
                                   Vec4(center.x, center.y, center.z, radius), cone});

        for (u32 lv = 0; lv < localVertexCount; ++lv) {
            localSlotOfVertex[meshletVertices[baseVertex + lv]] = kInvalidSlot;
        }
    }

    return {};
}

Result<void> generateMeshlets(MeshAsset& mesh) {
    std::pmr::memory_resource* const resource = mesh.meshlets.get_allocator().resource();
    std::pmr::vector<Vec3> positions(mesh.vertices.size(), Vec3{}, resource);
    std::pmr::vector<Vec3> normals(mesh.vertices.size(), Vec3{}, resource);
    for (usize i = 0; i < mesh.vertices.size(); ++i) {
        positions[i] = mesh.vertices[i].position;
        normals[i] = mesh.vertices[i].normal;
    }
    return generateMeshletsFromArrays(mesh.meshlets, mesh.meshletVertices, mesh.meshletTriangles, positions,
                                      normals, mesh.indices);
}

}  // namespace spes::assets
