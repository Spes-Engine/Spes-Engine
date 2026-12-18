#include <doctest.h>

#include <cstdint>
#include <limits>
#include <memory_resource>
#include <ostream>
#include <string_view>
#include <thread>
#include <vector>

#include "spes/core/memory.h"
#include "spes/core/memory_resource.h"

using namespace spes;

namespace {

bool isAligned(const void* pointer, usize alignment) {
    return reinterpret_cast<std::uintptr_t>(pointer) % alignment == 0;
}

struct Counted {
    static inline int alive = 0;
    int payload;
    explicit Counted(int value) : payload(value) { ++alive; }
    ~Counted() { --alive; }
};

struct alignas(64) OverAligned {
    // 16 floats == 64 bytes, so the struct needs no padding (MSVC C4324 with /WX).
    f32 values[16] = {};
};

}  // namespace

TEST_CASE("alignment helpers") {
    static_assert(isPowerOfTwo(1) && isPowerOfTwo(64) && !isPowerOfTwo(0) && !isPowerOfTwo(12));
    static_assert(alignUp(0, 16) == 0);
    static_assert(alignUp(1, 16) == 16);
    static_assert(alignUp(16, 16) == 16);
    static_assert(alignUp(17, 8) == 24);
    CHECK(kDefaultAlignment == 16);
}

TEST_CASE("SystemAllocator honors alignment and memory is usable") {
    SystemAllocator allocator;
    for (const usize alignment : {usize{8}, usize{16}, usize{64}, usize{256}}) {
        void* pointer = allocator.allocate(100, alignment);
        REQUIRE(pointer != nullptr);
        CHECK(isAligned(pointer, alignment));
        static_cast<unsigned char*>(pointer)[99] = 7;  // touch the last byte
        allocator.deallocate(pointer, 100, alignment);
    }
    allocator.deallocate(nullptr, 0, 16);  // freeing nothing is allowed
}

TEST_CASE("TrackingAllocator counts bytes, allocations and the peak") {
    SystemAllocator system;
    TrackingAllocator tracker("test", system);
    CHECK(std::string_view(tracker.name()) == "test");

    void* a = tracker.allocate(100, 16);
    void* b = tracker.allocate(50, 16);
    MemoryStats stats = tracker.stats();
    CHECK(stats.currentBytes == 150);
    CHECK(stats.currentAllocations == 2);
    CHECK(stats.peakBytes == 150);
    CHECK(stats.totalAllocations == 2);

    tracker.deallocate(a, 100, 16);
    stats = tracker.stats();
    CHECK(stats.currentBytes == 50);
    CHECK(stats.currentAllocations == 1);
    CHECK(stats.peakBytes == 150);  // the peak is not lowered by frees
    CHECK(stats.totalAllocations == 2);

    tracker.deallocate(b, 50, 16);
    CHECK(tracker.stats().currentBytes == 0);
    CHECK(tracker.stats().currentAllocations == 0);
}

TEST_CASE("TrackingAllocator is thread-safe") {
    SystemAllocator system;
    TrackingAllocator tracker("threads", system);

    constexpr int threadCount = 4;
    constexpr int iterations = 5000;
    std::vector<std::thread> threads;
    threads.reserve(threadCount);
    for (int t = 0; t < threadCount; ++t) {
        threads.emplace_back([&tracker] {
            for (int i = 0; i < iterations; ++i) {
                void* pointer = tracker.allocate(32, 16);
                tracker.deallocate(pointer, 32, 16);
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }

    const MemoryStats stats = tracker.stats();
    CHECK(stats.currentBytes == 0);
    CHECK(stats.currentAllocations == 0);
    CHECK(stats.totalAllocations == static_cast<u64>(threadCount) * iterations);
    CHECK(stats.peakBytes >= 32);
}

TEST_CASE("the default allocator is tracked") {
    Allocator& allocator = defaultAllocator();
    const MemoryStats before = defaultAllocatorStats();

    void* pointer = allocator.allocate(1000, 16);
    REQUIRE(pointer != nullptr);
    const MemoryStats during = defaultAllocatorStats();
    CHECK(during.currentBytes == before.currentBytes + 1000);
    CHECK(during.currentAllocations == before.currentAllocations + 1);
    CHECK(during.totalAllocations == before.totalAllocations + 1);

    allocator.deallocate(pointer, 1000, 16);
    CHECK(defaultAllocatorStats().currentBytes == before.currentBytes);
}

TEST_CASE("LinearAllocator hands out aligned, non-overlapping blocks") {
    SystemAllocator system;
    LinearAllocator arena(system, 1024);
    CHECK(arena.capacity() == 1024);
    CHECK(arena.used() == 0);

    auto* a = static_cast<unsigned char*>(arena.allocate(1, 1));
    auto* b = static_cast<unsigned char*>(arena.allocate(8, 8));
    auto* c = static_cast<unsigned char*>(arena.allocate(10, 64));
    REQUIRE((a != nullptr && b != nullptr && c != nullptr));
    CHECK(isAligned(b, 8));
    CHECK(isAligned(c, 64));
    CHECK(b >= a + 1);
    CHECK(c >= b + 8);
    CHECK(arena.used() <= arena.capacity());
}

TEST_CASE("LinearAllocator reports exhaustion with nullptr and never overflows") {
    SystemAllocator system;
    LinearAllocator arena(system, 64);

    CHECK(arena.allocate(64, 1) != nullptr);
    CHECK(arena.used() == 64);
    CHECK(arena.allocate(1, 1) == nullptr);

    arena.reset();
    CHECK(arena.used() == 0);
    CHECK(arena.allocate(std::numeric_limits<usize>::max(), 1) == nullptr);
    CHECK(arena.allocate(std::numeric_limits<usize>::max() - 8, 16) == nullptr);
    CHECK(arena.allocate(65, 1) == nullptr);
    CHECK(arena.allocate(64, 1) != nullptr);  // still fully usable after the failed requests
}

TEST_CASE("LinearAllocator markers roll back to an earlier point") {
    SystemAllocator system;
    LinearAllocator arena(system, 256);

    void* keep = arena.allocate(32, 8);
    REQUIRE(keep != nullptr);
    const LinearAllocator::Marker marker = arena.marker();

    void* first = arena.allocate(64, 8);
    CHECK(arena.used() > marker);
    arena.resetTo(marker);
    CHECK(arena.used() == marker);

    void* second = arena.allocate(64, 8);
    CHECK(second == first);  // the same space is reused
}

TEST_CASE("LinearAllocator returns its block to the parent on destruction") {
    SystemAllocator system;
    TrackingAllocator tracker("parent", system);
    {
        LinearAllocator arena(tracker, 4096);
        CHECK(tracker.stats().currentBytes == 4096);
        arena.deallocate(arena.allocate(16, 8), 16, 8);  // a no-op, but allowed
        CHECK(tracker.stats().currentBytes == 4096);
    }
    CHECK(tracker.stats().currentBytes == 0);
    CHECK(tracker.stats().currentAllocations == 0);
}

TEST_CASE("create and destroy construct and tear down objects") {
    SystemAllocator system;
    TrackingAllocator tracker("objects", system);
    Counted::alive = 0;

    Counted* object = create<Counted>(tracker, 42);
    REQUIRE(object != nullptr);
    CHECK(object->payload == 42);
    CHECK(Counted::alive == 1);
    CHECK(tracker.stats().currentAllocations == 1);

    destroy(tracker, object);
    CHECK(Counted::alive == 0);
    CHECK(tracker.stats().currentAllocations == 0);

    destroy(tracker, static_cast<Counted*>(nullptr));  // destroying nullptr is allowed

    OverAligned* aligned = create<OverAligned>(tracker);
    REQUIRE(aligned != nullptr);
    CHECK(isAligned(aligned, 64));
    destroy(tracker, aligned);
}

TEST_CASE("standard pmr containers allocate through an engine allocator") {
    SystemAllocator system;
    TrackingAllocator tracker("pmr", system);
    AllocatorResource resource(tracker);

    {
        std::pmr::vector<int> values(&resource);
        for (int i = 0; i < 1000; ++i) {
            values.push_back(i);
        }
        CHECK(values.size() == 1000);
        CHECK(values[999] == 999);
        CHECK(tracker.stats().currentBytes >= 1000 * sizeof(int));
        CHECK(tracker.stats().currentAllocations >= 1);
    }

    CHECK(tracker.stats().currentBytes == 0);
    CHECK(tracker.stats().currentAllocations == 0);
    CHECK(tracker.stats().totalAllocations >= 1);
}

TEST_CASE("a pmr container can live in a linear allocator") {
    SystemAllocator system;
    LinearAllocator arena(system, usize{65536});
    AllocatorResource resource(arena);

    std::pmr::vector<int> values(&resource);
    for (int i = 0; i < 100; ++i) {
        values.push_back(i);
    }
    CHECK(values.size() == 100);
    CHECK(arena.used() > 0);
}
