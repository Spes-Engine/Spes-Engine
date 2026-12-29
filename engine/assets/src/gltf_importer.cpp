#include "spes/assets/asset_database.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_set>
#include <vector>

#include "spes/core/log.h"
#include "spes/platform/filesystem.h"

#include <cgltf.h>
#include <stb_image.h>

namespace spes::assets {
namespace {

constexpr u32 kImporterVersion = 3;
constexpr u32 kMaxImportVertices = 500'000;
constexpr u32 kMaxImportIndices = 1'500'000;
constexpr u32 kMaxImportTexDimension = 4096;
constexpr usize kMaxImportFileBytes = 64ull * 1024ull * 1024ull;

struct Mat4f {
    f32 m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

Mat4f matIdentity() {
    return {};
}

Mat4f matMul(const Mat4f& a, const Mat4f& b) {
    Mat4f r{};
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            r.m[c * 4 + row] = a.m[0 * 4 + row] * b.m[c * 4 + 0] + a.m[1 * 4 + row] * b.m[c * 4 + 1] +
                               a.m[2 * 4 + row] * b.m[c * 4 + 2] + a.m[3 * 4 + row] * b.m[c * 4 + 3];
        }
    }
    return r;
}

Vec3 transformPoint(const Mat4f& m, const Vec3& p) {
    const f32 x = m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12];
    const f32 y = m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13];
    const f32 z = m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14];
    const f32 w = m.m[3] * p.x + m.m[7] * p.y + m.m[11] * p.z + m.m[15];
    if (w == 0.0f) {
        return Vec3(x, y, z);
    }
    return Vec3(x / w, y / w, z / w);
}

Mat4f nodeLocalMatrix(const cgltf_node& node) {
    Mat4f out;
    if (node.has_matrix) {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                out.m[c * 4 + r] = static_cast<f32>(node.matrix[c * 4 + r]);
            }
        }
        return out;
    }
    f32 t[3] = {0, 0, 0};
    f32 s[3] = {1, 1, 1};
    f32 q[4] = {0, 0, 0, 1};
    if (node.has_translation) {
        t[0] = static_cast<f32>(node.translation[0]);
        t[1] = static_cast<f32>(node.translation[1]);
        t[2] = static_cast<f32>(node.translation[2]);
    }
    if (node.has_scale) {
        s[0] = static_cast<f32>(node.scale[0]);
        s[1] = static_cast<f32>(node.scale[1]);
        s[2] = static_cast<f32>(node.scale[2]);
    }
    if (node.has_rotation) {
        q[0] = static_cast<f32>(node.rotation[0]);
        q[1] = static_cast<f32>(node.rotation[1]);
        q[2] = static_cast<f32>(node.rotation[2]);
        q[3] = static_cast<f32>(node.rotation[3]);
    }
    const f32 x = q[0], y = q[1], z = q[2], w = q[3];
    const f32 x2 = x + x, y2 = y + y, z2 = z + z;
    const f32 xx = x * x2, xy = x * y2, xz = x * z2;
    const f32 yy = y * y2, yz = y * z2, zz = z * z2;
    const f32 wx = w * x2, wy = w * y2, wz = w * z2;
    // Column-major rotation*scale
    out.m[0] = (1.0f - (yy + zz)) * s[0];
    out.m[1] = (xy + wz) * s[0];
    out.m[2] = (xz - wy) * s[0];
    out.m[3] = 0.0f;
    out.m[4] = (xy - wz) * s[1];
    out.m[5] = (1.0f - (xx + zz)) * s[1];
    out.m[6] = (yz + wx) * s[1];
    out.m[7] = 0.0f;
    out.m[8] = (xz + wy) * s[2];
    out.m[9] = (yz - wx) * s[2];
    out.m[10] = (1.0f - (xx + yy)) * s[2];
    out.m[11] = 0.0f;
    out.m[12] = t[0];
    out.m[13] = t[1];
    out.m[14] = t[2];
    out.m[15] = 1.0f;
    return out;
}

const cgltf_accessor* findAttribute(const cgltf_primitive& prim, cgltf_attribute_type type,
                                    cgltf_int index = 0) {
    for (cgltf_size i = 0; i < prim.attributes_count; ++i) {
        if (prim.attributes[i].type == type && prim.attributes[i].index == index) {
            return prim.attributes[i].data;
        }
    }
    return nullptr;
}

// Rejects absolute paths, path traversal and backslashes, and percent-decodes URI escapes, so an
// untrusted glTF cannot read files outside the directory of the source file.
Result<std::string> resolveExternalUri(const char* uri) {
    if (uri == nullptr || uri[0] == '\0') {
        return makeError(ErrorCode::InvalidData, "external glTF URI is empty");
    }
    std::string decoded;
    decoded.reserve(std::strlen(uri));
    for (usize i = 0; uri[i] != '\0'; ++i) {
        const auto c = static_cast<unsigned char>(uri[i]);
        if (c == '%') {
            auto hex = [](char ch) -> int {
                if (ch >= '0' && ch <= '9')
                    return ch - '0';
                if (ch >= 'a' && ch <= 'f')
                    return ch - 'a' + 10;
                if (ch >= 'A' && ch <= 'F')
                    return ch - 'A' + 10;
                return -1;
            };
            if (uri[i + 1] == '\0' || uri[i + 2] == '\0') {
                return makeError(ErrorCode::InvalidData, "invalid percent escape in glTF URI");
            }
            const int hi = hex(uri[i + 1]);
            const int lo = hex(uri[i + 2]);
            if (hi < 0 || lo < 0) {
                return makeError(ErrorCode::InvalidData, "invalid percent escape in glTF URI");
            }
            decoded.push_back(static_cast<char>((static_cast<u32>(hi) << 4u) | static_cast<u32>(lo)));
            i += 2;
        } else {
            decoded.push_back(static_cast<char>(c));
        }
    }
    if (decoded.front() == '/' || decoded.front() == '\\' || decoded.find('\\') != std::string::npos ||
        (decoded.size() >= 2 && decoded[1] == ':')) {
        return makeError(ErrorCode::InvalidData, "absolute or backslash path in glTF URI is not allowed");
    }
    usize segmentStart = 0;
    for (usize i = 0; i <= decoded.size(); ++i) {
        if (i == decoded.size() || decoded[i] == '/') {
            const std::string_view segment(decoded.data() + segmentStart, i - segmentStart);
            if (segment == "..") {
                return makeError(ErrorCode::InvalidData,
                                 "parent directory traversal in glTF URI is not allowed");
            }
            segmentStart = i + 1;
        }
    }
    return decoded;
}

Result<void> validateGltf(const cgltf_data& data) {
    for (cgltf_size i = 0; i < data.extensions_required_count; ++i) {
        const char* ext = data.extensions_required[i];
        if (ext == nullptr) {
            continue;
        }
        // Error messages require static storage; log the extension name instead.
        SPES_LOG_WARN("assets", "unsupported required glTF extension: %s", ext);
        return makeError(ErrorCode::Unsupported, "unsupported required glTF extension");
    }
    for (cgltf_size i = 0; i < data.extensions_used_count; ++i) {
        if (data.extensions_used[i] != nullptr) {
            SPES_LOG_WARN("assets", "ignoring optional glTF extension: %s", data.extensions_used[i]);
        }
    }
    if (data.animations_count > 0) {
        SPES_LOG_WARN("assets", "ignoring %u glTF animation(s)", static_cast<u32>(data.animations_count));
    }
    if (data.skins_count > 0) {
        SPES_LOG_WARN("assets", "ignoring %u glTF skin(s)", static_cast<u32>(data.skins_count));
    }
    if (data.cameras_count > 0) {
        SPES_LOG_WARN("assets", "ignoring %u glTF camera(s)", static_cast<u32>(data.cameras_count));
    }

    for (cgltf_size i = 0; i < data.buffer_views_count; ++i) {
        const cgltf_buffer_view& view = data.buffer_views[i];
        if (view.has_meshopt_compression) {
            return makeError(ErrorCode::Unsupported, "meshopt-compressed buffers are not supported");
        }
        if (view.buffer == nullptr || view.buffer->data == nullptr) {
            return makeError(ErrorCode::InvalidData, "buffer view has no loaded buffer");
        }
        if (view.offset > view.buffer->size || view.size > view.buffer->size - view.offset) {
            return makeError(ErrorCode::InvalidData, "buffer view extends past the buffer");
        }
    }
    for (cgltf_size i = 0; i < data.accessors_count; ++i) {
        const cgltf_accessor& acc = data.accessors[i];
        if (acc.is_sparse) {
            return makeError(ErrorCode::Unsupported, "sparse accessors are not supported");
        }
        if (acc.count == 0) {
            return makeError(ErrorCode::InvalidData, "empty glTF accessor");
        }
        const cgltf_size elementSize = cgltf_calc_size(acc.type, acc.component_type);
        if (elementSize == 0) {
            return makeError(ErrorCode::InvalidData, "invalid glTF accessor type or component type");
        }
        if (acc.buffer_view == nullptr) {
            return makeError(ErrorCode::Unsupported, "accessors without a buffer view are not supported");
        }
        if (acc.stride < elementSize || acc.offset > acc.buffer_view->size) {
            return makeError(ErrorCode::InvalidData, "accessor offset or stride is out of range");
        }
        if (acc.count - 1 >
            (std::numeric_limits<cgltf_size>::max() - acc.offset - elementSize) / acc.stride) {
            return makeError(ErrorCode::InvalidData, "accessor size overflow");
        }
        const cgltf_size required = acc.offset + acc.stride * (acc.count - 1) + elementSize;
        if (required > acc.buffer_view->size) {
            return makeError(ErrorCode::InvalidData, "accessor extends past its buffer view");
        }
    }
    // cgltf_validate performs additional structural checks (indices, sparse ranges, etc.).
    if (cgltf_validate(const_cast<cgltf_data*>(&data)) != cgltf_result_success) {
        return makeError(ErrorCode::InvalidData, "glTF validation failed");
    }
    for (cgltf_size m = 0; m < data.meshes_count; ++m) {
        for (cgltf_size p = 0; p < data.meshes[m].primitives_count; ++p) {
            const cgltf_primitive& prim = data.meshes[m].primitives[p];
            if (prim.type != cgltf_primitive_type_triangles) {
                return makeError(ErrorCode::Unsupported, "only triangle primitives are supported");
            }
            if (prim.has_draco_mesh_compression) {
                return makeError(ErrorCode::Unsupported, "Draco-compressed meshes are not supported");
            }
            for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
                const cgltf_attribute& attr = prim.attributes[a];
                if (attr.type == cgltf_attribute_type_texcoord && attr.index > 0) {
                    SPES_LOG_WARN("assets", "ignoring additional UV set TEXCOORD_%u",
                                  static_cast<u32>(attr.index));
                }
            }
            if (findAttribute(prim, cgltf_attribute_type_position) == nullptr) {
                return makeError(ErrorCode::InvalidData, "primitive is missing POSITION");
            }
        }
    }
    return Result<void>{};
}

std::string baseName(std::string_view path) {
    usize end = path.size();
    while (end > 0 && (path[end - 1] == '/' || path[end - 1] == '\\')) {
        --end;
    }
    usize slash = 0;
    bool hasSlash = false;
    for (usize i = 0; i < end; ++i) {
        if (path[i] == '/' || path[i] == '\\') {
            slash = i + 1;
            hasSlash = true;
        }
    }
    std::string_view name = hasSlash ? path.substr(slash, end - slash) : path.substr(0, end);
    const usize dot = name.find_last_of('.');
    if (dot != std::string_view::npos && dot > 0) {
        name = name.substr(0, dot);
    }
    if (name.empty()) {
        return "model";
    }
    return std::string(name);
}

bool readAccessorVec3(const cgltf_accessor& accessor, cgltf_size index, Vec3& out) {
    cgltf_float v[3] = {0, 0, 0};
    if (!cgltf_accessor_read_float(&accessor, index, v, 3)) {
        return false;
    }
    out = Vec3(static_cast<f32>(v[0]), static_cast<f32>(v[1]), static_cast<f32>(v[2]));
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

bool readAccessorVec2(const cgltf_accessor& accessor, cgltf_size index, Vec2& out) {
    cgltf_float v[2] = {0, 0};
    if (!cgltf_accessor_read_float(&accessor, index, v, 2)) {
        return false;
    }
    out = Vec2(static_cast<f32>(v[0]), static_cast<f32>(v[1]));
    return std::isfinite(out.x) && std::isfinite(out.y);
}

bool readAccessorVec4(const cgltf_accessor& accessor, cgltf_size index, Vec4& out) {
    cgltf_float v[4] = {0, 0, 0, 0};
    if (!cgltf_accessor_read_float(&accessor, index, v, 4)) {
        return false;
    }
    out =
        Vec4(static_cast<f32>(v[0]), static_cast<f32>(v[1]), static_cast<f32>(v[2]), static_cast<f32>(v[3]));
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z) && std::isfinite(out.w);
}

std::string parentDir(std::string_view path) {
    usize end = path.size();
    while (end > 0 && (path[end - 1] == '/' || path[end - 1] == '\\')) {
        --end;
    }
    for (usize i = end; i > 0; --i) {
        if (path[i - 1] == '/' || path[i - 1] == '\\') {
            return std::string(path.substr(0, i - 1));
        }
    }
    return {};
}

std::string joinPathLocal(std::string_view a, std::string_view b) {
    if (a.empty()) {
        return std::string(b);
    }
    if (a.back() == '/' || a.back() == '\\') {
        return std::string(a) + std::string(b);
    }
    return std::string(a) + "/" + std::string(b);
}

int decodeBase64Char(char c) {
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+')
        return 62;
    if (c == '/')
        return 63;
    return -1;
}

Result<std::pmr::vector<u8>> decodeDataUri(const char* uri, std::pmr::memory_resource& resource) {
    const char* comma = std::strchr(uri, ',');
    if (comma == nullptr) {
        return makeError(ErrorCode::InvalidData, "invalid data URI");
    }
    const char* payload = comma + 1;
    const usize len = std::strlen(payload);
    if (len > kMaxImportFileBytes * 2) {
        return makeError(ErrorCode::OutOfRange, "data URI is too large");
    }
    std::pmr::vector<u8> out(&resource);
    out.reserve((len / 4) * 3);
    u32 val = 0;
    int valb = -8;
    for (usize i = 0; i < len; ++i) {
        const char c = payload[i];
        if (c == '=') {
            break;
        }
        const int d = decodeBase64Char(c);
        if (d < 0) {
            continue;
        }
        val = ((val << 6u) + static_cast<u32>(d)) & 0x00ffffffu;
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<u8>((val >> static_cast<u32>(valb)) & 0xffu));
            valb -= 8;
        }
    }
    return out;
}

Result<void> loadExternalBuffers(cgltf_data& data, std::string_view gltfPath,
                                 std::pmr::memory_resource& resource,
                                 std::vector<std::pmr::vector<u8>>& ownedBuffers) {
    for (cgltf_size i = 0; i < data.buffers_count; ++i) {
        cgltf_buffer& buffer = data.buffers[i];
        if (buffer.data != nullptr) {
            continue;
        }
        if (buffer.uri == nullptr) {
            return makeError(ErrorCode::InvalidData, "buffer has no data");
        }
        if (std::strncmp(buffer.uri, "data:", 5) == 0) {
            auto decoded = decodeDataUri(buffer.uri, resource);
            if (!decoded) {
                return decoded.error();
            }
            if (decoded.value().size() < buffer.size) {
                return makeError(ErrorCode::InvalidData, "buffer data URI is smaller than declared");
            }
            ownedBuffers.push_back(std::move(decoded.value()));
            buffer.data = ownedBuffers.back().data();
            buffer.data_free_method = cgltf_data_free_method_none;
            continue;
        }
        auto safeUri = resolveExternalUri(buffer.uri);
        if (!safeUri) {
            return safeUri.error();
        }
        const std::string full = joinPathLocal(parentDir(gltfPath), safeUri.value());
        std::pmr::vector<u8> fileBytes(&resource);
        auto read = readFileBytes(full, fileBytes);
        if (!read) {
            return read.error();
        }
        if (fileBytes.size() < buffer.size) {
            return makeError(ErrorCode::InvalidData, "buffer file is smaller than declared");
        }
        ownedBuffers.push_back(std::move(fileBytes));
        buffer.data = ownedBuffers.back().data();
        buffer.data_free_method = cgltf_data_free_method_none;
    }
    return Result<void>{};
}
Result<std::pmr::vector<u8>> decodeImageToRgba(const cgltf_image& image, std::string_view gltfPath,
                                               std::pmr::memory_resource& resource, u32& outW, u32& outH) {
    int w = 0, h = 0, comp = 0;
    stbi_uc* pixels = nullptr;
    if (image.buffer_view != nullptr) {
        const cgltf_buffer_view& view = *image.buffer_view;
        if (view.buffer == nullptr || view.buffer->data == nullptr || view.offset > view.buffer->size ||
            view.size > view.buffer->size - view.offset || view.size > kMaxImportFileBytes ||
            view.size > static_cast<usize>(std::numeric_limits<int>::max())) {
            return makeError(ErrorCode::InvalidData, "image buffer view is out of range");
        }
        const auto* data = static_cast<const stbi_uc*>(view.buffer->data) + view.offset;
        pixels = stbi_load_from_memory(data, static_cast<int>(view.size), &w, &h, &comp, 4);
    } else if (image.uri != nullptr && std::strncmp(image.uri, "data:", 5) == 0) {
        auto decoded = decodeDataUri(image.uri, resource);
        if (!decoded) {
            return decoded.error();
        }
        if (decoded.value().size() > kMaxImportFileBytes ||
            decoded.value().size() > static_cast<usize>(std::numeric_limits<int>::max())) {
            return makeError(ErrorCode::OutOfRange, "image data URI is too large");
        }
        pixels = stbi_load_from_memory(static_cast<const stbi_uc*>(decoded.value().data()),
                                       static_cast<int>(decoded.value().size()), &w, &h, &comp, 4);
    } else if (image.uri != nullptr) {
        auto safeUri = resolveExternalUri(image.uri);
        if (!safeUri) {
            return safeUri.error();
        }
        const std::string full = joinPathLocal(parentDir(gltfPath), safeUri.value());
        std::pmr::vector<u8> fileBytes(&resource);
        auto read = readFileBytes(full, fileBytes);
        if (!read) {
            return read.error();
        }
        if (fileBytes.size() > kMaxImportFileBytes ||
            fileBytes.size() > static_cast<usize>(std::numeric_limits<int>::max())) {
            return makeError(ErrorCode::OutOfRange, "image file is too large");
        }
        pixels = stbi_load_from_memory(static_cast<const stbi_uc*>(fileBytes.data()),
                                       static_cast<int>(fileBytes.size()), &w, &h, &comp, 4);
    } else {
        return makeError(ErrorCode::InvalidData, "image has no data");
    }

    if (pixels == nullptr || w <= 0 || h <= 0) {
        if (pixels != nullptr) {
            stbi_image_free(pixels);
        }
        return makeError(ErrorCode::InvalidData, "failed to decode image");
    }
    if (static_cast<u32>(w) > kMaxImportTexDimension || static_cast<u32>(h) > kMaxImportTexDimension) {
        stbi_image_free(pixels);
        return makeError(ErrorCode::OutOfRange, "image dimensions exceed the supported limit");
    }
    std::pmr::vector<u8> rgba(&resource);
    rgba.assign(pixels, pixels + static_cast<usize>(w) * static_cast<usize>(h) * 4u);
    stbi_image_free(pixels);
    outW = static_cast<u32>(w);
    outH = static_cast<u32>(h);
    return rgba;
}

void downsampleMip(const u8* src, u32 srcW, u32 srcH, u8* dst, u32 dstW, u32 dstH) {
    for (u32 y = 0; y < dstH; ++y) {
        for (u32 x = 0; x < dstW; ++x) {
            const u32 x0 = std::min(x * 2u, srcW - 1u);
            const u32 x1 = std::min(x * 2u + 1u, srcW - 1u);
            const u32 y0 = std::min(y * 2u, srcH - 1u);
            const u32 y1 = std::min(y * 2u + 1u, srcH - 1u);
            for (u32 c = 0; c < 4; ++c) {
                const u32 s00 = src[(static_cast<usize>(y0) * srcW + x0) * 4u + c];
                const u32 s10 = src[(static_cast<usize>(y0) * srcW + x1) * 4u + c];
                const u32 s01 = src[(static_cast<usize>(y1) * srcW + x0) * 4u + c];
                const u32 s11 = src[(static_cast<usize>(y1) * srcW + x1) * 4u + c];
                dst[(static_cast<usize>(y) * dstW + x) * 4u + c] =
                    static_cast<u8>((s00 + s10 + s01 + s11 + 2u) / 4u);
            }
        }
    }
}

Result<TextureAsset> buildTextureAsset(const std::pmr::vector<u8>& rgba, u32 w, u32 h,
                                       TexturePixelFormat format, std::pmr::memory_resource& resource) {
    TextureAsset texture(&resource);
    texture.format = format;
    TextureMip mip0(&resource);
    mip0.width = w;
    mip0.height = h;
    mip0.pixels = rgba;
    texture.mips.push_back(std::move(mip0));
    while (texture.mips.back().width > 1 || texture.mips.back().height > 1) {
        const TextureMip& prev = texture.mips.back();
        TextureMip next(&resource);
        next.width = std::max(1u, prev.width / 2u);
        next.height = std::max(1u, prev.height / 2u);
        next.pixels.resize(static_cast<usize>(next.width) * static_cast<usize>(next.height) * 4u);
        downsampleMip(prev.pixels.data(), prev.width, prev.height, next.pixels.data(), next.width,
                      next.height);
        texture.mips.push_back(std::move(next));
        if (texture.mips.size() >= 16) {
            break;
        }
    }
    return texture;
}

void expandBounds(BoundingBox& bounds, const Vec3& p) {
    bounds.min.x = std::min(bounds.min.x, p.x);
    bounds.min.y = std::min(bounds.min.y, p.y);
    bounds.min.z = std::min(bounds.min.z, p.z);
    bounds.max.x = std::max(bounds.max.x, p.x);
    bounds.max.y = std::max(bounds.max.y, p.y);
    bounds.max.z = std::max(bounds.max.z, p.z);
}

}  // namespace

Result<ImportResult> AssetDatabase::importGltf(std::string_view sourcePath) {
    auto manifestLoaded = loadManifest();
    if (!manifestLoaded) {
        return manifestLoaded.error();
    }

    auto sizeR = fileSizeBytes(sourcePath);
    if (!sizeR) {
        return sizeR.error();
    }
    if (sizeR.value() > kMaxImportFileBytes) {
        return makeError(ErrorCode::OutOfRange, "glTF source file is too large");
    }

    std::pmr::vector<u8> sourceBytes(m_resource);
    auto sourceRead = readFileBytes(sourcePath, sourceBytes);
    if (!sourceRead) {
        return sourceRead.error();
    }
    const ContentId sourceHash = computeSha256(std::span<const u8>(sourceBytes.data(), sourceBytes.size()));

    const std::string modelName = baseName(sourcePath) + ".model";
    const AssetRecord* existingModel = findByName(modelName);
    if (existingModel != nullptr && existingModel->type == AssetType::Model &&
        existingModel->sourceContent == sourceHash && existingModel->importerVersion == kImporterVersion) {
        ImportResult cached;
        cached.modelId = existingModel->id;
        cached.cacheHit = true;
        cached.models = 1;
        return cached;
    }

    cgltf_options options = {};
    cgltf_data* data = nullptr;
    cgltf_result parseResult = cgltf_parse(&options, sourceBytes.data(), sourceBytes.size(), &data);
    if (parseResult != cgltf_result_success || data == nullptr) {
        return makeError(ErrorCode::InvalidData, "failed to parse glTF");
    }
    struct DataGuard {
        cgltf_data* d;
        ~DataGuard() {
            if (d) {
                cgltf_free(d);
            }
        }
    } guard{data};

    std::vector<std::pmr::vector<u8>> ownedBuffers;
    auto buffersLoaded = loadExternalBuffers(*data, sourcePath, *m_resource, ownedBuffers);
    if (!buffersLoaded) {
        return buffersLoaded.error();
    }
    auto validation = validateGltf(*data);
    if (!validation) {
        return validation.error();
    }

    const std::string base = baseName(sourcePath);
    std::vector<AssetId> imageAssetIds(data->images_count, 0);
    std::vector<bool> imageSrgbUse(data->images_count, false);
    std::vector<bool> imageLinearUse(data->images_count, false);
    auto markImageUse = [&](const cgltf_texture_view& view, bool srgb) {
        if (view.texture == nullptr || view.texture->image == nullptr) {
            return;
        }
        const auto index = static_cast<size_t>(view.texture->image - data->images);
        if (index >= imageSrgbUse.size()) {
            return;
        }
        if (srgb) {
            imageSrgbUse[index] = true;
        } else {
            imageLinearUse[index] = true;
        }
    };
    for (cgltf_size m = 0; m < data->materials_count; ++m) {
        const cgltf_material& mat = data->materials[m];
        if (mat.has_pbr_metallic_roughness) {
            markImageUse(mat.pbr_metallic_roughness.base_color_texture, true);
            markImageUse(mat.pbr_metallic_roughness.metallic_roughness_texture, false);
        }
        markImageUse(mat.normal_texture, false);
        markImageUse(mat.occlusion_texture, false);
        markImageUse(mat.emissive_texture, true);
    }

    ImportResult result;
    std::vector<AssetId> producedIds;
    // Textures/images
    for (cgltf_size i = 0; i < data->images_count; ++i) {
        u32 w = 0, h = 0;
        auto rgba = decodeImageToRgba(data->images[i], sourcePath, *m_resource, w, h);
        if (!rgba) {
            return rgba.error();
        }
        // Base color and emissive are sRGB; non-color textures are linear. An image shared between
        // both roles is imported as linear so normal/roughness data is never gamma-decoded.
        TexturePixelFormat format = TexturePixelFormat::RGBA8Unorm;
        if (imageSrgbUse[i] && imageLinearUse[i]) {
            SPES_LOG_WARN("assets", "image %u is used as both color and non-color data; importing as linear",
                          static_cast<u32>(i));
        } else if (imageSrgbUse[i]) {
            format = TexturePixelFormat::RGBA8Srgb;
        }
        auto texAssetR = buildTextureAsset(rgba.value(), w, h, format, *m_resource);
        if (!texAssetR) {
            return texAssetR.error();
        }
        auto encoded = encodeTexture(texAssetR.value());
        if (!encoded) {
            return encoded.error();
        }
        auto content =
            putObject(std::span<const u8>(encoded.value().bytes.data(), encoded.value().bytes.size()));
        if (!content) {
            return content.error();
        }
        AssetRecord record(m_resource);
        record.name = base + "/texture_" + std::to_string(i) + ".tex";
        record.id = assetIdFromName(record.name);
        record.type = AssetType::Texture;
        record.content = content.value();
        record.sourcePath = std::string(sourcePath);
        record.sourceContent = sourceHash;
        record.importerVersion = kImporterVersion;
        imageAssetIds[i] = record.id;
        auto up = upsertRecord(record);
        if (!up) {
            return up.error();
        }
        producedIds.push_back(record.id);
        ++result.textures;
    }

    auto textureIdFor = [&](const cgltf_texture_view& view) -> AssetId {
        if (view.texture == nullptr || view.texture->image == nullptr) {
            return 0;
        }
        const cgltf_image* img = view.texture->image;
        const auto index = static_cast<size_t>(img - data->images);
        if (index >= imageAssetIds.size()) {
            return 0;
        }
        return imageAssetIds[index];
    };

    // Materials
    std::vector<AssetId> materialAssetIds(data->materials_count, 0);
    for (cgltf_size i = 0; i < data->materials_count; ++i) {
        const cgltf_material& src = data->materials[i];
        MaterialAsset mat;
        if (src.has_pbr_metallic_roughness) {
            const auto& pbr = src.pbr_metallic_roughness;
            mat.baseColorFactor =
                Vec4(static_cast<f32>(pbr.base_color_factor[0]), static_cast<f32>(pbr.base_color_factor[1]),
                     static_cast<f32>(pbr.base_color_factor[2]), static_cast<f32>(pbr.base_color_factor[3]));
            mat.baseColorTexture = textureIdFor(pbr.base_color_texture);
            mat.metallicFactor = static_cast<f32>(pbr.metallic_factor);
            mat.roughnessFactor = static_cast<f32>(pbr.roughness_factor);
            mat.metallicRoughnessTexture = textureIdFor(pbr.metallic_roughness_texture);
        }
        mat.normalTexture = textureIdFor(src.normal_texture);
        mat.normalScale = static_cast<f32>(src.normal_texture.scale);
        mat.emissiveFactor =
            Vec3(static_cast<f32>(src.emissive_factor[0]), static_cast<f32>(src.emissive_factor[1]),
                 static_cast<f32>(src.emissive_factor[2]));
        mat.emissiveTexture = textureIdFor(src.emissive_texture);
        mat.occlusionTexture = textureIdFor(src.occlusion_texture);
        mat.occlusionStrength = static_cast<f32>(src.occlusion_texture.scale);
        if (src.alpha_mode == cgltf_alpha_mode_mask) {
            mat.alphaMode = AlphaMode::Mask;
        } else if (src.alpha_mode == cgltf_alpha_mode_blend) {
            mat.alphaMode = AlphaMode::Blend;
        } else {
            mat.alphaMode = AlphaMode::Opaque;
        }
        mat.alphaCutoff = static_cast<f32>(src.alpha_cutoff);
        mat.doubleSided = src.double_sided;

        auto encoded = encodeMaterial(mat);
        if (!encoded) {
            return encoded.error();
        }
        auto content =
            putObject(std::span<const u8>(encoded.value().bytes.data(), encoded.value().bytes.size()));
        if (!content) {
            return content.error();
        }
        AssetRecord record(m_resource);
        record.name = base + "/material_" + std::to_string(i) + ".mat";
        record.id = assetIdFromName(record.name);
        record.type = AssetType::Material;
        record.content = content.value();
        record.sourcePath = std::string(sourcePath);
        record.sourceContent = sourceHash;
        record.importerVersion = kImporterVersion;
        if (mat.baseColorTexture != 0)
            record.dependencies.push_back(mat.baseColorTexture);
        if (mat.metallicRoughnessTexture != 0)
            record.dependencies.push_back(mat.metallicRoughnessTexture);
        if (mat.normalTexture != 0)
            record.dependencies.push_back(mat.normalTexture);
        if (mat.emissiveTexture != 0)
            record.dependencies.push_back(mat.emissiveTexture);
        if (mat.occlusionTexture != 0)
            record.dependencies.push_back(mat.occlusionTexture);
        std::sort(record.dependencies.begin(), record.dependencies.end());
        record.dependencies.erase(std::unique(record.dependencies.begin(), record.dependencies.end()),
                                  record.dependencies.end());
        materialAssetIds[i] = record.id;
        auto up = upsertRecord(record);
        if (!up) {
            return up.error();
        }
        producedIds.push_back(record.id);
        ++result.materials;
    }

    // Default material if needed.
    AssetId defaultMaterialId = 0;
    auto ensureDefaultMaterial = [&]() -> Result<AssetId> {
        if (defaultMaterialId != 0) {
            return defaultMaterialId;
        }
        MaterialAsset mat;
        auto encoded = encodeMaterial(mat);
        if (!encoded)
            return encoded.error();
        auto content =
            putObject(std::span<const u8>(encoded.value().bytes.data(), encoded.value().bytes.size()));
        if (!content)
            return content.error();
        AssetRecord record(m_resource);
        record.name = base + "/material_default.mat";
        record.id = assetIdFromName(record.name);
        record.type = AssetType::Material;
        record.content = content.value();
        record.sourcePath = std::string(sourcePath);
        record.sourceContent = sourceHash;
        record.importerVersion = kImporterVersion;
        auto up = upsertRecord(record);
        if (!up)
            return up.error();
        defaultMaterialId = record.id;
        producedIds.push_back(record.id);
        ++result.materials;
        return defaultMaterialId;
    };

    // Meshes/primitives
    struct MeshRef {
        AssetId mesh = 0;
        AssetId material = 0;
        BoundingBox bounds;
    };
    std::vector<std::vector<MeshRef>> meshRefs(data->meshes_count);
    for (cgltf_size mi = 0; mi < data->meshes_count; ++mi) {
        const cgltf_mesh& mesh = data->meshes[mi];
        for (cgltf_size pi = 0; pi < mesh.primitives_count; ++pi) {
            const cgltf_primitive& prim = mesh.primitives[pi];
            const cgltf_accessor* posAcc = findAttribute(prim, cgltf_attribute_type_position);
            if (posAcc == nullptr) {
                return makeError(ErrorCode::InvalidData, "primitive missing POSITION");
            }
            const cgltf_accessor* nrmAcc = findAttribute(prim, cgltf_attribute_type_normal);
            const cgltf_accessor* tanAcc = findAttribute(prim, cgltf_attribute_type_tangent);
            const cgltf_accessor* uvAcc = findAttribute(prim, cgltf_attribute_type_texcoord, 0);
            const cgltf_size vertexCount = posAcc->count;
            if (vertexCount == 0 || vertexCount > kMaxImportVertices) {
                return makeError(ErrorCode::OutOfRange, "primitive vertex count is invalid or too large");
            }

            std::pmr::vector<u32> indices(m_resource);
            if (prim.indices != nullptr) {
                if (prim.indices->count > kMaxImportIndices) {
                    return makeError(ErrorCode::OutOfRange, "primitive index count is too large");
                }
                indices.resize(static_cast<usize>(prim.indices->count));
                for (cgltf_size k = 0; k < prim.indices->count; ++k) {
                    indices[static_cast<usize>(k)] =
                        static_cast<u32>(cgltf_accessor_read_index(prim.indices, k));
                    if (indices[static_cast<usize>(k)] >= vertexCount) {
                        return makeError(ErrorCode::InvalidData, "primitive index out of range");
                    }
                }
            } else {
                if (vertexCount > kMaxImportIndices) {
                    return makeError(ErrorCode::OutOfRange, "non-indexed primitive is too large");
                }
                indices.resize(static_cast<usize>(vertexCount));
                for (cgltf_size k = 0; k < vertexCount; ++k) {
                    indices[static_cast<usize>(k)] = static_cast<u32>(k);
                }
            }
            if (indices.size() % 3 != 0) {
                return makeError(ErrorCode::InvalidData,
                                 "triangle primitive index count is not a multiple of 3");
            }

            std::pmr::vector<Vec3> positions(m_resource);
            std::pmr::vector<Vec2> uvs(m_resource);
            std::pmr::vector<Vec4> srcTangents(m_resource);
            positions.resize(static_cast<usize>(vertexCount));
            uvs.resize(static_cast<usize>(vertexCount));
            if (tanAcc != nullptr) {
                srcTangents.resize(static_cast<usize>(vertexCount));
            }
            for (cgltf_size vi = 0; vi < vertexCount; ++vi) {
                Vec3 p;
                if (!readAccessorVec3(*posAcc, vi, p)) {
                    return makeError(ErrorCode::InvalidData, "failed to read POSITION");
                }
                Vec2 uv(0.0f, 0.0f);
                if (uvAcc != nullptr && !readAccessorVec2(*uvAcc, vi, uv)) {
                    return makeError(ErrorCode::InvalidData, "failed to read TEXCOORD_0");
                }
                positions[static_cast<usize>(vi)] = p;
                uvs[static_cast<usize>(vi)] = uv;
                if (tanAcc != nullptr &&
                    !readAccessorVec4(*tanAcc, vi, srcTangents[static_cast<usize>(vi)])) {
                    return makeError(ErrorCode::InvalidData, "failed to read TANGENT");
                }
            }

            MeshAsset meshAsset(m_resource);
            if (nrmAcc != nullptr) {
                meshAsset.vertices.resize(static_cast<usize>(vertexCount));
                for (cgltf_size vi = 0; vi < vertexCount; ++vi) {
                    Vec3 n;
                    if (!readAccessorVec3(*nrmAcc, vi, n)) {
                        return makeError(ErrorCode::InvalidData, "failed to read NORMAL");
                    }
                    const Vec4 tangent = tanAcc != nullptr ? srcTangents[static_cast<usize>(vi)]
                                                           : Vec4(0.0f, 0.0f, 0.0f, 1.0f);
                    meshAsset.vertices[static_cast<usize>(vi)] = MeshVertex{
                        positions[static_cast<usize>(vi)], n, uvs[static_cast<usize>(vi)], tangent};
                }
                meshAsset.indices = indices;
            } else {
                // Flat normals require unshared face vertices: duplicate each triangle corner so
                // adjacent faces never average their normals across a shared index.
                if (indices.size() > kMaxImportVertices) {
                    return makeError(ErrorCode::OutOfRange,
                                     "primitive has too many corners for flat normals");
                }
                meshAsset.vertices.reserve(indices.size());
                meshAsset.indices.resize(indices.size());
                for (usize k = 0; k + 2 < indices.size(); k += 3) {
                    const Vec3& p0 = positions[indices[k]];
                    const Vec3& p1 = positions[indices[k + 1]];
                    const Vec3& p2 = positions[indices[k + 2]];
                    const Vec3 e1(p1.x - p0.x, p1.y - p0.y, p1.z - p0.z);
                    const Vec3 e2(p2.x - p0.x, p2.y - p0.y, p2.z - p0.z);
                    Vec3 n(e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x);
                    const f32 len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                    n = len > 1e-20f ? Vec3(n.x / len, n.y / len, n.z / len) : Vec3(0.0f, 1.0f, 0.0f);
                    for (usize j = 0; j < 3; ++j) {
                        const u32 src = indices[k + j];
                        meshAsset.indices[k + j] = static_cast<u32>(meshAsset.vertices.size());
                        const Vec4 tangent =
                            tanAcc != nullptr ? srcTangents[src] : Vec4(0.0f, 0.0f, 0.0f, 1.0f);
                        meshAsset.vertices.push_back(MeshVertex{positions[src], n, uvs[src], tangent});
                    }
                }
            }
            if (tanAcc == nullptr) {
                const Result<void> generated = generateTangents(meshAsset.vertices, meshAsset.indices);
                if (!generated) {
                    return generated.error();
                }
            }
            // Bounds
            meshAsset.bounds.min = meshAsset.vertices[0].position;
            meshAsset.bounds.max = meshAsset.vertices[0].position;
            for (const auto& vtx : meshAsset.vertices) {
                expandBounds(meshAsset.bounds, vtx.position);
            }

            if (const Result<void> meshlets = generateMeshlets(meshAsset); !meshlets) {
                return meshlets.error();
            }
            auto encoded = encodeMesh(meshAsset);
            if (!encoded) {
                return encoded.error();
            }
            auto content =
                putObject(std::span<const u8>(encoded.value().bytes.data(), encoded.value().bytes.size()));
            if (!content) {
                return content.error();
            }
            AssetRecord record(m_resource);
            record.name = base + "/mesh_" + std::to_string(mi) + "_" + std::to_string(pi) + ".mesh";
            record.id = assetIdFromName(record.name);
            record.type = AssetType::Mesh;
            record.content = content.value();
            record.sourcePath = std::string(sourcePath);
            record.sourceContent = sourceHash;
            record.importerVersion = kImporterVersion;
            auto up = upsertRecord(record);
            if (!up) {
                return up.error();
            }
            producedIds.push_back(record.id);
            ++result.meshes;

            AssetId materialId = 0;
            if (prim.material != nullptr) {
                const auto matIndex = static_cast<size_t>(prim.material - data->materials);
                if (matIndex < materialAssetIds.size()) {
                    materialId = materialAssetIds[matIndex];
                }
            }
            if (materialId == 0) {
                auto def = ensureDefaultMaterial();
                if (!def) {
                    return def.error();
                }
                materialId = def.value();
            }
            meshRefs[mi].push_back(MeshRef{record.id, materialId, meshAsset.bounds});
        }
    }

    // Nodes -> model instances (flattened world transform)
    ModelAsset model(m_resource);
    bool hasBounds = false;
    std::unordered_set<const cgltf_node*> visitedNodes;
    std::vector<std::pair<const cgltf_node*, Mat4f>> stack;
    cgltf_scene* scene = data->scene ? data->scene : (data->scenes_count > 0 ? &data->scenes[0] : nullptr);
    if (scene != nullptr) {
        for (cgltf_size i = 0; i < scene->nodes_count; ++i) {
            stack.push_back({scene->nodes[i], matIdentity()});
        }
    } else {
        for (cgltf_size i = 0; i < data->nodes_count; ++i) {
            if (data->nodes[i].parent == nullptr) {
                stack.push_back({&data->nodes[i], matIdentity()});
            }
        }
    }
    while (!stack.empty()) {
        auto [node, parentWorld] = stack.back();
        stack.pop_back();
        if (node == nullptr || !visitedNodes.insert(node).second) {
            return makeError(ErrorCode::InvalidData, "glTF node hierarchy contains a cycle");
        }
        const Mat4f world = matMul(parentWorld, nodeLocalMatrix(*node));
        if (node->mesh != nullptr) {
            const auto meshIndex = static_cast<size_t>(node->mesh - data->meshes);
            if (meshIndex < meshRefs.size()) {
                for (const MeshRef& ref : meshRefs[meshIndex]) {
                    ModelInstance inst;
                    inst.mesh = ref.mesh;
                    inst.material = ref.material;
                    std::memcpy(inst.world, world.m, sizeof(inst.world));
                    model.instances.push_back(inst);
                    // Compute world bounds from the mesh bounds captured during import.
                    const BoundingBox& b = ref.bounds;
                    const Vec3 corners[8] = {{b.min.x, b.min.y, b.min.z}, {b.max.x, b.min.y, b.min.z},
                                             {b.min.x, b.max.y, b.min.z}, {b.max.x, b.max.y, b.min.z},
                                             {b.min.x, b.min.y, b.max.z}, {b.max.x, b.min.y, b.max.z},
                                             {b.min.x, b.max.y, b.max.z}, {b.max.x, b.max.y, b.max.z}};
                    for (const Vec3& c : corners) {
                        const Vec3 wp = transformPoint(world, c);
                        if (!hasBounds) {
                            model.bounds.min = wp;
                            model.bounds.max = wp;
                            hasBounds = true;
                        } else {
                            expandBounds(model.bounds, wp);
                        }
                    }
                }
            }
        }
        for (cgltf_size c = 0; c < node->children_count; ++c) {
            stack.push_back({node->children[c], world});
        }
    }

    auto encodedModel = encodeModel(model);
    if (!encodedModel) {
        return encodedModel.error();
    }
    auto modelContent =
        putObject(std::span<const u8>(encodedModel.value().bytes.data(), encodedModel.value().bytes.size()));
    if (!modelContent) {
        return modelContent.error();
    }
    AssetRecord modelRecord(m_resource);
    modelRecord.name = modelName;
    modelRecord.id = assetIdFromName(modelRecord.name);
    modelRecord.type = AssetType::Model;
    modelRecord.content = modelContent.value();
    modelRecord.sourcePath = std::string(sourcePath);
    modelRecord.sourceContent = sourceHash;
    modelRecord.importerVersion = kImporterVersion;
    for (const ModelInstance& inst : model.instances) {
        if (inst.mesh != 0)
            modelRecord.dependencies.push_back(inst.mesh);
        if (inst.material != 0)
            modelRecord.dependencies.push_back(inst.material);
    }
    std::sort(modelRecord.dependencies.begin(), modelRecord.dependencies.end());
    modelRecord.dependencies.erase(
        std::unique(modelRecord.dependencies.begin(), modelRecord.dependencies.end()),
        modelRecord.dependencies.end());
    auto upm = upsertRecord(modelRecord);
    if (!upm) {
        return upm.error();
    }
    producedIds.push_back(modelRecord.id);
    ++result.models;
    result.modelId = modelRecord.id;

    auto pruned = removeStaleRecordsForSource(sourcePath, producedIds);
    if (!pruned) {
        return pruned.error();
    }
    auto saved = saveManifest();
    if (!saved) {
        return saved.error();
    }
    return result;
}

}  // namespace spes::assets
