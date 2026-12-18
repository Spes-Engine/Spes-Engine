#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "spes/core/types.h"

namespace spes {

class JobSystem;

struct JobSystemConfig {
    // Number of worker threads. 0 selects an automatic count: one worker per hardware thread.
    u32 workerThreadCount = 0;
};

namespace detail {

// Shared completion state behind every JobHandle. A state completes exactly once;
// complete() is safe to call from any thread.
struct JobStateBase {
    virtual ~JobStateBase() = default;

    bool isComplete() const { return m_done.load(); }

    // Marks the job complete and wakes any waiters. Only the first call has an effect.
    void complete() {
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            if (m_done.exchange(true)) {
                return;
            }
        }
        m_condition.notify_all();
    }

    // Blocks until the job completes. Used as a fallback when no JobSystem can help execute work.
    void waitForCompletion() {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_condition.wait(lock, [this] { return m_done.load(); });
    }

    std::atomic<bool> m_done{false};
    JobSystem* m_owner = nullptr;

    mutable std::mutex m_mutex;
    std::condition_variable m_condition;
};

// The state of one submitted task. Runs the task function exactly once (when a worker or a
// helping waiter dequeues it).
struct QueuedJobState final : JobStateBase {
    std::function<void()> m_function;

    void runTask() {
        if (m_function) {
            m_function();
        }
    }
};

// The state behind a parallelFor handle. It completes when the last chunk finishes.
struct CompletionState final : JobStateBase {
    std::atomic<usize> m_remainingChunks{0};
};

}  // namespace detail

// A handle to a submitted job (or job batch). Handles are copyable and cheap to copy: every copy
// refers to the same job. Destroying a handle does not cancel or wait for the job.
//
// Default-constructed (invalid) handles report isComplete() == true and wait() is a no-op. submit()
// returns an invalid handle for an empty task, and parallelFor() returns one for an empty range.
class JobHandle {
public:
    JobHandle() = default;

    bool isValid() const { return m_state != nullptr; }
    explicit operator bool() const { return isValid(); }

    // True when the job has finished (always true for invalid handles).
    bool isComplete() const { return m_state == nullptr || m_state->isComplete(); }

    // Blocks until the job finishes. While waiting, the calling thread helps execute queued jobs
    // (work-stealing), so a thread that waits on a worker thread cannot deadlock the pool.
    void wait() const;

private:
    friend class JobSystem;

    explicit JobHandle(std::shared_ptr<detail::JobStateBase> state) : m_state(std::move(state)) {}

    std::shared_ptr<detail::JobStateBase> m_state;
};

// A work-stealing thread pool.
//
// Work distribution:
//  - Every worker owns a deque. The owner pushes and pops from the back (LIFO, cache-friendly
//    for nested jobs); idle workers steal from the front of other workers' deques (FIFO, oldest
//    work first).
//  - Jobs submitted from non-worker threads go to a shared global deque.
//  - Waiting threads help execute queued work instead of blocking (see JobHandle::wait()).
//
// Contract:
//  - Tasks must not throw (the engine does not use exceptions). A throwing task terminates the
//    process. Tasks may submit new jobs and wait on handles.
//  - submit() must not be called concurrently with the destructor from a non-worker thread.
//    Worker threads may keep submitting while the pool drains during destruction.
//  - The destructor drains all queued and running work (including jobs submitted by running
//    tasks), then joins the workers. Destroying the pool from one of its own workers is a
//    programming error.
//  - There is no cancellation in v1: a submitted job always runs to completion exactly once.
//
// Memory note: submission allocates (the type-erased task and its shared state). That is fine
// for the foundation milestone; a scratch-allocator path for hot submission belongs to a later
// milestone, once a profiler shows it matters.
class JobSystem {
public:
    explicit JobSystem(const JobSystemConfig& config = {});
    ~JobSystem();

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    // Queues a task for execution. Returns an invalid handle for an empty task, or when the pool
    // is shutting down and the caller is not one of its workers.
    JobHandle submit(std::function<void()> task);

    // Runs function(begin, end) over [0, count) in chunks of at most grainSize elements and
    // returns a handle that completes when the last chunk finishes. The chunks may run in any
    // order and concurrently, so function must be safe to call from several threads at once.
    // An empty range (count == 0) returns an invalid handle and never calls function.
    // grainSize == 0 is treated as 1.
    template <typename Function> JobHandle parallelFor(usize count, usize grainSize, Function&& function) {
        if (count == 0) {
            return JobHandle{};
        }
        const usize grain = grainSize == 0 ? 1 : grainSize;
        const usize chunkCount = count / grain + (count % grain != 0 ? 1 : 0);

        auto parent = std::make_shared<detail::CompletionState>();
        parent->m_owner = this;
        parent->m_remainingChunks.store(chunkCount);

        auto sharedFunction = std::make_shared<std::decay_t<Function>>(std::forward<Function>(function));
        for (usize chunk = 0; chunk < chunkCount; ++chunk) {
            const usize begin = chunk * grain;
            const usize end = grain > count - begin ? count : begin + grain;
            submit([sharedFunction, begin, end, parent] {
                (*sharedFunction)(begin, end);
                if (parent->m_remainingChunks.fetch_sub(1) == 1) {
                    parent->complete();
                }
            });
        }
        return JobHandle(std::move(parent));
    }

    usize workerThreadCount() const { return m_workers.size(); }

    // Jobs submitted but not yet finished (queued plus running). This is a snapshot for logging
    // and tests; it can change immediately after the call returns.
    usize pendingTaskCount() const { return m_pendingTaskCount.load(); }

private:
    friend class JobHandle;

    struct Worker {
        std::thread m_thread;
        std::deque<std::shared_ptr<detail::QueuedJobState>> m_queue;
        std::mutex m_queueMutex;
    };

    void workerLoop(usize workerIndex);
    void enqueue(const std::shared_ptr<detail::QueuedJobState>& job);
    bool tryExecuteOneTask();
    bool popTaskBack(Worker& worker, std::shared_ptr<detail::QueuedJobState>& outJob);
    bool popTaskFront(Worker& worker, std::shared_ptr<detail::QueuedJobState>& outJob);
    void onTaskFinished();
    void notifySleepers();
    void waitForState(const detail::JobStateBase& state);

    std::vector<std::unique_ptr<Worker>> m_workers;
    std::deque<std::shared_ptr<detail::QueuedJobState>> m_globalQueue;
    std::mutex m_globalQueueMutex;

    // Signalled whenever work is submitted or finished, and on shutdown. Wait predicates read
    // atomics, and every notifier locks m_sleepMutex before notify_all() (see notifySleepers):
    // a worker evaluates its predicate under this mutex and only then sleeps, so locking it
    // after changing the predicate state guarantees no wakeup can land in between and be lost.
    mutable std::mutex m_sleepMutex;
    std::condition_variable m_sleepCondition;

    // Submitted but not yet finished (queued plus running); backs pendingTaskCount().
    std::atomic<usize> m_pendingTaskCount{0};
    // Queued but not yet picked up by anyone. Workers sleep while this is zero, even if other
    // tasks are still running, so they do not busy-spin waiting for running tasks to finish.
    std::atomic<usize> m_queuedTaskCount{0};
    std::atomic<usize> m_nextStealStart{0};
    std::atomic<bool> m_shutdown{false};
};

}  // namespace spes
