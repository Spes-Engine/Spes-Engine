#include <doctest.h>

#include <memory>
#include <utility>

#include "spes/core/memory.h"
#include "spes/render/arena_function.h"

using namespace spes;
using namespace spes::render;

namespace {

// Counts how many instances are alive, to check that stored callables are destroyed exactly once.
struct Tracker {
    static inline int alive = 0;
    Tracker() { ++alive; }
    Tracker(const Tracker&) { ++alive; }
    Tracker(Tracker&&) noexcept { ++alive; }
    ~Tracker() { --alive; }
};

}  // namespace

TEST_CASE("a default ArenaFunction is empty; a constructed one can be called") {
    SystemAllocator system;
    LinearAllocator arena(system, 4096);

    ArenaFunction<int(int)> empty;
    CHECK(empty.empty());

    int offset = 10;
    ArenaFunction<int(int)> add(arena, [&offset](int value) { return value + offset; });
    CHECK_FALSE(add.empty());
    CHECK(add(5) == 15);
    offset = 20;  // captured by reference
    CHECK(add(5) == 25);
}

TEST_CASE("the callable is stored in the arena, not on the heap") {
    SystemAllocator system;
    TrackingAllocator tracker("heap", system);
    LinearAllocator arena(tracker, 4096);
    const usize heapBefore = tracker.stats().currentAllocations;

    const double payload[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    ArenaFunction<double()> sum(arena, [payload] {
        double total = 0;
        for (const double value : payload) {
            total += value;
        }
        return total;
    });
    CHECK(arena.used() >= sizeof(payload));
    CHECK(tracker.stats().currentAllocations == heapBefore);  // nothing new from the heap
    CHECK(sum() == 36.0);
}

TEST_CASE("captured objects are destroyed exactly once, including through moves") {
    SystemAllocator system;
    LinearAllocator arena(system, 4096);
    Tracker::alive = 0;

    {
        ArenaFunction<void()> first(arena, [tracker = Tracker()] { (void)tracker; });
        CHECK(Tracker::alive == 1);

        ArenaFunction<void()> second(std::move(first));
        CHECK(first.empty());  // NOLINT: the moved-from state is specified
        CHECK_FALSE(second.empty());
        CHECK(Tracker::alive == 1);  // moving the wrapper does not copy the callable

        ArenaFunction<void()> third(arena, [tracker = Tracker()] { (void)tracker; });
        CHECK(Tracker::alive == 2);
        third = std::move(second);  // the callable previously held by `third` is destroyed
        CHECK(Tracker::alive == 1);
        CHECK(second.empty());  // NOLINT

        third.reset();
        CHECK(third.empty());
        CHECK(Tracker::alive == 0);
    }
    CHECK(Tracker::alive == 0);
}

TEST_CASE("move-only captures and reference arguments work") {
    SystemAllocator system;
    LinearAllocator arena(system, 4096);

    auto owned = std::make_unique<int>(7);
    ArenaFunction<void(int&)> accumulate(arena, [owned = std::move(owned)](int& total) { total += *owned; });
    int total = 1;
    accumulate(total);
    accumulate(total);
    CHECK(total == 15);
}
