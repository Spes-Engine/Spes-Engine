#pragma once

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "spes/core/content_id.h"
#include "spes/core/result.h"
#include "spes/core/types.h"
#include "spes/math/vec.h"

namespace spes::assets {

using AssetId = u64;
// Version shared by texture, material and model containers. Mesh containers carry their own
// version (kMeshFormatVersion) because mesh v3 appends a meshlet section.
constexpr u32 kAssetFormatVersion = 2;
constexpr u32 kLegacyMeshFormatVersion = 2;
constexpr u32 kMeshFormatVersion = 3;

constexpr u32 kMaxMeshletVertices = 64;
constexpr u32 kMaxMeshletTriangles = 124;

// Vertex layout flags stored in the mesh header. Only the interleaved 48-byte
// {position, normal, uv, tangent} layout is supported in v2 and v3.
constexpr u32 kVertexLayoutPosition = 1u << 0u;
constexpr u32 kVertexLayoutNormal = 1u << 1u;
constexpr u32 kVertexLayoutUv0 = 1u << 2u;
constexpr u32 kVertexLayoutTangent = 1u << 3u;
constexpr u32 kVertexLayoutCurrent =
    kVertexLayoutPosition | kVertexLayoutNormal | kVertexLayoutUv0 | kVertexLayoutTangent;

enum class AssetType : u8 { Unknown = 0, Mesh = 1, Texture = 2, Material = 3, Model = 4 };

enum class TexturePixelFormat : u8 { RGBA8Unorm = 0, RGBA8Srgb = 1 };
enum class AlphaMode : u8 { Opaque = 0, Mask = 1, Blend = 2 };

struct BoundingBox {
    Vec3 min{0.0f, 0.0f, 0.0f};
    Vec3 max{0.0f, 0.0f, 0.0f};
};

struct MeshVertex {
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
    Vec4 tangent;  // xyz = unit tangent along +U, w = handedness (+1 or -1)
};
static_assert(sizeof(MeshVertex) == 48, "unexpected mesh vertex size");

// One meshlet (48 bytes, std430 layout). Triangles reference local vertex slots 0..vertexCount-1;
// meshletVertices[vertexOffset + localSlot] gives the mesh-level u32 vertex index. Normal cone:
// cone.xyz is the unit cone axis in local space and cone.w is sin(maxAngle) when maxAngle < 90 deg,
// or 2.0f to disable cone culling for wide/degenerate cones. A meshlet is backfacing when
// cone.w < 1.0f and dot(normalize(coneAxisWorld), normalize(centerWorld - cameraPosition)) >= cone.w.
struct alignas(16) Meshlet {
    u32 vertexOffset = 0;    // offset into meshletVertices
    u32 triangleOffset = 0;  // byte offset into meshletTriangles (3 bytes per triangle)
    u32 vertexCount = 0;     // <= kMaxMeshletVertices (64)
    u32 triangleCount = 0;   // <= kMaxMeshletTriangles (124)
    Vec4 boundingSphere{};   // xyz = local center, w = radius
    Vec4 cone{0.0f, 1.0f, 0.0f, 2.0f};
};
static_assert(sizeof(Meshlet) == 48, "unexpected meshlet record size");

struct MeshAsset {
    std::pmr::vector<MeshVertex> vertices;
    std::pmr::vector<u32> indices;
    BoundingBox bounds;
    // Populated on v3 decode (empty after a legacy v2 decode) and by generateMeshlets().
    std::pmr::vector<Meshlet> meshlets;
    std::pmr::vector<u32> meshletVertices;
    std::pmr::vector<u8> meshletTriangles;
    explicit MeshAsset(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : vertices(resource), indices(resource), meshlets(resource), meshletVertices(resource),
          meshletTriangles(resource) {}
};

struct TextureMip {
    u32 width = 0;
    u32 height = 0;
    std::pmr::vector<u8> pixels;
    explicit TextureMip(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : pixels(resource) {}
};

struct TextureAsset {
    TexturePixelFormat format = TexturePixelFormat::RGBA8Unorm;
    std::pmr::vector<TextureMip> mips;
    explicit TextureAsset(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : mips(resource) {}
};

struct MaterialAsset {
    Vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    AssetId baseColorTexture = 0;
    f32 metallicFactor = 1.0f;
    f32 roughnessFactor = 1.0f;
    AssetId metallicRoughnessTexture = 0;
    AssetId normalTexture = 0;
    f32 normalScale = 1.0f;
    Vec3 emissiveFactor{0.0f, 0.0f, 0.0f};
    AssetId emissiveTexture = 0;
    AssetId occlusionTexture = 0;
    f32 occlusionStrength = 1.0f;
    AlphaMode alphaMode = AlphaMode::Opaque;
    f32 alphaCutoff = 0.5f;
    bool doubleSided = false;
};

struct ModelInstance {
    AssetId mesh = 0;
    AssetId material = 0;
    f32 world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

struct ModelAsset {
    std::pmr::vector<ModelInstance> instances;
    BoundingBox bounds;
    explicit ModelAsset(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : instances(resource) {}
};

struct BinaryBlob {
    std::pmr::vector<u8> bytes;
    explicit BinaryBlob(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : bytes(resource) {}
};

Result<BinaryBlob> encodeMesh(const MeshAsset& mesh);
Result<BinaryBlob> encodeTexture(const TextureAsset& texture);
Result<BinaryBlob> encodeMaterial(const MaterialAsset& material);
Result<BinaryBlob> encodeModel(const ModelAsset& model);

// Fills in MeshVertex::tangent for every vertex using the per-triangle UV-derivative method and
// Gram-Schmidt orthonormalization. Meshes without usable UVs get a fallback tangent perpendicular
// to the normal with handedness +1.
Result<void> generateTangents(std::pmr::vector<MeshVertex>& vertices, const std::pmr::vector<u32>& indices);

// Deterministic greedy meshlet generator. Partitions all indices.size() / 3 triangles into clusters
// of at most 64 vertices and 124 triangles without modifying vertex or index order. Output arrays
// must have their backing memory_resource already set.
Result<void> generateMeshlets(MeshAsset& mesh);
Result<void> generateMeshletsFromArrays(std::pmr::vector<Meshlet>& meshlets,
                                        std::pmr::vector<u32>& meshletVertices,
                                        std::pmr::vector<u8>& meshletTriangles,
                                        std::span<const Vec3> positions, std::span<const Vec3> normals,
                                        std::span<const u32> indices);

Result<MeshAsset> decodeMesh(std::span<const u8> bytes, std::pmr::memory_resource& resource);
Result<TextureAsset> decodeTexture(std::span<const u8> bytes, std::pmr::memory_resource& resource);
Result<MaterialAsset> decodeMaterial(std::span<const u8> bytes);
Result<ModelAsset> decodeModel(std::span<const u8> bytes, std::pmr::memory_resource& resource);

AssetId assetIdFromName(std::string_view name);
const char* assetTypeName(AssetType type);
Result<AssetType> assetTypeFromName(std::string_view name);

}  // namespace spes::assets
