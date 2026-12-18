#include <doctest.h>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "spes/core/job_system.h"

using namespace spes;

namespace {

// Spins until the condition holds. The conditions used here are guaranteed to become true
// (a submitted task runs, a count reaches zero), so this is not a timing assumption.
template <typename Predicate> void waitUntil(Predicate&& predicate) {
    while (!predicate()) {
        std::this_thread::yield();
    }
}

// A one-shot latch: tasks block in wait() until release() is called.
struct Latch {
    void wait() {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_condition.wait(lock, [this] { return m_released; });
    }
    void release() {
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_released = true;
        }
        m_condition.notify_all();
    }

    std::mutex m_mutex;
    std::condition_variable m_condition;
    bool m_released = false;
};

// A mutex-protected slot for handing a JobHandle from a task back to the test thread.
struct HandleBox {
    void set(JobHandle handle) {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_handle = std::move(handle);
    }
    JobHandle get() {
        const std::lock_guard<std::mutex> lock(m_mutex);
        return m_handle;
    }

    std::mutex m_mutex;
    JobHandle m_handle;
};

}  // namespace

TEST_CASE("JobSystem with an explicit worker count reports it") {
    JobSystemConfig config;
    config.workerThreadCount = 2;
    JobSystem pool(config);
    CHECK(pool.workerThreadCount() == 2);
}

TEST_CASE("JobSystem with an automatic worker count has at least one worker") {
    JobSystem pool;
    CHECK(pool.workerThreadCount() >= 1);
}

TEST_CASE("an invalid handle is complete and waiting on it is a no-op") {
    JobHandle handle;
    CHECK_FALSE(handle.isValid());
    CHECK_FALSE(static_cast<bool>(handle));
    CHECK(handle.isComplete());
    handle.wait();
}

TEST_CASE("submitting an empty task returns an invalid handle") {
    JobSystem pool;
    JobHandle handle = pool.submit(std::function<void()>{});
    CHECK_FALSE(handle.isValid());
    CHECK(handle.isComplete());
}

TEST_CASE("a submitted task runs exactly once and completes its handle") {
    JobSystem pool;
    std::atomic<int> runs{0};
    JobHandle handle = pool.submit([&runs] { runs.fetch_add(1); });
    REQUIRE(handle.isValid());
    handle.wait();
    CHECK(handle.isComplete());
    CHECK(runs.load() == 1);

    // A copy of the handle refers to the same job.
    JobHandle copy = handle;
    CHECK(copy.isComplete());
    copy.wait();
    copy = JobHandle{};
    CHECK_FALSE(copy.isValid());
    CHECK(handle.isComplete());
    CHECK(runs.load() == 1);
}

TEST_CASE("a task submitted from the main thread runs on a worker thread") {
    JobSystem pool;
    Latch latch;
    std::atomic<bool> started{false};
    std::thread::id taskThread;
    JobHandle handle = pool.submit([&] {
        taskThread = std::this_thread::get_id();
        started.store(true);
        latch.wait();
    });
    waitUntil([&] { return started.load(); });
    CHECK(taskThread != std::this_thread::get_id());
    latch.release();
    handle.wait();
    CHECK(handle.isComplete());
}

TEST_CASE("many submitted tasks all run") {
    JobSystemConfig config;
    config.workerThreadCount = 4;
    JobSystem pool(config);

    std::atomic<int> counter{0};
    std::vector<JobHandle> handles;
    handles.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        handles.push_back(pool.submit([&counter] { counter.fetch_add(1); }));
    }
    for (const JobHandle& handle : handles) {
        handle.wait();
    }
    CHECK(counter.load() == 1000);
    waitUntil([&] { return pool.pendingTaskCount() == 0; });
}

TEST_CASE("a worker can submit a child task and wait for it (helping wait, one worker)") {
    // With a single worker, the parent occupies the only worker thread. If wait() simply
    // blocked, this test would deadlock; helping execution must run the child instead.
    JobSystemConfig config;
    config.workerThreadCount = 1;
    JobSystem pool(config);

    std::atomic<int> stage{0};
    JobHandle parent = pool.submit([&pool, &stage] {
        JobHandle child = pool.submit([&stage] { stage.store(2); });
        stage.store(1);
        child.wait();
        stage.store(3);
    });
    parent.wait();
    CHECK(stage.load() == 3);
}

TEST_CASE("tasks submitted by tasks run after the parent finishes") {
    JobSystemConfig config;
    config.workerThreadCount = 2;
    JobSystem pool(config);

    std::atomic<int> counter{0};
    auto childBox = std::make_shared<HandleBox>();
    JobHandle parent = pool.submit([&pool, &counter, childBox] {
        childBox->set(pool.submit([&counter] { counter.fetch_add(1); }));
        counter.fetch_add(10);
    });
    parent.wait();
    waitUntil([&] { return childBox->get().isValid(); });
    childBox->get().wait();
    CHECK(counter.load() == 11);
}

TEST_CASE("parallelFor visits every index exactly once") {
    JobSystemConfig config;
    config.workerThreadCount = 4;
    JobSystem pool(config);

    constexpr usize count = 1000;
    std::vector<std::atomic<int>> visits(count);
    for (std::atomic<int>& visit : visits) {
        visit.store(0);
    }

    JobHandle handle = pool.parallelFor(count, 7, [&visits](usize begin, usize end) {
        for (usize i = begin; i < end; ++i) {
            visits[i].fetch_add(1);
        }
    });
    REQUIRE(handle.isValid());
    handle.wait();

    int wrong = 0;
    for (const std::atomic<int>& visit : visits) {
        if (visit.load() != 1) {
            ++wrong;
        }
    }
    CHECK(wrong == 0);
}

TEST_CASE("parallelFor handles counts smaller than the grain and a zero grain") {
    JobSystem pool;
    std::atomic<int> counter{0};

    JobHandle small = pool.parallelFor(
        5, 100, [&counter](usize begin, usize end) { counter.fetch_add(static_cast<int>(end - begin)); });
    small.wait();
    CHECK(counter.load() == 5);

    JobHandle zeroGrain = pool.parallelFor(
        5, 0, [&counter](usize begin, usize end) { counter.fetch_add(static_cast<int>(end - begin)); });
    zeroGrain.wait();
    CHECK(counter.load() == 10);
}

TEST_CASE("parallelFor over an empty range returns an invalid handle and never calls the function") {
    JobSystem pool;
    std::atomic<int> calls{0};
    JobHandle handle = pool.parallelFor(0, 4, [&calls](usize, usize) { calls.fetch_add(1); });
    CHECK_FALSE(handle.isValid());
    CHECK(handle.isComplete());
    handle.wait();
    CHECK(calls.load() == 0);
}

TEST_CASE("the destructor drains queued work before returning") {
    std::atomic<int> counter{0};
    {
        JobSystemConfig config;
        config.workerThreadCount = 2;
        JobSystem pool(config);
        for (int i = 0; i < 200; ++i) {
            // Handles are discarded on purpose: the work must still run before destruction ends.
            pool.submit([&counter] { counter.fetch_add(1); });
        }
    }
    CHECK(counter.load() == 200);
}

TEST_CASE("nested parallelFor inside a task completes") {
    JobSystemConfig config;
    config.workerThreadCount = 3;
    JobSystem pool(config);

    std::atomic<int> counter{0};
    JobHandle outer = pool.submit([&pool, &counter] {
        JobHandle inner = pool.parallelFor(
            400, 3, [&counter](usize begin, usize end) { counter.fetch_add(static_cast<int>(end - begin)); });
        inner.wait();
    });
    outer.wait();
    CHECK(counter.load() == 400);
}
