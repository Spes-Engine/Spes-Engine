#pragma once

#include <memory_resource>
#include <optional>
#include <utility>
#include <vector>

#include "spes/core/types.h"

namespace spes::rhi {

// Generational handle storage shared by RHI backends. Handles stay small and never dangle: a
// destroyed slot bumps its generation, so old handles are rejected by get(). Free slots are
// recycled, but only with a fresh generation.
//
// Entries live in std::pmr containers backed by the backend's AllocatorResource. forEach() must
// not be used to remove entries from the pool, because it walks the live slot array directly.
template <typename T, typename HandleT> class HandlePool {
public:
    HandlePool() : HandlePool(std::pmr::get_default_resource()) {}

    explicit HandlePool(std::pmr::memory_resource* resource) : m_slots(resource), m_free(resource) {}

    template <typename... Args> HandleT add(Args&&... args) {
        u32 index = 0;
        if (!m_free.empty()) {
            index = m_free.back();
            m_free.pop_back();
        } else {
            index = static_cast<u32>(m_slots.size());
            m_slots.emplace_back();
        }

        Slot& slot = m_slots[index];
        if (slot.generation == 0) {
            slot.generation = 1;
        } else {
            ++slot.generation;
            if (slot.generation == 0) {
                slot.generation = 1;
            }
        }
        slot.value.emplace(std::forward<Args>(args)...);
        ++m_liveCount;
        return HandleT{index, slot.generation};
    }

    // Returns nullptr for an invalid, stale, or out-of-range handle.
    T* get(HandleT handle) {
        Slot* slot = find(handle);
        return slot != nullptr && slot->value.has_value() ? &*slot->value : nullptr;
    }

    const T* get(HandleT handle) const {
        const Slot* slot = find(handle);
        return slot != nullptr && slot->value.has_value() ? &*slot->value : nullptr;
    }

    // Removes the value. Returns false (and does nothing) for an invalid or stale handle.
    bool remove(HandleT handle) {
        Slot* slot = find(handle);
        if (slot == nullptr) {
            return false;
        }
        slot->value.reset();
        ++slot->generation;
        if (slot->generation == 0) {
            slot->generation = 1;
        }
        m_free.push_back(static_cast<u32>(slot - m_slots.data()));
        --m_liveCount;
        return true;
    }

    usize size() const { return m_liveCount; }

    template <typename Function> void forEach(Function&& function) {
        for (usize index = 0; index < m_slots.size(); ++index) {
            Slot& slot = m_slots[index];
            if (!slot.value.has_value()) {
                continue;
            }
            function(HandleT{static_cast<u32>(index), slot.generation}, *slot.value);
        }
    }

private:
    struct Slot {
        std::optional<T> value;
        u32 generation = 0;
    };

    Slot* find(HandleT handle) {
        if (handle.generation == 0 || handle.index >= m_slots.size()) {
            return nullptr;
        }
        Slot& slot = m_slots[handle.index];
        if (!slot.value.has_value() || slot.generation != handle.generation) {
            return nullptr;
        }
        return &slot;
    }

    const Slot* find(HandleT handle) const {
        if (handle.generation == 0 || handle.index >= m_slots.size()) {
            return nullptr;
        }
        const Slot& slot = m_slots[handle.index];
        if (!slot.value.has_value() || slot.generation != handle.generation) {
            return nullptr;
        }
        return &slot;
    }

    std::pmr::vector<Slot> m_slots;
    std::pmr::vector<u32> m_free;
    usize m_liveCount = 0;
};

}  // namespace spes::rhi
