#pragma once

#include <memory>
#include <memory_resource>
#include <span>
#include <string_view>
#include <vector>

#include "spes/core/memory.h"
#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/scene/component.h"
#include "spes/scene/components.h"
#include "spes/scene/entity.h"

namespace spes::scene {

// Sparse-set storage for components registered at runtime through the C gameplay ABI. Each component is
// a plain-data struct described by a list of float/u32 fields for serialization.
class DynamicComponentStorage final : public ComponentStorageBase {
public:
    DynamicComponentStorage(const DynamicComponentDesc& desc, std::pmr::memory_resource* resource);

    const char* name() const override { return m_name.c_str(); }
    u32 version() const override { return m_version; }
    usize size() const override { return m_data.size() / m_stride; }
    const Entity* entities() const override { return m_entities.data(); }
    void serializeEntity(Entity entity, std::string& out) const override;
    Result<void> deserializeEntity(Entity entity, std::span<const std::string_view> fields) override;

    u8* get(Entity entity);
    const u8* get(Entity entity) const;
    u8* add(Entity entity, const void* data);
    bool remove(Entity entity) override;
    bool has(Entity entity) const override;
    u32 stride() const override { return m_stride; }
    bool hasFieldLayout() const override { return true; }
    u8* getBytes(Entity entity) override { return get(entity); }
    const u8* getBytes(Entity entity) const override { return get(entity); }
    u8* addBytes(Entity entity, const void* data) override { return add(entity, data); }
    void clear() override;
    const DynamicComponentDesc& desc() const { return m_desc; }

private:
    u32 denseIndex(Entity entity) const;

    std::string m_name;
    std::vector<ComponentField> m_ownedFields;
    DynamicComponentDesc m_desc;
    std::vector<std::string> m_fieldNames;
    u32 m_version = 1;
    u32 m_stride = 1;
    std::pmr::vector<Entity> m_entities;
    std::pmr::vector<u8> m_data;
    std::pmr::vector<u32> m_sparse;
};

// Owns the entity registry and one sparse-set storage per registered component type. Systems are plain
// functions calling forEach<Components...>() over the world.
class World {
public:
    explicit World(Allocator& allocator = defaultAllocator());

    EntityRegistry& entities() { return m_entities; }
    const EntityRegistry& entities() const { return m_entities; }

    template <typename T> ComponentId registerComponent() {
        const ComponentId existing = findComponent(ComponentTraits<T>::name);
        if (existing != kInvalidComponentId) {
            return existing;
        }
        return addStorage(std::make_unique<ComponentStorage<T>>(&m_resource));
    }

    ComponentId registerDynamicComponent(const DynamicComponentDesc& desc);
    ComponentId findComponent(std::string_view name) const;
    ComponentStorageBase* storage(ComponentId id);
    const ComponentStorageBase* storage(ComponentId id) const;

    template <typename T> ComponentStorage<T>* storage() {
        const ComponentId id = findComponent(ComponentTraits<T>::name);
        if (id == kInvalidComponentId) {
            return nullptr;
        }
        return static_cast<ComponentStorage<T>*>(m_storages[id].get());
    }
    template <typename T> const ComponentStorage<T>* storage() const {
        const ComponentId id = findComponent(ComponentTraits<T>::name);
        if (id == kInvalidComponentId) {
            return nullptr;
        }
        return static_cast<const ComponentStorage<T>*>(m_storages[id].get());
    }

    // Destroys an entity and removes all of its components from every storage.
    void destroyEntity(Entity entity);

    template <typename T> T* add(Entity entity, T value = {}) {
        SPES_ASSERT(m_entities.isAlive(entity), "cannot add a component to a dead entity");
        ComponentStorage<T>* typed = storage<T>();
        SPES_ASSERT(typed != nullptr, "component type is not registered");
        return &typed->add(entity, std::move(value));
    }
    template <typename T> bool remove(Entity entity) {
        ComponentStorage<T>* typed = storage<T>();
        return typed != nullptr && typed->remove(entity);
    }
    template <typename T> T* get(Entity entity) {
        if (!m_entities.isAlive(entity)) {
            return nullptr;
        }
        ComponentStorage<T>* typed = storage<T>();
        return typed != nullptr ? typed->get(entity) : nullptr;
    }
    template <typename T> const T* get(Entity entity) const {
        if (!m_entities.isAlive(entity)) {
            return nullptr;
        }
        const ComponentStorage<T>* typed = storage<T>();
        return typed != nullptr ? typed->get(entity) : nullptr;
    }
    template <typename T> bool has(Entity entity) const { return get<T>(entity) != nullptr; }

    template <typename... Cs> bool hasAll(Entity entity) const { return (has<Cs>(entity) && ...); }

    template <typename... Cs, typename Fn> void forEach(Fn&& fn) {
        static_assert(sizeof...(Cs) > 0, "forEach needs at least one component");
        using First = typename FirstType<Cs...>::type;
        ComponentStorage<First>* first = storage<First>();
        if (first == nullptr) {
            return;
        }
        for (usize i = 0; i < first->size(); ++i) {
            const Entity entity = first->entities()[i];
            if (!m_entities.isAlive(entity) || !hasAll<Cs...>(entity)) {
                continue;
            }
            fn(entity, *get<Cs>(entity)...);
        }
    }
    template <typename... Cs, typename Fn> void forEach(Fn&& fn) const {
        static_assert(sizeof...(Cs) > 0, "forEach needs at least one component");
        using First = typename FirstType<Cs...>::type;
        const ComponentStorage<First>* first = storage<First>();
        if (first == nullptr) {
            return;
        }
        for (usize i = 0; i < first->size(); ++i) {
            const Entity entity = first->entities()[i];
            if (!m_entities.isAlive(entity) || !hasAll<Cs...>(entity)) {
                continue;
            }
            fn(entity, *get<Cs>(entity)...);
        }
    }

    // Helpers used by the C gameplay ABI; `name` refers to a registered dynamic component.
    bool addDynamic(std::string_view name, Entity entity, const void* data = nullptr);
    bool removeDynamic(std::string_view name, Entity entity);
    bool getDynamic(std::string_view name, Entity entity, void* outData, u32 sizeBytes) const;
    bool setDynamic(std::string_view name, Entity entity, const void* data, u32 sizeBytes);

    // Returns live entities sorted by index, for deterministic scene serialization.
    std::vector<Entity> sortedEntities() const;
    std::span<const ComponentId> componentOrder() const { return m_order; }

    void clear();

private:
    template <typename T, typename...> struct FirstType {
        using type = T;
    };

    ComponentId addStorage(std::unique_ptr<ComponentStorageBase> storage);

    AllocatorResource m_resource;
    EntityRegistry m_entities{&m_resource};
    std::vector<std::unique_ptr<ComponentStorageBase>> m_storages;
    std::vector<ComponentId> m_order;
};

}  // namespace spes::scene
