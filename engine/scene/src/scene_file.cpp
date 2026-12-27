#include "spes/scene/scene_file.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "spes/platform/filesystem.h"
#include "spes/scene/component.h"

namespace spes::scene {

namespace {

constexpr u32 kSceneFormatVersion = 1;

std::vector<std::string_view> splitLines(std::string_view text) {
    std::vector<std::string_view> lines;
    usize start = 0;
    while (start <= text.size()) {
        const usize end = text.find('\n', start);
        const usize stop = end == std::string_view::npos ? text.size() : end;
        std::string_view line = text.substr(start, stop - start);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1u);
        }
        lines.push_back(line);
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1u;
    }
    return lines;
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1u);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1u);
    }
    return text;
}

}  // namespace

Result<void> saveScene(const World& world, std::string_view path) {
    std::string out = "spes_scene " + std::to_string(kSceneFormatVersion) + "\n";
    for (const ComponentId id : world.componentOrder()) {
        const ComponentStorageBase* storage = world.storage(id);
        if (storage == nullptr) {
            continue;
        }
        out += "component ";
        out += std::to_string(id);
        out += ' ';
        out += storage->name();
        out += ' ';
        out += std::to_string(storage->version());
        out += '\n';
    }
    const std::vector<Entity> entities = world.sortedEntities();
    for (const Entity entity : entities) {
        out += "entity ";
        out += std::to_string(entity.index);
        out += ' ';
        out += std::to_string(entity.generation);
        out += '\n';
        for (const ComponentId id : world.componentOrder()) {
            const ComponentStorageBase* storage = world.storage(id);
            if (storage != nullptr && storage->has(entity)) {
                out += "  ";
                storage->serializeEntity(entity, out);
            }
        }
    }
    return writeFileText(path, out);
}

Result<void> loadScene(World& world, std::string_view path) {
    Result<std::string> text = readFileText(path);
    if (!text) {
        return text.error();
    }
    const std::vector<std::string_view> lines = splitLines(text.value());
    usize lineIndex = 0;
    while (lineIndex < lines.size() && trim(lines[lineIndex]).empty()) {
        ++lineIndex;
    }
    if (lineIndex >= lines.size() ||
        trim(lines[lineIndex]) != "spes_scene " + std::to_string(kSceneFormatVersion)) {
        return makeError(ErrorCode::InvalidData, "missing or unsupported spes_scene header");
    }
    ++lineIndex;

    std::vector<std::string_view> tokens;
    std::vector<ComponentStorageBase*> declared;
    for (; lineIndex < lines.size(); ++lineIndex) {
        const std::string_view line = trim(lines[lineIndex]);
        if (line.empty()) {
            continue;
        }
        splitTokens(line, tokens);
        if (tokens[0] != "component") {
            break;
        }
        u32 id = 0;
        u32 version = 0;
        if (tokens.size() != 4u || !parseUInt(tokens[1], id) || id != declared.size() ||
            !parseUInt(tokens[3], version)) {
            return makeError(ErrorCode::InvalidData, "malformed component declaration");
        }
        const ComponentId found = world.findComponent(tokens[2]);
        if (found == kInvalidComponentId) {
            return makeError(ErrorCode::InvalidData, "unknown component name in scene file");
        }
        ComponentStorageBase* storage = world.storage(found);
        if (storage == nullptr || storage->version() != version) {
            return makeError(ErrorCode::InvalidData, "component version mismatch in scene file");
        }
        declared.push_back(storage);
    }

    if (declared.size() != world.componentOrder().size()) {
        return makeError(ErrorCode::InvalidData, "scene file does not declare all registered components");
    }

    world.clear();
    u32 expectedIndex = 0;
    Entity activeEntity;
    for (; lineIndex < lines.size(); ++lineIndex) {
        const std::string_view raw = lines[lineIndex];
        const std::string_view line = trim(raw);
        if (line.empty()) {
            continue;
        }
        const bool isEntityLine = !raw.empty() && raw[0] != ' ' && raw[0] != '\t';
        if (isEntityLine) {
            splitTokens(line, tokens);
            u32 index = 0;
            u32 generation = 0;
            if (tokens.size() != 3u || tokens[0] != "entity" || !parseUInt(tokens[1], index) ||
                !parseUInt(tokens[2], generation) || index != expectedIndex) {
                return makeError(ErrorCode::InvalidData, "malformed or out-of-order entity line");
            }
            const Result<void> restored = world.entities().restore(index, generation);
            if (!restored) {
                return restored.error();
            }
            activeEntity = Entity{index, generation};
            ++expectedIndex;
            continue;
        }
        splitTokens(line, tokens);
        if (tokens.empty() || !activeEntity.isValid()) {
            return makeError(ErrorCode::InvalidData, "component line without an entity");
        }
        const ComponentId id = world.findComponent(tokens[0]);
        if (id == kInvalidComponentId) {
            return makeError(ErrorCode::InvalidData, "unknown component name in scene file");
        }
        ComponentStorageBase* storage = world.storage(id);
        if (storage->has(activeEntity)) {
            return makeError(ErrorCode::InvalidData, "duplicate component on an entity");
        }
        const Result<void> parsed = storage->deserializeEntity(
            activeEntity, std::span<const std::string_view>(tokens.data() + 1u, tokens.size() - 1u));
        if (!parsed) {
            return parsed.error();
        }
    }
    return {};
}

}  // namespace spes::scene
