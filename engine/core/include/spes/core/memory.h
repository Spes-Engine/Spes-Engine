#pragma once

#include <atomic>
#include <cstdint>
#include <new>
#include <utility>

#include "spes/core/assert.h"
#include "spes/core/types.h"

namespace spes {

// ---- Alignment helpers -----------------------------------------------------------------------------

constexpr bool isPowerOfTwo(usize value) {
    return value != 0 && (value & (value - 1)) == 0;
}

// Rounds value up to the next multiple of alignment (which must be a power of two).
constexpr usize alignUp(usize value, usize alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

// Alignment guaranteed for ordinary allocations (matches what malloc provides on common platforms).
inline constexpr usize kDefaultAlignment = 16;

// ---- Allocator interface ---------------------------------------------------------------------------

// All engine allocations go through an Allocator so memory can be tracked and budgeted.
//
// Contract:
//  - allocate() returns nullptr when memory is exhausted (the engine does not use exceptions).
//  - `alignment` must be a power of two. A `size` of 0 is treated as a request for 1 byte.
//  - deallocate() must receive the same size and alignment that were passed to allocate().
//  - Unless an implementation says otherwise, allocators are NOT thread-safe.
class Allocator {
public:
    Allocator() = default;
    Allocator(const Allocator&) = delete;
    Allocator& operator=(const Allocator&) = delete;
    virtual ~Allocator() = default;

    virtual void* allocate(usize size, usize alignment) = 0;
    virtual void deallocate(void* pointer, usize size, usize alignment) = 0;
};

// Allocates from the operating system heap. Thread-safe.
class SystemAllocator final : public Allocator {
public:
    void* allocate(usize size, usize alignment) override;
    void deallocate(void* pointer, usize size, usize alignment) override;
};

// ---- Tracking --------------------------------------------------------------------------------------

struct MemoryStats {
    usize currentBytes = 0;        // bytes currently allocated
    usize peakBytes = 0;           // highest value currentBytes has reached
    usize currentAllocations = 0;  // live allocations
    u64 totalAllocations = 0;      // allocations ever made
};

// Wraps another allocator and counts what passes through it. Thread-safe if the parent is.
class TrackingAllocator final : public Allocator {
public:
    TrackingAllocator(const char* name, Allocator& parent) : m_name(name), m_parent(parent) {}

    void* allocate(usize size, usize alignment) override;
    void deallocate(void* pointer, usize size, usize alignment) override;

    const char* name() const { return m_name; }
    MemoryStats stats() const;

private:
    const char* m_name;
    Allocator& m_parent;
    std::atomic<usize> m_currentBytes{0};
    std::atomic<usize> m_peakBytes{0};
    std::atomic<usize> m_currentAllocations{0};
    std::atomic<u64> m_totalAllocations{0};
};

// The engine-wide default allocator: the system heap, with tracking. Thread-safe.
Allocator& defaultAllocator();
// Statistics for the default allocator.
MemoryStats defaultAllocatorStats();

// ---- Linear (arena) allocator ----------------------------------------------------------------------

// Hands out memory by bumping a pointer through one block obtained from a parent allocator.
// Individual deallocation does nothing; memory is reclaimed with reset() or resetTo(). Ideal for
// per-frame or per-task scratch data. Not thread-safe. Objects allocated from it must be
// trivially destructible, or destroyed by the caller before the reset.
class LinearAllocator final : public Allocator {
public:
    using Marker = usize;

    LinearAllocator(Allocator& parent, usize capacity);
    ~LinearAllocator() override;

    // Returns nullptr when the remaining space is insufficient.
    void* allocate(usize size, usize alignment) override;
    void deallocate(void* pointer, usize size, usize alignment) override;

    void reset() { m_offset = 0; }
    Marker marker() const { return m_offset; }
    void resetTo(Marker marker);

    usize used() const { return m_offset; }
    usize capacity() const { return m_capacity; }

private:
    Allocator& m_parent;
    u8* m_buffer = nullptr;
    usize m_capacity = 0;
    usize m_offset = 0;
};

// ---- Object helpers --------------------------------------------------------------------------------

// Allocates and constructs a T. Returns nullptr when out of memory.
template <typename T, typename... Args> T* create(Allocator& allocator, Args&&... args) {
    void* memory = allocator.allocate(sizeof(T), alignof(T));
    if (memory == nullptr) {
        return nullptr;
    }
    return ::new (memory) T(std::forward<Args>(args)...);
}

// Destroys and frees an object made with create<T>. Must be called with the object's exact type
// (not a base class pointer), because the size is part of the deallocation contract.
template <typename T> void destroy(Allocator& allocator, T* object) {
    if (object == nullptr) {
        return;
    }
    object->~T();
    allocator.deallocate(object, sizeof(T), alignof(T));
}

}  // namespace spes
