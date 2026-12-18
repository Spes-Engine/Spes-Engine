#include "spes/core/job_system.h"

#include <chrono>
#include <utility>

#include "spes/core/assert.h"
#include "spes/core/log.h"

namespace spes {

namespace {

// The pool and worker index of the current thread, or nullptr/-1 outside the pool's workers.
// Set at the top of workerLoop and cleared before the thread exits.
thread_local JobSystem* g_currentPool = nullptr;
thread_local i32 g_currentWorkerIndex = -1;

bool isWorkerOf(const JobSystem& pool) {
    return g_currentPool == &pool;
}

}  // namespace

void JobHandle::wait() const {
    if (m_state == nullptr || m_state->isComplete()) {
        return;
    }
    if (m_state->m_owner != nullptr) {
        m_state->m_owner->waitForState(*m_state);
    } else {
        // A state without an owner cannot make progress by helping. This does not happen for
        // states created by JobSystem; fall back to plain waiting.
        m_state->waitForCompletion();
    }
}

// ---- JobSystem ---------------------------------------------------------------------------------

JobSystem::JobSystem(const JobSystemConfig& config) {
    u32 count = config.workerThreadCount;
    if (count == 0) {
        const unsigned int hardwareThreads = std::thread::hardware_concurrency();
        count = hardwareThreads == 0 ? 1 : static_cast<u32>(hardwareThreads);
    }
    SPES_ASSERT(count >= 1, "workerThreadCount must be at least 1 (or 0 for automatic)");
    if (count == 0) {
        count = 1;
    }

    m_workers.reserve(count);
    for (usize i = 0; i < count; ++i) {
        m_workers.push_back(std::make_unique<Worker>());
    }
    for (usize i = 0; i < m_workers.size(); ++i) {
        m_workers[i]->m_thread = std::thread([this, i] { workerLoop(i); });
    }

    SPES_LOG_DEBUG("jobs", "job system started with %zu worker thread(s)", static_cast<usize>(count));
}

JobSystem::~JobSystem() {
    SPES_ASSERT(!isWorkerOf(*this), "a JobSystem must not be destroyed from its own worker thread");

    // Workers keep draining queued work (and work submitted by running tasks) until the pending
    // count reaches zero; only then do they exit. External submissions are rejected from here on.
    m_shutdown.store(true);
    notifySleepers();

    for (std::unique_ptr<Worker>& worker : m_workers) {
        if (worker->m_thread.joinable()) {
            worker->m_thread.join();
        }
    }

    SPES_LOG_DEBUG("jobs", "job system stopped");
}

JobHandle JobSystem::submit(std::function<void()> task) {
    if (!task) {
        SPES_LOG_WARN("jobs", "ignoring empty task submission");
        return JobHandle{};
    }
    if (m_shutdown.load() && !isWorkerOf(*this)) {
        SPES_ASSERT(false, "submit called while the JobSystem is shutting down");
        SPES_LOG_ERROR("jobs", "rejecting task submission while the job system is shutting down");
        return JobHandle{};
    }

    auto state = std::make_shared<detail::QueuedJobState>();
    state->m_function = std::move(task);
    state->m_owner = this;
    enqueue(state);
    return JobHandle(std::move(state));
}

void JobSystem::workerLoop(usize workerIndex) {
    g_currentPool = this;
    g_currentWorkerIndex = static_cast<i32>(workerIndex);

    while (true) {
        if (tryExecuteOneTask()) {
            continue;
        }
        if (m_shutdown.load() && m_pendingTaskCount.load() == 0) {
            break;
        }
        std::unique_lock<std::mutex> lock(m_sleepMutex);
        m_sleepCondition.wait(lock, [this] { return m_queuedTaskCount.load() > 0 || m_shutdown.load(); });
    }

    g_currentPool = nullptr;
    g_currentWorkerIndex = -1;
}

void JobSystem::enqueue(const std::shared_ptr<detail::QueuedJobState>& job) {
    // The queued count goes up before the job is pushed, so a worker that is about to sleep
    // observes it in its wait predicate instead of sleeping through the submission.
    m_pendingTaskCount.fetch_add(1);
    m_queuedTaskCount.fetch_add(1);

    if (isWorkerOf(*this) && g_currentWorkerIndex >= 0) {
        Worker& worker = *m_workers[static_cast<usize>(g_currentWorkerIndex)];
        const std::lock_guard<std::mutex> lock(worker.m_queueMutex);
        worker.m_queue.push_back(job);
    } else {
        const std::lock_guard<std::mutex> lock(m_globalQueueMutex);
        m_globalQueue.push_back(job);
    }

    notifySleepers();
}

bool JobSystem::tryExecuteOneTask() {
    std::shared_ptr<detail::QueuedJobState> job;

    // 1. The current worker's own deque, from the back (newest nested job first).
    const bool ownWorker = isWorkerOf(*this) && g_currentWorkerIndex >= 0;
    if (ownWorker && popTaskBack(*m_workers[static_cast<usize>(g_currentWorkerIndex)], job)) {
        // Found below.
    } else {
        // 2. The global deque, from the front (oldest externally submitted job first).
        {
            const std::lock_guard<std::mutex> lock(m_globalQueueMutex);
            if (!m_globalQueue.empty()) {
                job = m_globalQueue.front();
                m_globalQueue.pop_front();
            }
        }
        // 3. Steal from the front of another worker's deque (oldest job first), starting at a
        //    rotating offset so idle workers do not all contend on the same victim.
        if (!job && !m_workers.empty()) {
            const usize start =
                ownWorker ? static_cast<usize>(g_currentWorkerIndex) + 1 : m_nextStealStart.fetch_add(1);
            for (usize offset = 0; offset < m_workers.size(); ++offset) {
                const usize victimIndex = (start + offset) % m_workers.size();
                if (ownWorker && victimIndex == static_cast<usize>(g_currentWorkerIndex)) {
                    continue;
                }
                if (popTaskFront(*m_workers[victimIndex], job)) {
                    break;
                }
            }
        }
    }

    if (!job) {
        return false;
    }

    m_queuedTaskCount.fetch_sub(1);
    job->runTask();
    onTaskFinished();
    job->complete();
    return true;
}

bool JobSystem::popTaskBack(Worker& worker, std::shared_ptr<detail::QueuedJobState>& outJob) {
    const std::lock_guard<std::mutex> lock(worker.m_queueMutex);
    if (worker.m_queue.empty()) {
        return false;
    }
    outJob = worker.m_queue.back();
    worker.m_queue.pop_back();
    return true;
}

bool JobSystem::popTaskFront(Worker& worker, std::shared_ptr<detail::QueuedJobState>& outJob) {
    const std::lock_guard<std::mutex> lock(worker.m_queueMutex);
    if (worker.m_queue.empty()) {
        return false;
    }
    outJob = worker.m_queue.front();
    worker.m_queue.pop_front();
    return true;
}

void JobSystem::onTaskFinished() {
    m_pendingTaskCount.fetch_sub(1);
    notifySleepers();
}

void JobSystem::notifySleepers() {
    // Callers change the predicate state (queued/pending counts, shutdown flag) first, then
    // notify under the sleep mutex. Sleeping threads evaluate their predicate under the same
    // mutex and atomically release it as they go to sleep, so the notify either lands while
    // they are asleep, or they re-check the predicate afterwards and see the new state. Without
    // the lock, a broadcast could slip between a worker's predicate check and its sleep and be
    // lost forever (the worker would never observe shutdown).
    const std::lock_guard<std::mutex> lock(m_sleepMutex);
    m_sleepCondition.notify_all();
}

void JobSystem::waitForState(const detail::JobStateBase& state) {
    while (!state.isComplete()) {
        if (tryExecuteOneTask()) {
            continue;
        }
        // Nothing to help with right now. Sleep until work arrives, any task finishes, the pool
        // shuts down, or the state completes. The short timeout is only a safety net against a
        // missed notification; the predicate checks the same conditions the notifications signal.
        std::unique_lock<std::mutex> lock(m_sleepMutex);
        m_sleepCondition.wait_for(lock, std::chrono::milliseconds(1), [&state, this] {
            return state.isComplete() || m_queuedTaskCount.load() > 0 || m_shutdown.load();
        });
    }
}

}  // namespace spes
