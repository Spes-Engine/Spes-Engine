#pragma once

#include <cstdint>
#include <memory_resource>
#include <vector>

#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/core/types.h"

namespace spes::scene {

// Generational entity handle. Generation 0 is invalid; destroying an entity bumps the generation of its
// slot, so stale handles never alias a newly created entity.
struct Entity {
    u32 index = 0;
    u32 generation = 0;

    constexpr bool isValid() const { return generation != 0; }
    constexpr bool operator==(const Entity&) const = default;
};

class EntityRegistry {
public:
    // When `resource` is null, uses a process-wide AllocatorResource backed by defaultAllocator().
    explicit EntityRegistry(std::pmr::memory_resource* resource = nullptr);

    Entity create();
    void destroy(Entity entity);
    bool isAlive(Entity entity) const;
    u32 aliveCount() const { return m_aliveCount; }
    // Returns the live entity at `index`, or an invalid Entity when the slot is free.
    Entity fromIndex(u32 index) const;
    std::vector<Entity> aliveEntities() const;

    // Restores an exact index/generation when loading a scene file.
    Result<void> restore(u32 index, u32 generation);
    void clear();

private:
    std::pmr::vector<u32> m_generations;  // 0 = free slot, otherwise the live generation
    std::pmr::vector<u32> m_freeIndices;
    u32 m_aliveCount = 0;
};

}  // namespace spes::scene
