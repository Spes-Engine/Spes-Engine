#pragma once

#include <memory_resource>

#include "spes/core/memory.h"

namespace spes {

// Adapts an engine Allocator to std::pmr, so standard containers can allocate through it:
//
//     spes::AllocatorResource resource(spes::defaultAllocator());
//     std::pmr::vector<int> values(&resource);
//
// If the underlying allocator runs out of memory the process aborts, because the C++ standard
// requires pmr resources to throw and the engine does not use exceptions. The resource must outlive
// every container that uses it.
class AllocatorResource final : public std::pmr::memory_resource {
public:
    explicit AllocatorResource(Allocator& allocator) : m_allocator(allocator) {}

private:
    void* do_allocate(usize bytes, usize alignment) override;
    void do_deallocate(void* pointer, usize bytes, usize alignment) override;
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
        return this == &other;
    }

    Allocator& m_allocator;
};

}  // namespace spes
