#include "spes/scene/world.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "spes/core/assert.h"

namespace spes::scene {

namespace {

constexpr u32 kNoIndex = 0xFFFFFFFFu;

}  // namespace

DynamicComponentStorage::DynamicComponentStorage(const DynamicComponentDesc& desc,
                                                 std::pmr::memory_resource* resource)
    : m_name(desc.name), m_version(desc.version), m_stride(std::max(1u, desc.sizeBytes)),
      m_entities(resource), m_data(resource), m_sparse(resource) {
    m_fieldNames.reserve(desc.fields.size());
    for (const ComponentField& field : desc.fields) {
        m_fieldNames.emplace_back(field.name);
    }
    std::vector<ComponentField> fields;
    fields.reserve(desc.fields.size());
    for (usize i = 0; i < desc.fields.size(); ++i) {
        fields.push_back({m_fieldNames[i].c_str(), desc.fields[i].type, desc.fields[i].offset});
    }
    m_ownedFields = std::move(fields);
    m_desc = DynamicComponentDesc{
        .name = m_name.c_str(), .version = m_version, .sizeBytes = m_stride, .fields = m_ownedFields};
}

void DynamicComponentStorage::serializeEntity(Entity entity, std::string& out) const {
    const u32 index = denseIndex(entity);
    SPES_ASSERT(index != kNoIndex, "serializeEntity called for an entity without this component");
    out += name();
    const u8* bytes = m_data.data() + static_cast<usize>(index) * m_stride;
    for (const ComponentField& field : m_desc.fields) {
        out += ' ';
        if (field.type == FieldType::Float) {
            f32 value = 0.0f;
            std::memcpy(&value, bytes + field.offset, sizeof(value));
            appendFloat(out, value);
        } else {
            u32 value = 0;
            std::memcpy(&value, bytes + field.offset, sizeof(value));
            out += std::to_string(value);
        }
    }
    out += '\n';
}

Result<void> DynamicComponentStorage::deserializeEntity(Entity entity,
                                                        std::span<const std::string_view> fields) {
    if (fields.size() != m_desc.fields.size()) {
        return makeError(ErrorCode::InvalidData, "wrong field count for dynamic component");
    }
    std::vector<u8> bytes(m_stride, 0);
    for (usize i = 0; i < fields.size(); ++i) {
        const ComponentField& field = m_desc.fields[i];
        if (field.type == FieldType::Float) {
            f32 value = 0.0f;
            if (!parseFloat(fields[i], value)) {
                return makeError(ErrorCode::InvalidData, "invalid float in dynamic component");
            }
            std::memcpy(bytes.data() + field.offset, &value, sizeof(value));
        } else {
            u32 value = 0;
            if (!parseUInt(fields[i], value)) {
                return makeError(ErrorCode::InvalidData, "invalid integer in dynamic component");
            }
            std::memcpy(bytes.data() + field.offset, &value, sizeof(value));
        }
    }
    add(entity, bytes.data());
    return {};
}

u32 DynamicComponentStorage::denseIndex(Entity entity) const {
    if (!entity.isValid() || entity.index >= m_sparse.size()) {
        return kNoIndex;
    }
    const u32 densePlusOne = m_sparse[entity.index];
    if (densePlusOne == 0u || static_cast<usize>(densePlusOne - 1u) >= m_entities.size()) {
        return kNoIndex;
    }
    return m_entities[densePlusOne - 1u] == entity ? densePlusOne - 1u : kNoIndex;
}

bool DynamicComponentStorage::has(Entity entity) const {
    return denseIndex(entity) != kNoIndex;
}

u8* DynamicComponentStorage::get(Entity entity) {
    const u32 dense = denseIndex(entity);
    return dense == kNoIndex ? nullptr : m_data.data() + static_cast<usize>(dense) * m_stride;
}

const u8* DynamicComponentStorage::get(Entity entity) const {
    const u32 dense = denseIndex(entity);
    return dense == kNoIndex ? nullptr : m_data.data() + static_cast<usize>(dense) * m_stride;
}

u8* DynamicComponentStorage::add(Entity entity, const void* data) {
    SPES_ASSERT(entity.isValid(), "cannot add a component to an invalid entity");
    SPES_ASSERT(!has(entity), "entity already has this component");
    if (m_sparse.size() <= entity.index) {
        m_sparse.resize(static_cast<usize>(entity.index) + 1u, 0u);
    }
    const u32 dense = static_cast<u32>(size());
    m_sparse[entity.index] = dense + 1u;
    m_entities.push_back(entity);
    const usize offset = m_data.size();
    m_data.resize(offset + m_stride, 0u);
    if (data != nullptr) {
        std::memcpy(m_data.data() + offset, data, m_stride);
    }
    return m_data.data() + offset;
}

void DynamicComponentStorage::clear() {
    m_entities.clear();
    m_data.clear();
    std::fill(m_sparse.begin(), m_sparse.end(), 0u);
}

bool DynamicComponentStorage::remove(Entity entity) {
    const u32 dense = denseIndex(entity);
    if (dense == kNoIndex) {
        return false;
    }
    const usize last = size() - 1u;
    if (dense != last) {
        m_entities[dense] = m_entities[last];
        std::memcpy(m_data.data() + static_cast<usize>(dense) * m_stride, m_data.data() + last * m_stride,
                    m_stride);
        m_sparse[m_entities[dense].index] = dense + 1u;
    }
    m_entities.pop_back();
    m_data.resize(m_data.size() - m_stride);
    m_sparse[entity.index] = 0u;
    return true;
}

World::World(Allocator& allocator) : m_resource(allocator), m_entities(&m_resource) {
    registerComponent<Name>();
    registerComponent<Transform>();
    registerComponent<MeshRenderer>();
    registerComponent<DirectionalLight>();
}

void World::destroyEntity(Entity entity) {
    if (!m_entities.isAlive(entity)) {
        return;
    }
    for (const auto& storage : m_storages) {
        storage->remove(entity);
    }
    m_entities.destroy(entity);
}

ComponentId World::addStorage(std::unique_ptr<ComponentStorageBase> storage) {
    const ComponentId id = static_cast<ComponentId>(m_storages.size());
    m_storages.push_back(std::move(storage));
    m_order.push_back(id);
    return id;
}

ComponentId World::registerDynamicComponent(const DynamicComponentDesc& desc) {
    const ComponentId existing = findComponent(desc.name);
    if (existing != kInvalidComponentId) {
        const ComponentStorageBase* current = storage(existing);
        if (current->version() != desc.version) {
            return kInvalidComponentId;
        }
        return existing;
    }
    return addStorage(std::make_unique<DynamicComponentStorage>(desc, &m_resource));
}

ComponentId World::findComponent(std::string_view name) const {
    for (usize i = 0; i < m_storages.size(); ++i) {
        if (name == m_storages[i]->name()) {
            return static_cast<ComponentId>(i);
        }
    }
    return kInvalidComponentId;
}

ComponentStorageBase* World::storage(ComponentId id) {
    return id < m_storages.size() ? m_storages[id].get() : nullptr;
}

const ComponentStorageBase* World::storage(ComponentId id) const {
    return id < m_storages.size() ? m_storages[id].get() : nullptr;
}

ComponentStorageBase* dynamicStorage(World& world, std::string_view name) {
    const ComponentId id = world.findComponent(name);
    ComponentStorageBase* base = id == kInvalidComponentId ? nullptr : world.storage(id);
    return base != nullptr && base->hasFieldLayout() ? base : nullptr;
}

const ComponentStorageBase* dynamicStorage(const World& world, std::string_view name) {
    const ComponentId id = world.findComponent(name);
    const ComponentStorageBase* base = id == kInvalidComponentId ? nullptr : world.storage(id);
    return base != nullptr && base->hasFieldLayout() ? base : nullptr;
}

bool World::addDynamic(std::string_view name, Entity entity, const void* data) {
    ComponentStorageBase* typed = dynamicStorage(*this, name);
    if (typed == nullptr || !m_entities.isAlive(entity) || typed->has(entity)) {
        return false;
    }
    typed->addBytes(entity, data);
    return true;
}

bool World::removeDynamic(std::string_view name, Entity entity) {
    ComponentStorageBase* typed = dynamicStorage(*this, name);
    return typed != nullptr && typed->remove(entity);
}

bool World::getDynamic(std::string_view name, Entity entity, void* outData, u32 sizeBytes) const {
    const ComponentStorageBase* typed = dynamicStorage(*this, name);
    if (typed == nullptr || sizeBytes != typed->stride()) {
        return false;
    }
    const u8* bytes = typed->getBytes(entity);
    if (bytes == nullptr) {
        return false;
    }
    if (outData != nullptr) {
        std::memcpy(outData, bytes, sizeBytes);
    }
    return true;
}

bool World::setDynamic(std::string_view name, Entity entity, const void* data, u32 sizeBytes) {
    ComponentStorageBase* typed = dynamicStorage(*this, name);
    if (typed == nullptr || data == nullptr || sizeBytes != typed->stride()) {
        return false;
    }
    u8* bytes = typed->getBytes(entity);
    if (bytes == nullptr) {
        return false;
    }
    std::memcpy(bytes, data, sizeBytes);
    return true;
}

std::vector<Entity> World::sortedEntities() const {
    std::vector<Entity> result;
    for (const auto& storage : m_storages) {
        for (usize i = 0; i < storage->size(); ++i) {
            const Entity entity = storage->entities()[i];
            if (m_entities.isAlive(entity)) {
                result.push_back(entity);
            }
        }
    }
    std::sort(result.begin(), result.end(), [](Entity a, Entity b) { return a.index < b.index; });
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

void World::clear() {
    for (auto& storage : m_storages) {
        storage->clear();
    }
    m_entities.clear();
}

}  // namespace spes::scene
