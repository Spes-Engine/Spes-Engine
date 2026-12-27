#include "spes/scene/entity.h"

#include <algorithm>

#include "spes/core/assert.h"
#include "spes/core/memory_resource.h"

namespace spes::scene {

namespace {

std::pmr::memory_resource* defaultEntityResource() {
    static AllocatorResource resource(defaultAllocator());
    return &resource;
}

}  // namespace

EntityRegistry::EntityRegistry(std::pmr::memory_resource* resource)
    : m_generations(resource != nullptr ? resource : defaultEntityResource()),
      m_freeIndices(resource != nullptr ? resource : defaultEntityResource()) {}

Entity EntityRegistry::create() {
    u32 index = 0;
    if (!m_freeIndices.empty()) {
        index = m_freeIndices.back();
        m_freeIndices.pop_back();
    } else {
        index = static_cast<u32>(m_generations.size());
        m_generations.push_back(1u);
    }
    ++m_aliveCount;
    return Entity{index, m_generations[index]};
}

void EntityRegistry::destroy(Entity entity) {
    if (!isAlive(entity)) {
        return;
    }
    // Never wrap the generation to 0 (0 means free/invalid).
    const u32 next = m_generations[entity.index] + 1u;
    m_generations[entity.index] = next == 0u ? 1u : next;
    m_freeIndices.push_back(entity.index);
    --m_aliveCount;
}

bool EntityRegistry::isAlive(Entity entity) const {
    return entity.isValid() && entity.index < m_generations.size() &&
           m_generations[entity.index] == entity.generation && m_generations[entity.index] != 0u;
}

Entity EntityRegistry::fromIndex(u32 index) const {
    if (index >= m_generations.size() || m_generations[index] == 0u) {
        return {};
    }
    return Entity{index, m_generations[index]};
}

std::vector<Entity> EntityRegistry::aliveEntities() const {
    std::vector<Entity> result;
    result.reserve(m_aliveCount);
    for (usize i = 0; i < m_generations.size(); ++i) {
        if (m_generations[i] != 0u) {
            result.push_back(Entity{static_cast<u32>(i), m_generations[i]});
        }
    }
    return result;
}

Result<void> EntityRegistry::restore(u32 index, u32 generation) {
    if (generation == 0u) {
        return makeError(ErrorCode::InvalidData, "entity generation cannot be zero");
    }
    if (m_generations.size() <= index) {
        const usize oldSize = m_generations.size();
        m_generations.resize(static_cast<usize>(index) + 1u, 0u);
        for (usize i = oldSize; i <= index; ++i) {
            m_freeIndices.push_back(static_cast<u32>(i));
        }
    }
    if (m_generations[index] != 0u) {
        return makeError(ErrorCode::InvalidData, "duplicate entity index in scene file");
    }
    auto it = std::find(m_freeIndices.begin(), m_freeIndices.end(), index);
    if (it != m_freeIndices.end()) {
        m_freeIndices.erase(it);
    }
    m_generations[index] = generation;
    ++m_aliveCount;
    return {};
}

void EntityRegistry::clear() {
    m_generations.clear();
    m_freeIndices.clear();
    m_aliveCount = 0;
}

}  // namespace spes::scene
