#include "spes/assets/asset_database.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

#include "spes/core/log.h"
#include "spes/platform/filesystem.h"

namespace spes::assets {
namespace {

std::string joinPath(std::string_view a, std::string_view b) {
    if (a.empty()) {
        return std::string(b);
    }
    if (a.back() == '/' || a.back() == '\\') {
        return std::string(a) + std::string(b);
    }
    return std::string(a) + "/" + std::string(b);
}

std::string parentPath(std::string_view path) {
    const usize slash = path.find_last_of("/\\");
    if (slash == std::string_view::npos) {
        return {};
    }
    return std::string(path.substr(0, slash));
}

std::string hexU64(u64 value) {
    char buf[17] = {};
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(value));
    return std::string(buf);
}

Result<u64> parseU64Hex(std::string_view text) {
    u64 value = 0;
    const auto* begin = text.data();
    const auto* end = text.data() + text.size();
    auto [ptr, ec] = std::from_chars(begin, end, value, 16);
    if (ec != std::errc() || ptr != end) {
        return makeError(ErrorCode::InvalidData, "invalid hex u64");
    }
    return value;
}

std::string quote(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (char c : s) {
        if (c == '\\' || c == '"') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

Result<std::string> unquote(std::string_view s) {
    if (s.size() < 2 || s.front() != '"' || s.back() != '"') {
        return makeError(ErrorCode::InvalidData, "invalid quoted string");
    }
    std::string out;
    out.reserve(s.size() - 2);
    for (usize i = 1; i + 1 < s.size(); ++i) {
        if (s[i] == '\\' && i + 2 <= s.size()) {
            ++i;
            out.push_back(s[i]);
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::vector<std::string_view> splitWs(std::string_view line) {
    std::vector<std::string_view> parts;
    usize i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
            ++i;
        }
        if (i >= line.size()) {
            break;
        }
        if (line[i] == '"') {
            usize j = i + 1;
            while (j < line.size()) {
                if (line[j] == '\\') {
                    j += 2;
                    continue;
                }
                if (line[j] == '"') {
                    ++j;
                    break;
                }
                ++j;
            }
            parts.push_back(line.substr(i, j - i));
            i = j;
        } else {
            usize j = i;
            while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r') {
                ++j;
            }
            parts.push_back(line.substr(i, j - i));
            i = j;
        }
    }
    return parts;
}

Result<void> atomicWriteFile(std::string_view path, std::span<const u8> bytes) {
    const std::string tmp = std::string(path) + ".tmp";
    auto written = writeFileBytes(tmp, bytes);
    if (!written) {
        return written.error();
    }
    auto renamed = renameFile(tmp, path);
    if (!renamed) {
        (void)removeFile(tmp);
        return renamed.error();
    }
    return Result<void>{};
}

}  // namespace

AssetDatabase::AssetDatabase(std::string root, std::pmr::memory_resource* resource)
    : m_root(std::move(root)), m_resource(resource), m_records(resource) {}

std::string AssetDatabase::objectPath(const ContentId& id) const {
    const std::string hex = toHex(id);
    return joinPath(joinPath(joinPath(m_root, "objects"), hex.substr(0, 2)), hex.substr(2));
}

std::string AssetDatabase::manifestPath() const {
    return joinPath(m_root, "manifest.spm");
}

const AssetRecord* AssetDatabase::find(AssetId id) const {
    for (const AssetRecord& r : m_records) {
        if (r.id == id) {
            return &r;
        }
    }
    return nullptr;
}

const AssetRecord* AssetDatabase::findByName(std::string_view name) const {
    for (const AssetRecord& r : m_records) {
        if (r.name == name) {
            return &r;
        }
    }
    return nullptr;
}

Result<void> AssetDatabase::loadManifest() {
    m_records.clear();
    const std::string path = manifestPath();
    if (!pathExists(path)) {
        return Result<void>{};
    }
    auto textR = readFileText(path);
    if (!textR) {
        return textR.error();
    }
    const std::string& text = textR.value();
    usize start = 0;
    while (start < text.size()) {
        usize end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string_view line(text.data() + start, end - start);
        start = end + 1;
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const auto parts = splitWs(line);
        if (parts.size() < 8 || parts[0] != "asset") {
            return makeError(ErrorCode::InvalidData, "invalid manifest line");
        }
        AssetRecord record(m_resource);
        auto idR = parseU64Hex(parts[1]);
        auto typeR = assetTypeFromName(parts[2]);
        auto nameR = unquote(parts[3]);
        auto contentR = contentIdFromHex(parts[4]);
        auto sourceR = unquote(parts[5]);
        auto sourceContentR = contentIdFromHex(parts[6]);
        auto importerR = parseU64Hex(parts[7]);
        if (!idR || !typeR || !nameR || !contentR || !sourceR || !sourceContentR || !importerR) {
            return makeError(ErrorCode::InvalidData, "invalid manifest record");
        }
        record.id = idR.value();
        record.type = typeR.value();
        record.name = nameR.value();
        record.content = contentR.value();
        record.sourcePath = sourceR.value();
        record.sourceContent = sourceContentR.value();
        record.importerVersion = static_cast<u32>(importerR.value());
        for (usize i = 8; i < parts.size(); ++i) {
            auto dep = parseU64Hex(parts[i]);
            if (!dep) {
                return makeError(ErrorCode::InvalidData, "invalid manifest dependency");
            }
            record.dependencies.push_back(dep.value());
        }
        m_records.push_back(std::move(record));
    }
    std::sort(m_records.begin(), m_records.end(), [](const AssetRecord& a, const AssetRecord& b) {
        if (a.name != b.name) {
            return a.name < b.name;
        }
        return a.id < b.id;
    });
    return Result<void>{};
}

Result<void> AssetDatabase::saveManifest() const {
    std::pmr::vector<AssetRecord> sorted(m_records.begin(), m_records.end(), m_resource);
    std::sort(sorted.begin(), sorted.end(), [](const AssetRecord& a, const AssetRecord& b) {
        if (a.name != b.name) {
            return a.name < b.name;
        }
        return a.id < b.id;
    });
    std::string out;
    out += "# spes asset manifest v1\n";
    for (const AssetRecord& r : sorted) {
        out += "asset ";
        out += hexU64(r.id);
        out += ' ';
        out += assetTypeName(r.type);
        out += ' ';
        out += quote(r.name);
        out += ' ';
        out += toHex(r.content);
        out += ' ';
        out += quote(r.sourcePath);
        out += ' ';
        out += toHex(r.sourceContent);
        out += ' ';
        out += hexU64(r.importerVersion);
        for (AssetId dep : r.dependencies) {
            out += ' ';
            out += hexU64(dep);
        }
        out += '\n';
    }
    auto mk = createDirectories(m_root);
    if (!mk) {
        return mk.error();
    }
    return atomicWriteFile(manifestPath(),
                           std::span<const u8>(reinterpret_cast<const u8*>(out.data()), out.size()));
}

Result<ContentId> AssetDatabase::putObject(std::span<const u8> bytes) {
    const ContentId id = computeSha256(bytes);
    const std::string path = objectPath(id);
    if (pathExists(path)) {
        return id;
    }
    const std::string dir = parentPath(path);
    if (!dir.empty()) {
        auto mk = createDirectories(dir);
        if (!mk) {
            return mk.error();
        }
    }
    auto written = atomicWriteFile(path, bytes);
    if (!written) {
        return written.error();
    }
    return id;
}

Result<std::pmr::vector<u8>> AssetDatabase::readObject(const ContentId& id) const {
    const std::string path = objectPath(id);
    std::pmr::vector<u8> bytes(m_resource);
    auto read = readFileBytes(path, bytes);
    if (!read) {
        return read.error();
    }
    const ContentId actual = computeSha256(std::span<const u8>(bytes.data(), bytes.size()));
    if (actual != id) {
        return makeError(ErrorCode::InvalidData, "asset object content hash mismatch (corrupted)");
    }
    return bytes;
}

Result<void> AssetDatabase::removeObject(const ContentId& id) const {
    return removeFile(objectPath(id));
}

Result<void> AssetDatabase::upsertRecord(const AssetRecord& record) {
    for (AssetRecord& existing : m_records) {
        if (existing.id == record.id) {
            existing = record;
            std::sort(m_records.begin(), m_records.end(), [](const AssetRecord& a, const AssetRecord& b) {
                if (a.name != b.name) {
                    return a.name < b.name;
                }
                return a.id < b.id;
            });
            return Result<void>{};
        }
    }
    m_records.push_back(record);
    std::sort(m_records.begin(), m_records.end(), [](const AssetRecord& a, const AssetRecord& b) {
        if (a.name != b.name) {
            return a.name < b.name;
        }
        return a.id < b.id;
    });
    return Result<void>{};
}

Result<void> AssetDatabase::removeStaleRecordsForSource(std::string_view sourcePath,
                                                        std::span<const AssetId> keepIds) {
    std::unordered_set<AssetId> keep(keepIds.begin(), keepIds.end());
    const auto oldSize = m_records.size();
    m_records.erase(std::remove_if(m_records.begin(), m_records.end(),
                                   [&](const AssetRecord& record) {
                                       return record.sourcePath == sourcePath && keep.count(record.id) == 0;
                                   }),
                    m_records.end());
    if (m_records.size() != oldSize) {
        std::sort(m_records.begin(), m_records.end(), [](const AssetRecord& a, const AssetRecord& b) {
            if (a.name != b.name) {
                return a.name < b.name;
            }
            return a.id < b.id;
        });
    }
    return Result<void>{};
}

Result<std::pmr::vector<AssetId>> AssetDatabase::dependenciesOf(AssetId id) const {
    const AssetRecord* record = find(id);
    if (record == nullptr) {
        return makeError(ErrorCode::NotFound, "asset record not found");
    }
    return std::pmr::vector<AssetId>(record->dependencies.begin(), record->dependencies.end(), m_resource);
}

Result<std::pmr::vector<AssetId>> AssetDatabase::dependentsOf(AssetId id) const {
    std::pmr::vector<AssetId> out(m_resource);
    for (const AssetRecord& record : m_records) {
        for (AssetId dep : record.dependencies) {
            if (dep == id) {
                out.push_back(record.id);
                break;
            }
        }
    }
    return out;
}

Result<std::pmr::vector<AssetId>> AssetDatabase::topologicalOrder(AssetId rootId) const {
    std::pmr::vector<AssetId> order(m_resource);
    std::unordered_map<AssetId, u8> state;
    state.reserve(m_records.size() * 2);

    struct Frame {
        AssetId id;
        usize depIndex;
    };
    std::pmr::vector<Frame> stack(m_resource);

    auto visit = [&](AssetId start) -> Result<void> {
        auto it = state.find(start);
        if (it != state.end()) {
            if (it->second == 2) {
                return Result<void>{};
            }
            if (it->second == 1) {
                return makeError(ErrorCode::InvalidData, "asset dependency cycle detected");
            }
        }
        const AssetRecord* record = find(start);
        if (record == nullptr) {
            return makeError(ErrorCode::NotFound, "asset dependency record missing");
        }
        state[start] = 1;
        stack.push_back(Frame{start, 0});
        while (!stack.empty()) {
            Frame& frame = stack.back();
            const AssetRecord* current = find(frame.id);
            if (current == nullptr) {
                return makeError(ErrorCode::NotFound, "asset dependency record missing");
            }
            if (frame.depIndex < current->dependencies.size()) {
                const AssetId dep = current->dependencies[frame.depIndex++];
                auto depState = state.find(dep);
                if (depState == state.end()) {
                    if (find(dep) == nullptr) {
                        return makeError(ErrorCode::NotFound, "asset dependency record missing");
                    }
                    state[dep] = 1;
                    stack.push_back(Frame{dep, 0});
                    continue;
                }
                if (depState->second == 1) {
                    return makeError(ErrorCode::InvalidData, "asset dependency cycle detected");
                }
                continue;
            }
            state[frame.id] = 2;
            order.push_back(frame.id);
            stack.pop_back();
        }
        return Result<void>{};
    };

    auto result = visit(rootId);
    if (!result) {
        return result.error();
    }
    return order;
}

Result<std::pmr::vector<ContentId>> AssetDatabase::garbageCollect() {
    std::unordered_set<std::string> referenced;
    referenced.reserve(m_records.size() * 2);
    for (const AssetRecord& r : m_records) {
        referenced.insert(toHex(r.content));
    }
    std::pmr::vector<ContentId> removed(m_resource);
    const std::string objects = joinPath(m_root, "objects");
    if (!pathExists(objects)) {
        return removed;
    }
    // list two-level object store: objects/<2hex>/<rest>
    auto top = listDirectory(objects);
    if (!top) {
        return top.error();
    }
    for (const FileEntry& dir : top.value()) {
        if (!dir.isDirectory || dir.name.size() != 2) {
            continue;
        }
        const std::string subdir = joinPath(objects, dir.name);
        auto files = listDirectory(subdir);
        if (!files) {
            return files.error();
        }
        for (const FileEntry& file : files.value()) {
            if (!file.isRegularFile || file.name.size() != 62) {
                continue;
            }
            const std::string hex = dir.name + file.name;
            if (referenced.find(hex) != referenced.end()) {
                continue;
            }
            auto parsed = contentIdFromHex(hex);
            if (!parsed) {
                continue;
            }
            auto rem = removeFile(joinPath(subdir, file.name));
            if (!rem) {
                return rem.error();
            }
            removed.push_back(parsed.value());
        }
    }
    return removed;
}

Result<std::pmr::vector<u8>> AssetDatabase::readVerifiedObject(const AssetRecord& record) const {
    auto bytes = readObject(record.content);
    if (!bytes) {
        return bytes.error();
    }
    return bytes;
}

Result<MeshAsset> AssetDatabase::loadMesh(AssetId id) const {
    const AssetRecord* record = find(id);
    if (record == nullptr || record->type != AssetType::Mesh) {
        return makeError(ErrorCode::NotFound, "mesh asset not found");
    }
    auto bytes = readVerifiedObject(*record);
    if (!bytes) {
        return bytes.error();
    }
    return decodeMesh(std::span<const u8>(bytes.value().data(), bytes.value().size()), *m_resource);
}

Result<TextureAsset> AssetDatabase::loadTexture(AssetId id) const {
    const AssetRecord* record = find(id);
    if (record == nullptr || record->type != AssetType::Texture) {
        return makeError(ErrorCode::NotFound, "texture asset not found");
    }
    auto bytes = readVerifiedObject(*record);
    if (!bytes) {
        return bytes.error();
    }
    return decodeTexture(std::span<const u8>(bytes.value().data(), bytes.value().size()), *m_resource);
}

Result<MaterialAsset> AssetDatabase::loadMaterial(AssetId id) const {
    const AssetRecord* record = find(id);
    if (record == nullptr || record->type != AssetType::Material) {
        return makeError(ErrorCode::NotFound, "material asset not found");
    }
    auto bytes = readVerifiedObject(*record);
    if (!bytes) {
        return bytes.error();
    }
    return decodeMaterial(std::span<const u8>(bytes.value().data(), bytes.value().size()));
}

Result<ModelAsset> AssetDatabase::loadModel(AssetId id) const {
    const AssetRecord* record = find(id);
    if (record == nullptr || record->type != AssetType::Model) {
        return makeError(ErrorCode::NotFound, "model asset not found");
    }
    auto bytes = readVerifiedObject(*record);
    if (!bytes) {
        return bytes.error();
    }
    return decodeModel(std::span<const u8>(bytes.value().data(), bytes.value().size()), *m_resource);
}

}  // namespace spes::assets
