#include "spes/assets/asset_format.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace spes::assets {
namespace {

// Magic numbers are the ASCII bytes in file order, read as little-endian u32.
constexpr u32 kMeshMagic = 0x4d455053u;   // "SPEM"
constexpr u32 kTexMagic = 0x58455053u;    // "SPEX"
constexpr u32 kMatMagic = 0x54414d53u;    // "SMAT"
constexpr u32 kModelMagic = 0x4c4d5053u;  // "SPML"

constexpr usize kMaxVertices = 5'000'000;
constexpr usize kMaxIndices = 15'000'000;
constexpr usize kMaxMips = 16;
constexpr u32 kMaxTextureDimension = 8192;
constexpr usize kMaxInstances = 100'000;

class Writer {
public:
    explicit Writer(std::pmr::memory_resource* resource) : m_bytes(resource) {}
    std::pmr::vector<u8>& bytes() { return m_bytes; }

    void u8v(u8 v) { m_bytes.push_back(v); }
    void u32v(u32 v) {
        u8 b[4] = {static_cast<u8>(v & 0xffu), static_cast<u8>((v >> 8u) & 0xffu),
                   static_cast<u8>((v >> 16u) & 0xffu), static_cast<u8>((v >> 24u) & 0xffu)};
        m_bytes.insert(m_bytes.end(), b, b + 4);
    }
    void u64v(u64 v) {
        for (int i = 0; i < 8; ++i) {
            m_bytes.push_back(static_cast<u8>((v >> (static_cast<u32>(i) * 8u)) & 0xffu));
        }
    }
    void f32v(f32 v) {
        static_assert(sizeof(f32) == sizeof(u32));
        u32 bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        u32v(bits);
    }
    void bytesSpan(std::span<const u8> data) { m_bytes.insert(m_bytes.end(), data.begin(), data.end()); }
    void vec3(const Vec3& v) {
        f32v(v.x);
        f32v(v.y);
        f32v(v.z);
    }
    void vec4(const Vec4& v) {
        f32v(v.x);
        f32v(v.y);
        f32v(v.z);
        f32v(v.w);
    }

private:
    std::pmr::vector<u8> m_bytes;
};

class Reader {
public:
    explicit Reader(std::span<const u8> bytes) : m_bytes(bytes) {}

    bool ok() const { return m_ok && m_offset <= m_bytes.size(); }
    usize remaining() const { return m_bytes.size() - m_offset; }

    Result<u8> u8v() {
        if (m_offset + 1 > m_bytes.size()) {
            m_ok = false;
            return makeError(ErrorCode::InvalidData, "asset is truncated");
        }
        return m_bytes[m_offset++];
    }
    Result<u32> u32v() {
        if (m_offset + 4 > m_bytes.size()) {
            m_ok = false;
            return makeError(ErrorCode::InvalidData, "asset is truncated");
        }
        const u32 v = static_cast<u32>(m_bytes[m_offset]) | (static_cast<u32>(m_bytes[m_offset + 1]) << 8u) |
                      (static_cast<u32>(m_bytes[m_offset + 2]) << 16u) |
                      (static_cast<u32>(m_bytes[m_offset + 3]) << 24u);
        m_offset += 4;
        return v;
    }
    Result<u64> u64v() {
        if (m_offset + 8 > m_bytes.size()) {
            m_ok = false;
            return makeError(ErrorCode::InvalidData, "asset is truncated");
        }
        u64 v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<u64>(m_bytes[m_offset + static_cast<usize>(i)]) << (static_cast<u32>(i) * 8u);
        }
        m_offset += 8;
        return v;
    }
    Result<f32> f32v() {
        const Result<u32> bits = u32v();
        if (!bits) {
            return bits.error();
        }
        f32 v = 0.0f;
        const u32 b = bits.value();
        std::memcpy(&v, &b, sizeof(v));
        if (!std::isfinite(v)) {
            m_ok = false;
            return makeError(ErrorCode::InvalidData, "asset contains a non-finite number");
        }
        return v;
    }
    Result<Vec3> vec3() {
        auto x = f32v();
        auto y = f32v();
        auto z = f32v();
        if (!x || !y || !z) {
            return makeError(ErrorCode::InvalidData, "truncated asset data");
        }
        return Vec3(x.value(), y.value(), z.value());
    }
    Result<Vec4> vec4() {
        auto x = f32v();
        auto y = f32v();
        auto z = f32v();
        auto w = f32v();
        if (!x || !y || !z || !w) {
            return makeError(ErrorCode::InvalidData, "truncated asset data");
        }
        return Vec4(x.value(), y.value(), z.value(), w.value());
    }
    Result<std::span<const u8>> bytesSpan(usize count) {
        if (m_offset > m_bytes.size() || count > m_bytes.size() - m_offset) {
            return fail<std::span<const u8>>();
        }
        auto s = m_bytes.subspan(m_offset, count);
        m_offset += count;
        return s;
    }

private:
    template <typename T = u8> Result<T> fail() {
        m_ok = false;
        return makeError(ErrorCode::InvalidData, "truncated asset data");
    }

    std::span<const u8> m_bytes;
    usize m_offset = 0;
    bool m_ok = true;
};

Result<void> checkHeader(Reader& r, u32 expectedMagic) {
    auto magic = r.u32v();
    auto version = r.u32v();
    if (!magic || !version) {
        return makeError(ErrorCode::InvalidData, "truncated asset header");
    }
    if (magic.value() != expectedMagic) {
        return makeError(ErrorCode::InvalidData, "invalid asset magic");
    }
    if (version.value() != kAssetFormatVersion) {
        return makeError(ErrorCode::Unsupported, "unsupported asset version");
    }
    return {};
}

bool finiteVec4(const Vec4& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}

// Validates meshlet records, vertex indices and 8-bit local triangle indices against mesh limits.
// Offsets must cover both arrays contiguously with no gaps or overlaps, and the meshlets' triangles
// must account for every index of the mesh (3 local indices per mesh index).
Result<void> validateMeshlets(std::span<const Meshlet> meshlets, std::span<const u32> meshletVertices,
                              std::span<const u8> meshletTriangles, usize vertexCount, usize indexCount) {
    if (meshlets.empty() || meshlets.size() > indexCount || indexCount % 3 != 0) {
        return makeError(ErrorCode::InvalidData, "invalid meshlet count");
    }
    if (meshletTriangles.size() != indexCount || meshletVertices.size() > kMaxIndices) {
        return makeError(ErrorCode::InvalidData, "invalid meshlet index array sizes");
    }
    usize expectedVertexOffset = 0;
    usize expectedTriangleOffset = 0;
    for (const Meshlet& m : meshlets) {
        if (m.vertexCount == 0 || m.vertexCount > kMaxMeshletVertices || m.triangleCount == 0 ||
            m.triangleCount > kMaxMeshletTriangles) {
            return makeError(ErrorCode::InvalidData, "meshlet exceeds vertex or triangle limits");
        }
        if (m.vertexOffset != expectedVertexOffset || m.triangleOffset != expectedTriangleOffset) {
            return makeError(ErrorCode::InvalidData, "meshlet offsets are not contiguous");
        }
        if (m.vertexOffset >= meshletVertices.size() ||
            m.vertexCount > meshletVertices.size() - m.vertexOffset) {
            return makeError(ErrorCode::InvalidData, "meshlet vertex range out of bounds");
        }
        const usize triBytes = static_cast<usize>(m.triangleCount) * 3u;
        if (m.triangleOffset >= meshletTriangles.size() ||
            triBytes > meshletTriangles.size() - m.triangleOffset) {
            return makeError(ErrorCode::InvalidData, "meshlet triangle range out of bounds");
        }
        if (m.boundingSphere.w < 0.0f || !finiteVec4(m.boundingSphere) || !finiteVec4(m.cone)) {
            return makeError(ErrorCode::InvalidData, "invalid meshlet bounds or cone");
        }
        for (u32 i = 0; i < triBytes; ++i) {
            if (meshletTriangles[m.triangleOffset + i] >= m.vertexCount) {
                return makeError(ErrorCode::InvalidData, "meshlet local triangle index out of range");
            }
        }
        expectedVertexOffset += m.vertexCount;
        expectedTriangleOffset += triBytes;
    }
    if (expectedVertexOffset != meshletVertices.size() || expectedTriangleOffset != meshletTriangles.size()) {
        return makeError(ErrorCode::InvalidData, "meshlet arrays not fully covered by records");
    }
    for (const u32 v : meshletVertices) {
        if (static_cast<usize>(v) >= vertexCount) {
            return makeError(ErrorCode::InvalidData, "meshlet vertex index out of range");
        }
    }
    return {};
}

void writeMeshletSection(Writer& w, std::span<const Meshlet> meshlets, std::span<const u32> meshletVertices,
                         std::span<const u8> meshletTriangles) {
    w.u32v(static_cast<u32>(meshlets.size()));
    w.u32v(static_cast<u32>(meshletVertices.size()));
    w.u32v(static_cast<u32>(meshletTriangles.size()));
    for (const Meshlet& m : meshlets) {
        w.u32v(m.vertexOffset);
        w.u32v(m.triangleOffset);
        w.u32v(m.vertexCount);
        w.u32v(m.triangleCount);
        w.vec4(m.boundingSphere);
        w.vec4(m.cone);
    }
    for (const u32 v : meshletVertices) {
        w.u32v(v);
    }
    for (const u8 t : meshletTriangles) {
        w.u8v(t);
    }
}

}  // namespace

AssetId assetIdFromName(std::string_view name) {
    // FNV-1a 64-bit, stable across runs (not content-addressed).
    u64 hash = 14695981039346656037ull;
    for (const char c : name) {
        hash ^= static_cast<u8>(c);
        hash *= 1099511628211ull;
    }
    if (hash == 0) {
        hash = 1;
    }
    return hash;
}

const char* assetTypeName(AssetType type) {
    switch (type) {
    case AssetType::Mesh:
        return "mesh";
    case AssetType::Texture:
        return "texture";
    case AssetType::Material:
        return "material";
    case AssetType::Model:
        return "model";
    case AssetType::Unknown:
        break;
    }
    return "unknown";
}

Result<AssetType> assetTypeFromName(std::string_view name) {
    if (name == "mesh") {
        return AssetType::Mesh;
    }
    if (name == "texture") {
        return AssetType::Texture;
    }
    if (name == "material") {
        return AssetType::Material;
    }
    if (name == "model") {
        return AssetType::Model;
    }
    return makeError(ErrorCode::InvalidData, "unknown asset type");
}

Result<BinaryBlob> encodeMesh(const MeshAsset& mesh) {
    if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0) {
        return makeError(ErrorCode::InvalidArgument, "mesh asset must have vertices and triangle indices");
    }
    if (mesh.vertices.size() > kMaxVertices || mesh.indices.size() > kMaxIndices) {
        return makeError(ErrorCode::OutOfRange, "mesh asset is too large");
    }
    for (const u32 index : mesh.indices) {
        if (static_cast<usize>(index) >= mesh.vertices.size()) {
            return makeError(ErrorCode::InvalidData, "mesh index out of range");
        }
    }

    // v3 files always carry meshlets: use the asset's own meshlets when present, otherwise generate
    // them on encode without touching vertex or index data.
    std::pmr::memory_resource* const resource = mesh.vertices.get_allocator().resource();
    std::pmr::vector<Meshlet> generatedMeshlets(resource);
    std::pmr::vector<u32> generatedVertices(resource);
    std::pmr::vector<u8> generatedTriangles(resource);
    std::span<const Meshlet> meshlets(mesh.meshlets);
    std::span<const u32> meshletVertices(mesh.meshletVertices);
    std::span<const u8> meshletTriangles(mesh.meshletTriangles);
    if (mesh.meshlets.empty()) {
        std::pmr::vector<Vec3> positions(mesh.vertices.size(), Vec3{}, resource);
        std::pmr::vector<Vec3> normals(mesh.vertices.size(), Vec3{}, resource);
        for (usize i = 0; i < mesh.vertices.size(); ++i) {
            positions[i] = mesh.vertices[i].position;
            normals[i] = mesh.vertices[i].normal;
        }
        const Result<void> generated = generateMeshletsFromArrays(
            generatedMeshlets, generatedVertices, generatedTriangles, positions, normals, mesh.indices);
        if (!generated) {
            return generated.error();
        }
        meshlets = generatedMeshlets;
        meshletVertices = generatedVertices;
        meshletTriangles = generatedTriangles;
    }
    if (const Result<void> valid = validateMeshlets(meshlets, meshletVertices, meshletTriangles,
                                                    mesh.vertices.size(), mesh.indices.size());
        !valid) {
        return valid.error();
    }

    BinaryBlob blob(resource);
    Writer w(blob.bytes.get_allocator().resource());
    w.u32v(kMeshMagic);
    w.u32v(kMeshFormatVersion);
    w.u32v(kVertexLayoutCurrent);
    w.u32v(static_cast<u32>(mesh.vertices.size()));
    w.u32v(static_cast<u32>(mesh.indices.size()));
    w.vec3(mesh.bounds.min);
    w.vec3(mesh.bounds.max);
    for (const MeshVertex& v : mesh.vertices) {
        w.vec3(v.position);
        w.vec3(v.normal);
        w.f32v(v.uv.x);
        w.f32v(v.uv.y);
        w.vec4(v.tangent);
    }
    for (const u32 index : mesh.indices) {
        w.u32v(index);
    }
    writeMeshletSection(w, meshlets, meshletVertices, meshletTriangles);
    blob.bytes = std::move(w.bytes());
    return blob;
}

Result<void> generateTangents(std::pmr::vector<MeshVertex>& vertices, const std::pmr::vector<u32>& indices) {
    if (vertices.empty() || indices.size() % 3 != 0) {
        return makeError(ErrorCode::InvalidArgument, "generateTangents needs vertices and triangle indices");
    }
    for (const u32 index : indices) {
        if (index >= vertices.size()) {
            return makeError(ErrorCode::InvalidData, "generateTangents: index out of range");
        }
    }

    std::pmr::vector<Vec3> tangents(vertices.size(), Vec3{}, vertices.get_allocator().resource());
    std::pmr::vector<f32> handedness(vertices.size(), 0.0f, vertices.get_allocator().resource());
    for (usize i = 0; i + 2 < indices.size(); i += 3) {
        const MeshVertex& v0 = vertices[indices[i]];
        const MeshVertex& v1 = vertices[indices[i + 1]];
        const MeshVertex& v2 = vertices[indices[i + 2]];
        const Vec3 e1(v1.position.x - v0.position.x, v1.position.y - v0.position.y,
                      v1.position.z - v0.position.z);
        const Vec3 e2(v2.position.x - v0.position.x, v2.position.y - v0.position.y,
                      v2.position.z - v0.position.z);
        const f32 duv1x = v1.uv.x - v0.uv.x;
        const f32 duv1y = v1.uv.y - v0.uv.y;
        const f32 duv2x = v2.uv.x - v0.uv.x;
        const f32 duv2y = v2.uv.y - v0.uv.y;
        const f32 det = duv1x * duv2y - duv2x * duv1y;
        if (std::abs(det) < 1e-12f) {
            continue;  // degenerate UV triangle
        }
        const f32 invDet = 1.0f / det;
        const Vec3 tangent((e1.x * duv2y - e2.x * duv1y) * invDet, (e1.y * duv2y - e2.y * duv1y) * invDet,
                           (e1.z * duv2y - e2.z * duv1y) * invDet);
        const Vec3 bitangent((e2.x * duv1x - e1.x * duv2x) * invDet, (e2.y * duv1x - e1.y * duv2x) * invDet,
                             (e2.z * duv1x - e1.z * duv2x) * invDet);
        for (usize j = 0; j < 3; ++j) {
            const u32 vi = indices[i + j];
            const Vec3& n = vertices[vi].normal;
            tangents[vi] =
                Vec3(tangents[vi].x + tangent.x, tangents[vi].y + tangent.y, tangents[vi].z + tangent.z);
            handedness[vi] += dot(cross(n, tangent), bitangent);
        }
    }

    for (usize i = 0; i < vertices.size(); ++i) {
        Vec3 n = vertices[i].normal;
        const f32 nLen = length(n);
        n = nLen > 1e-8f ? Vec3(n.x / nLen, n.y / nLen, n.z / nLen) : Vec3(0.0f, 1.0f, 0.0f);
        Vec3 t = tangents[i];
        const f32 proj = dot(n, t);
        t = Vec3(t.x - n.x * proj, t.y - n.y * proj, t.z - n.z * proj);
        if (length(t) < 1e-8f) {
            // No usable UV derivative: pick any unit direction perpendicular to the normal.
            t = std::abs(n.y) < 0.9f ? cross(Vec3(0.0f, 1.0f, 0.0f), n) : cross(Vec3(0.0f, 0.0f, 1.0f), n);
        }
        t = normalize(t);
        const f32 w = handedness[i] >= 0.0f ? 1.0f : -1.0f;
        vertices[i].tangent = Vec4(t.x, t.y, t.z, w);
        // Keep the stored normal consistent with the orthonormalized tangent basis.
        vertices[i].normal = n;
    }
    return {};
}

Result<MeshAsset> decodeMesh(std::span<const u8> bytes, std::pmr::memory_resource& resource) {
    Reader r(bytes);
    auto magic = r.u32v();
    auto versionR = r.u32v();
    if (!magic || !versionR) {
        return makeError(ErrorCode::InvalidData, "truncated mesh asset header");
    }
    if (magic.value() != kMeshMagic) {
        return makeError(ErrorCode::InvalidData, "invalid asset magic");
    }
    const u32 version = versionR.value();
    if (version != kLegacyMeshFormatVersion && version != kMeshFormatVersion) {
        return makeError(ErrorCode::Unsupported, "unsupported mesh format version (expected v2 or v3)");
    }
    auto layoutFlagsR = r.u32v();
    auto vertexCountR = r.u32v();
    auto indexCountR = r.u32v();
    auto minR = r.vec3();
    auto maxR = r.vec3();
    if (!layoutFlagsR || !vertexCountR || !indexCountR || !minR || !maxR) {
        return makeError(ErrorCode::InvalidData, "truncated mesh asset");
    }
    if (layoutFlagsR.value() != kVertexLayoutCurrent) {
        return makeError(ErrorCode::Unsupported, "unsupported mesh vertex layout flags");
    }
    const u32 vertexCount = vertexCountR.value();
    const u32 indexCount = indexCountR.value();
    if (vertexCount == 0 || indexCount == 0 || vertexCount > kMaxVertices || indexCount > kMaxIndices ||
        indexCount % 3 != 0) {
        return makeError(ErrorCode::InvalidData, "invalid mesh asset counts");
    }
    MeshAsset mesh(&resource);
    mesh.bounds.min = minR.value();
    mesh.bounds.max = maxR.value();
    mesh.vertices.resize(vertexCount);
    for (u32 i = 0; i < vertexCount; ++i) {
        auto p = r.vec3();
        auto n = r.vec3();
        auto u = r.f32v();
        auto v = r.f32v();
        auto t = r.vec4();
        if (!p || !n || !u || !v || !t) {
            return makeError(ErrorCode::InvalidData, "truncated mesh vertices");
        }
        mesh.vertices[i] = MeshVertex{p.value(), n.value(), Vec2(u.value(), v.value()), t.value()};
    }
    mesh.indices.resize(indexCount);
    for (u32 i = 0; i < indexCount; ++i) {
        auto idx = r.u32v();
        if (!idx || idx.value() >= vertexCount) {
            return makeError(ErrorCode::InvalidData, "invalid mesh index");
        }
        mesh.indices[i] = idx.value();
    }
    if (version == kLegacyMeshFormatVersion) {
        if (r.remaining() != 0) {
            return makeError(ErrorCode::InvalidData, "mesh asset has trailing data");
        }
        return mesh;
    }

    // v3 meshlet section: counts, 48-byte records, u32 meshlet vertices, u8 local triangle indices.
    auto meshletCountR = r.u32v();
    auto mlVertCountR = r.u32v();
    auto mlTriCountR = r.u32v();
    if (!meshletCountR || !mlVertCountR || !mlTriCountR) {
        return makeError(ErrorCode::InvalidData, "truncated meshlet header");
    }
    const u32 meshletCount = meshletCountR.value();
    const u32 mlVertCount = mlVertCountR.value();
    const u32 mlTriCount = mlTriCountR.value();
    constexpr usize kMeshletRecordBytes = 48;
    if (meshletCount == 0 || meshletCount > indexCount || mlVertCount == 0 || mlVertCount > kMaxIndices ||
        mlTriCount != indexCount || static_cast<usize>(meshletCount) * kMeshletRecordBytes > r.remaining() ||
        static_cast<usize>(mlVertCount) * sizeof(u32) + static_cast<usize>(mlTriCount) >
            r.remaining() - static_cast<usize>(meshletCount) * kMeshletRecordBytes) {
        return makeError(ErrorCode::InvalidData, "invalid meshlet section counts");
    }
    mesh.meshlets.resize(meshletCount);
    for (u32 i = 0; i < meshletCount; ++i) {
        auto vertexOffset = r.u32v();
        auto triangleOffset = r.u32v();
        auto vertexCountM = r.u32v();
        auto triangleCountM = r.u32v();
        auto sphere = r.vec4();
        auto cone = r.vec4();
        if (!vertexOffset || !triangleOffset || !vertexCountM || !triangleCountM || !sphere || !cone) {
            return makeError(ErrorCode::InvalidData, "truncated meshlet records");
        }
        mesh.meshlets[i] = Meshlet{vertexOffset.value(),   triangleOffset.value(), vertexCountM.value(),
                                   triangleCountM.value(), sphere.value(),         cone.value()};
    }
    mesh.meshletVertices.resize(mlVertCount);
    for (u32 i = 0; i < mlVertCount; ++i) {
        auto v = r.u32v();
        if (!v) {
            return makeError(ErrorCode::InvalidData, "truncated meshlet vertex indices");
        }
        mesh.meshletVertices[i] = v.value();
    }
    mesh.meshletTriangles.resize(mlTriCount);
    for (u32 i = 0; i < mlTriCount; ++i) {
        auto t = r.u8v();
        if (!t) {
            return makeError(ErrorCode::InvalidData, "truncated meshlet triangle indices");
        }
        mesh.meshletTriangles[i] = t.value();
    }
    if (r.remaining() != 0) {
        return makeError(ErrorCode::InvalidData, "mesh asset has trailing data");
    }
    if (const Result<void> valid = validateMeshlets(mesh.meshlets, mesh.meshletVertices,
                                                    mesh.meshletTriangles, vertexCount, indexCount);
        !valid) {
        return valid.error();
    }
    return mesh;
}

Result<BinaryBlob> encodeTexture(const TextureAsset& texture) {
    if (texture.mips.empty() || texture.mips.size() > kMaxMips) {
        return makeError(ErrorCode::InvalidArgument, "texture must have 1..16 mip levels");
    }
    if (texture.format != TexturePixelFormat::RGBA8Unorm && texture.format != TexturePixelFormat::RGBA8Srgb) {
        return makeError(ErrorCode::InvalidArgument, "unsupported texture pixel format");
    }
    BinaryBlob blob(texture.mips.get_allocator().resource());
    Writer w(blob.bytes.get_allocator().resource());
    w.u32v(kTexMagic);
    w.u32v(kAssetFormatVersion);
    w.u32v(static_cast<u32>(texture.format));
    w.u32v(static_cast<u32>(texture.mips.size()));
    w.u32v(texture.mips[0].width);
    w.u32v(texture.mips[0].height);
    for (const TextureMip& mip : texture.mips) {
        if (mip.width == 0 || mip.height == 0 || mip.width > kMaxTextureDimension ||
            mip.height > kMaxTextureDimension) {
            return makeError(ErrorCode::InvalidArgument, "invalid texture mip dimensions");
        }
        const usize expected = static_cast<usize>(mip.width) * static_cast<usize>(mip.height) * 4u;
        if (mip.pixels.size() != expected) {
            return makeError(ErrorCode::InvalidArgument, "texture mip byte size mismatch");
        }
        w.u32v(mip.width);
        w.u32v(mip.height);
        w.u32v(static_cast<u32>(mip.pixels.size()));
        w.bytesSpan(std::span<const u8>(mip.pixels.data(), mip.pixels.size()));
    }
    blob.bytes = std::move(w.bytes());
    return blob;
}

Result<TextureAsset> decodeTexture(std::span<const u8> bytes, std::pmr::memory_resource& resource) {
    Reader r(bytes);
    auto header = checkHeader(r, kTexMagic);
    if (!header) {
        return header.error();
    }
    auto fmtR = r.u32v();
    auto mipCountR = r.u32v();
    auto wR = r.u32v();
    auto hR = r.u32v();
    if (!fmtR || !mipCountR || !wR || !hR) {
        return makeError(ErrorCode::InvalidData, "truncated texture header");
    }
    const u32 mipCount = mipCountR.value();
    if (mipCount == 0 || mipCount > kMaxMips) {
        return makeError(ErrorCode::InvalidData, "invalid texture mip count");
    }
    if (fmtR.value() > static_cast<u32>(TexturePixelFormat::RGBA8Srgb)) {
        return makeError(ErrorCode::InvalidData, "invalid texture pixel format");
    }
    TextureAsset texture(&resource);
    texture.format = static_cast<TexturePixelFormat>(fmtR.value());
    texture.mips = std::pmr::vector<TextureMip>(&resource);
    texture.mips.reserve(mipCount);
    u32 expectedW = wR.value();
    u32 expectedH = hR.value();
    for (u32 i = 0; i < mipCount; ++i) {
        auto mw = r.u32v();
        auto mh = r.u32v();
        auto sizeR = r.u32v();
        if (!mw || !mh || !sizeR) {
            return makeError(ErrorCode::InvalidData, "truncated texture mip header");
        }
        const u32 mipW = mw.value();
        const u32 mipH = mh.value();
        const u32 size = sizeR.value();
        if (mipW != expectedW || mipH != expectedH || mipW == 0 || mipH == 0 || mipW > kMaxTextureDimension ||
            mipH > kMaxTextureDimension) {
            return makeError(ErrorCode::InvalidData, "invalid texture mip dimensions");
        }
        const usize expected = static_cast<usize>(mipW) * static_cast<usize>(mipH) * 4u;
        if (size != expected) {
            return makeError(ErrorCode::InvalidData, "texture mip byte size mismatch");
        }
        auto data = r.bytesSpan(expected);
        if (!data) {
            return data.error();
        }
        TextureMip mip(&resource);
        mip.width = mipW;
        mip.height = mipH;
        mip.pixels.assign(data.value().begin(), data.value().end());
        texture.mips.push_back(std::move(mip));
        expectedW = std::max(1u, mipW / 2u);
        expectedH = std::max(1u, mipH / 2u);
    }
    if (r.remaining() != 0) {
        return makeError(ErrorCode::InvalidData, "texture asset has trailing data");
    }
    return texture;
}

Result<BinaryBlob> encodeMaterial(const MaterialAsset& material) {
    if (material.alphaMode != AlphaMode::Opaque && material.alphaMode != AlphaMode::Mask &&
        material.alphaMode != AlphaMode::Blend) {
        return makeError(ErrorCode::InvalidArgument, "invalid alpha mode");
    }
    if (!std::isfinite(material.metallicFactor) || !std::isfinite(material.roughnessFactor) ||
        !std::isfinite(material.alphaCutoff) || !std::isfinite(material.normalScale) ||
        !std::isfinite(material.occlusionStrength)) {
        return makeError(ErrorCode::InvalidArgument, "material contains non-finite values");
    }
    BinaryBlob blob;
    Writer w(blob.bytes.get_allocator().resource());
    w.u32v(kMatMagic);
    w.u32v(kAssetFormatVersion);
    w.vec4(material.baseColorFactor);
    w.u64v(material.baseColorTexture);
    w.f32v(material.metallicFactor);
    w.f32v(material.roughnessFactor);
    w.u64v(material.metallicRoughnessTexture);
    w.u64v(material.normalTexture);
    w.f32v(material.normalScale);
    w.vec3(material.emissiveFactor);
    w.u64v(material.emissiveTexture);
    w.u64v(material.occlusionTexture);
    w.f32v(material.occlusionStrength);
    w.u8v(static_cast<u8>(material.alphaMode));
    w.f32v(material.alphaCutoff);
    w.u8v(material.doubleSided ? 1u : 0u);
    blob.bytes = std::move(w.bytes());
    return blob;
}

Result<MaterialAsset> decodeMaterial(std::span<const u8> bytes) {
    Reader r(bytes);
    auto header = checkHeader(r, kMatMagic);
    if (!header) {
        return header.error();
    }
    MaterialAsset m;
    auto baseColor = r.vec4();
    auto baseTex = r.u64v();
    auto metallic = r.f32v();
    auto roughness = r.f32v();
    auto mrTex = r.u64v();
    auto normalTex = r.u64v();
    auto normalScale = r.f32v();
    auto emissive = r.vec3();
    auto emissiveTex = r.u64v();
    auto occlusionTex = r.u64v();
    auto occlusionStrength = r.f32v();
    auto alphaMode = r.u8v();
    auto alphaCutoff = r.f32v();
    auto doubleSided = r.u8v();
    if (!baseColor || !baseTex || !metallic || !roughness || !mrTex || !normalTex || !normalScale ||
        !emissive || !emissiveTex || !occlusionTex || !occlusionStrength || !alphaMode || !alphaCutoff ||
        !doubleSided) {
        return makeError(ErrorCode::InvalidData, "truncated material asset");
    }
    if (alphaMode.value() > static_cast<u8>(AlphaMode::Blend)) {
        return makeError(ErrorCode::InvalidData, "invalid material alpha mode");
    }
    m.baseColorFactor = baseColor.value();
    m.baseColorTexture = baseTex.value();
    m.metallicFactor = metallic.value();
    m.roughnessFactor = roughness.value();
    m.metallicRoughnessTexture = mrTex.value();
    m.normalTexture = normalTex.value();
    m.normalScale = normalScale.value();
    m.emissiveFactor = emissive.value();
    m.emissiveTexture = emissiveTex.value();
    m.occlusionTexture = occlusionTex.value();
    m.occlusionStrength = occlusionStrength.value();
    m.alphaMode = static_cast<AlphaMode>(alphaMode.value());
    m.alphaCutoff = alphaCutoff.value();
    m.doubleSided = doubleSided.value() != 0;
    if (r.remaining() != 0) {
        return makeError(ErrorCode::InvalidData, "material asset has trailing data");
    }
    return m;
}

Result<BinaryBlob> encodeModel(const ModelAsset& model) {
    if (model.instances.size() > kMaxInstances) {
        return makeError(ErrorCode::OutOfRange, "model has too many instances");
    }
    BinaryBlob blob(model.instances.get_allocator().resource());
    Writer w(blob.bytes.get_allocator().resource());
    w.u32v(kModelMagic);
    w.u32v(kAssetFormatVersion);
    w.u32v(static_cast<u32>(model.instances.size()));
    w.vec3(model.bounds.min);
    w.vec3(model.bounds.max);
    for (const ModelInstance& inst : model.instances) {
        w.u64v(inst.mesh);
        w.u64v(inst.material);
        for (int i = 0; i < 16; ++i) {
            w.f32v(inst.world[i]);
        }
    }
    blob.bytes = std::move(w.bytes());
    return blob;
}

Result<ModelAsset> decodeModel(std::span<const u8> bytes, std::pmr::memory_resource& resource) {
    Reader r(bytes);
    auto header = checkHeader(r, kModelMagic);
    if (!header) {
        return header.error();
    }
    auto countR = r.u32v();
    auto minR = r.vec3();
    auto maxR = r.vec3();
    if (!countR || !minR || !maxR) {
        return makeError(ErrorCode::InvalidData, "truncated model asset");
    }
    const u32 count = countR.value();
    if (count > kMaxInstances) {
        return makeError(ErrorCode::InvalidData, "model has too many instances");
    }
    ModelAsset model(&resource);
    model.bounds.min = minR.value();
    model.bounds.max = maxR.value();
    model.instances.resize(count);
    for (u32 i = 0; i < count; ++i) {
        auto mesh = r.u64v();
        auto material = r.u64v();
        if (!mesh || !material) {
            return makeError(ErrorCode::InvalidData, "truncated model instance");
        }
        model.instances[i].mesh = mesh.value();
        model.instances[i].material = material.value();
        for (int j = 0; j < 16; ++j) {
            auto v = r.f32v();
            if (!v) {
                return makeError(ErrorCode::InvalidData, "truncated model transform");
            }
            model.instances[i].world[j] = v.value();
        }
    }
    if (r.remaining() != 0) {
        return makeError(ErrorCode::InvalidData, "model asset has trailing data");
    }
    return model;
}

}  // namespace spes::assets
