#include <doctest.h>

#include <memory>
#include <string>
#include <vector>

#include "spes/rhi/handle_pool.h"
#include "spes/rhi/types.h"

using namespace spes;
using namespace spes::rhi;

using StringPool = HandlePool<std::string, BufferHandle>;

TEST_CASE("added values can be looked up through their handle") {
    StringPool pool;
    const BufferHandle a = pool.add("alpha");
    const BufferHandle b = pool.add("beta");

    CHECK(a.isValid());
    CHECK(a != b);
    REQUIRE(pool.get(a) != nullptr);
    CHECK(*pool.get(a) == "alpha");
    CHECK(*pool.get(b) == "beta");
    CHECK(pool.size() == 2);
}

TEST_CASE("invalid and out-of-range handles resolve to nothing") {
    StringPool pool;
    pool.add("x");
    CHECK(pool.get(BufferHandle{}) == nullptr);
    CHECK(pool.get(BufferHandle{99, 1}) == nullptr);
    CHECK_FALSE(pool.remove(BufferHandle{}));
    CHECK_FALSE(pool.remove(BufferHandle{99, 1}));
}

TEST_CASE("removed handles become stale and reused slots get a new generation") {
    StringPool pool;
    const BufferHandle first = pool.add("first");
    CHECK(pool.remove(first));
    CHECK(pool.size() == 0);
    CHECK(pool.get(first) == nullptr);
    CHECK_FALSE(pool.remove(first));  // removing twice is reported, not fatal

    const BufferHandle second = pool.add("second");
    CHECK(second.index == first.index);            // the slot was reused...
    CHECK(second.generation != first.generation);  // ...with a different generation
    CHECK(pool.get(first) == nullptr);             // the old handle stays dead
    REQUIRE(pool.get(second) != nullptr);
    CHECK(*pool.get(second) == "second");
}

TEST_CASE("forEach visits only live entries") {
    StringPool pool;
    const BufferHandle a = pool.add("a");
    pool.add("b");
    pool.add("c");
    pool.remove(a);

    std::vector<std::string> seen;
    pool.forEach([&seen](BufferHandle handle, const std::string& value) {
        CHECK(handle.isValid());
        seen.push_back(value);
    });
    CHECK(seen == std::vector<std::string>{"b", "c"});
}

TEST_CASE("move-only values are supported") {
    HandlePool<std::unique_ptr<int>, TextureHandle> pool;
    const TextureHandle handle = pool.add(std::make_unique<int>(5));
    REQUIRE(pool.get(handle) != nullptr);
    CHECK(**pool.get(handle) == 5);
}
