#include "spes/core/memory.h"

#include <cstdlib>
#include <new>

#include "spes/core/log.h"
#include "spes/core/memory_resource.h"

namespace spes {

// ---- SystemAllocator -------------------------------------------------------------------------------

void* SystemAllocator::allocate(usize size, usize alignment) {
    SPES_ASSERT(isPowerOfTwo(alignment), "alignment must be a power of two");
    if (size == 0) {
        size = 1;
    }
    return ::operator new(size, std::align_val_t{alignment}, std::nothrow);
}

void SystemAllocator::deallocate(void* pointer, usize /*size*/, usize alignment) {
    if (pointer != nullptr) {
        ::operator delete(pointer, std::align_val_t{alignment});
    }
}

// ---- TrackingAllocator -----------------------------------------------------------------------------

void* TrackingAllocator::allocate(usize size, usize alignment) {
    void* pointer = m_parent.allocate(size, alignment);
    if (pointer == nullptr) {
        return nullptr;
    }

    const usize tracked = size == 0 ? 1 : size;
    const usize current = m_currentBytes.fetch_add(tracked) + tracked;
    usize peak = m_peakBytes.load();
    while (current > peak && !m_peakBytes.compare_exchange_weak(peak, current)) {
        // `peak` is reloaded by compare_exchange_weak on failure; retry until we are not behind.
    }
    m_currentAllocations.fetch_add(1);
    m_totalAllocations.fetch_add(1);
    return pointer;
}

void TrackingAllocator::deallocate(void* pointer, usize size, usize alignment) {
    if (pointer == nullptr) {
        return;
    }
    m_parent.deallocate(pointer, size, alignment);
    m_currentBytes.fetch_sub(size == 0 ? 1 : size);
    m_currentAllocations.fetch_sub(1);
}

MemoryStats TrackingAllocator::stats() const {
    MemoryStats result;
    result.currentBytes = m_currentBytes.load();
    result.peakBytes = m_peakBytes.load();
    result.currentAllocations = m_currentAllocations.load();
    result.totalAllocations = m_totalAllocations.load();
    return result;
}

// ---- Default allocator -----------------------------------------------------------------------------

namespace {

TrackingAllocator& defaultTrackingAllocator() {
    static SystemAllocator system;
    static TrackingAllocator tracked("default", system);
    return tracked;
}

}  // namespace

Allocator& defaultAllocator() {
    return defaultTrackingAllocator();
}

MemoryStats defaultAllocatorStats() {
    return defaultTrackingAllocator().stats();
}

// ---- LinearAllocator -------------------------------------------------------------------------------

LinearAllocator::LinearAllocator(Allocator& parent, usize capacity) : m_parent(parent), m_capacity(capacity) {
    m_buffer = static_cast<u8*>(m_parent.allocate(capacity, kDefaultAlignment));
    if (m_buffer == nullptr) {
        m_capacity = 0;
    }
}

LinearAllocator::~LinearAllocator() {
    if (m_buffer != nullptr) {
        m_parent.deallocate(m_buffer, m_capacity, kDefaultAlignment);
    }
}

void* LinearAllocator::allocate(usize size, usize alignment) {
    SPES_ASSERT(isPowerOfTwo(alignment), "alignment must be a power of two");
    if (size == 0) {
        size = 1;
    }
    if (m_buffer == nullptr) {
        return nullptr;
    }

    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(m_buffer);
    const std::uintptr_t alignedAddress =
        (base + m_offset + alignment - 1) & ~(static_cast<std::uintptr_t>(alignment) - 1);
    const usize alignedOffset = static_cast<usize>(alignedAddress - base);

    // Written to avoid overflow: compare against the space left after alignment.
    if (alignedOffset > m_capacity || size > m_capacity - alignedOffset) {
        return nullptr;
    }

    m_offset = alignedOffset + size;
    return m_buffer + alignedOffset;
}

void LinearAllocator::deallocate(void* /*pointer*/, usize /*size*/, usize /*alignment*/) {
    // Intentionally empty: memory is reclaimed in bulk by reset() / resetTo().
}

void LinearAllocator::resetTo(Marker marker) {
    SPES_ASSERT(marker <= m_offset, "marker is beyond the current allocation offset");
    m_offset = marker;
}

// ---- AllocatorResource -----------------------------------------------------------------------------

void* AllocatorResource::do_allocate(usize bytes, usize alignment) {
    void* pointer = m_allocator.allocate(bytes, alignment);
    if (pointer == nullptr) {
        SPES_LOG_ERROR("memory", "out of memory allocating %zu bytes through AllocatorResource", bytes);
        std::abort();
    }
    return pointer;
}

void AllocatorResource::do_deallocate(void* pointer, usize bytes, usize alignment) {
    m_allocator.deallocate(pointer, bytes, alignment);
}

}  // namespace spes
