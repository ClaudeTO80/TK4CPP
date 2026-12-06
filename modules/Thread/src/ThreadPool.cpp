/**
 * @file ThreadPool.cpp
 * @brief Implementation of ThreadPool: lifecycle, submission, scaling, shutdown and statistics.
 * @details
 * The lock order is: lifecycle mutex, then workers mutex, then a worker's current-task mutex. The done mutex
 * and the queue mutex are never held while calling into another of these locks. Algorithms are described in
 * the ThreadPool class documentation in ThreadPool.h.
 */
#include "TK4CPP/ThreadPool/ThreadPool.h"

#include <algorithm>
#include <stdexcept>

/**
 * @brief Implementation of the TK4CPP::TP namespace for the pool.
 */
namespace TK4CPP::TP {

/**
 * Helpers private to this translation unit.
 */
namespace {

/**
 * @brief Returns @p c with maxThreads raised to at least minThreads and at least 1.
 * @param c The configuration to correct. Taken by value.
 * @return The corrected copy. Other fields are unchanged.
 */
ThreadPoolConfig sanitize(ThreadPoolConfig c) {
    c.maxThreads = std::max({ c.maxThreads, c.minThreads, std::size_t{ 1 } });
    return c;
}

} // namespace

/**
 * @brief Stores the sanitised configuration and sizes the queue from maxQueueSize.
 * @details No thread is created. The state is Created. The queue member is initialised from the sanitised copy.
 */
ThreadPool::ThreadPool(ThreadPoolConfig config)
    : _config(sanitize(std::move(config)))
    , _queue(_config.maxQueueSize)
{}

/**
 * @brief Shuts the pool down gracefully if it is still running, discarding any exception.
 * @details Calls shutdown(true) inside a try block. The shutdown throws only when called from a worker.
 */
ThreadPool::~ThreadPool() {
    try {
        shutdown(true);
    }
    catch (...) { /* never throw from a destructor */ }
}

// ───────────────────────────── lifecycle ─────────────────────────────

/**
 * @brief Moves the pool to Running and spawns minThreads workers.
 * @details Holds the lifecycle mutex for the whole call. A Stopped pool reopens its queue first. Spawn failures
 *          are not reported: trySpawnWorker() returns false and the loop continues. PoolStartedEvent is emitted
 *          last, with the snapshot taken after the spawns.
 */
void ThreadPool::start() {
    std::lock_guard lifecycle(_lifecycleMutex);
    const State s = _state.load();
    if (s == State::Running) return;
    if (s == State::Stopped) _queue.reopen();

    _state.store(State::Running);
    for (std::size_t i = 0; i < _config.minThreads; ++i)
        trySpawnWorker();

    const PoolStats st = stats();
    _events.emit<PoolStartedEvent>(st.activeWorkers, st.idleWorkers, st.queuedTasks);
}

/**
 * @brief Shuts the pool down as described in the class documentation.
 * @details Holds the lifecycle mutex until the workers have been joined. The join happens outside the workers
 *          mutex, because a worker may still call back into the pool (for example, through submit()).
 *          The state is stored as Stopped only after the join.
 */
void ThreadPool::shutdown(bool waitForPending) {
    if (onWorkerThread())
        throw std::logic_error("ThreadPool::shutdown() called from one of the pool's own workers");

    std::lock_guard lifecycle(_lifecycleMutex);
    State expected = State::Running;
    if (!_state.compare_exchange_strong(expected, State::Stopping)) return;

    const std::size_t pendingAtCall = _queue.size();
    if (!waitForPending) discardPendingAndClose();

    // Workers keep popping until the queue is closed *and* empty, which gives the graceful drain.
    _queue.close();

    std::vector<std::unique_ptr<WorkerThread>> workers;
    {
        std::lock_guard lk(_workersMutex);
        workers.swap(_workers);
    }
    workers.clear();  // joins every thread (outside any lock: workers may call back into the pool)

    _state.store(State::Stopped);
    const PoolStats st = stats();
    _events.emit<PoolShutdownEvent>(st.activeWorkers, st.idleWorkers, st.queuedTasks,
                                    waitForPending, pendingAtCall);
}

/**
 * @brief Forwards to shutdown(false).
 */
void ThreadPool::shutdownNow() { shutdown(false); }

/**
 * @brief Asks running tasks to stop, then cancels and accounts for every queued task.
 * @details Running tasks are signalled under the workers mutex. closeAndDrain() removes the queued tasks and
 *          closes the queue in one step, so no producer can add a task afterwards. Each discarded task is
 *          cancelled, counted in _cancelled, announced, and released through taskFinished().
 * @return Number of discarded tasks.
 */
std::size_t ThreadPool::discardPendingAndClose() {
    // Running tasks: ask them to stop cooperatively.
    {
        std::lock_guard lk(_workersMutex);
        for (auto& w : _workers) w->requestStopCurrentTask();
    }
    // Queued tasks: cancel and account for them.
    auto discarded = _queue.closeAndDrain();
    for (auto& t : discarded) {
        t->cancel();
        _cancelled.fetch_add(1);
        _events.emit<TaskCancelledEvent>(t, 0);
        t.reset();
        taskFinished();
    }
    return discarded.size();
}

/**
 * @brief Releases one pending count, and notifies waiters when the count becomes zero.
 * @details The done mutex is taken only for the notification. The waiter re-checks the count under the same
 *          mutex, so the wake-up cannot be lost.
 */
void ThreadPool::taskFinished() noexcept {
    if (_pending.fetch_sub(1) == 1) {
        std::lock_guard lk(_doneMutex);  // pairs with the predicate check in waitForAll()
        _doneCv.notify_all();
    }
}

/**
 * @brief Waits on the done condition variable until the pending count is zero.
 * @details The predicate is evaluated under _doneMutex, which pairs with taskFinished().
 */
void ThreadPool::waitForAll() {
    std::unique_lock lk(_doneMutex);
    _doneCv.wait(lk, [this] { return _pending.load() == 0; });
}

/**
 * @brief Waits on the done condition variable for at most @p timeout.
 * @details Same predicate and mutex as waitForAll(). wait_for returns the final value of the predicate.
 * @return true if the pending count reached zero.
 */
bool ThreadPool::waitForAll(std::chrono::milliseconds timeout) {
    std::unique_lock lk(_doneMutex);
    return _doneCv.wait_for(lk, timeout, [this] { return _pending.load() == 0; });
}

// ───────────────────────────── submission ─────────────────────────────

/**
 * @brief Validates, arms and queues a task, then makes sure a worker can serve it.
 * @details Follows the submit algorithm in the class documentation. The pending count is incremented before
 *          TaskSubmittedEvent is emitted and before the push, so a rejection can undo it through taskFinished().
 *          The blocking flag is set only for OverflowPolicy::Block and for callers that are not workers of this pool.
 */
SubmitResult ThreadPool::submit(TaskPtr task) {
    if (!task) return std::unexpected(SubmitError::InvalidTask);
    if (_state.load() != State::Running) return std::unexpected(SubmitError::NotRunning);

    const auto previous = task->prepareForSubmit();
    if (!previous) return std::unexpected(SubmitError::InvalidTask);

    _pending.fetch_add(1);
    // Emitted before the push so that "submitted" always precedes "started" in the event stream.
    _events.emit<TaskSubmittedEvent>(task, std::size_t{ 0 });

    const bool block = _config.overflowPolicy == OverflowPolicy::Block && !onWorkerThread();
    const auto pushed = _queue.push(task, block);
    if (pushed != TaskQueue::PushResult::Ok) {
        task->abortSubmit(*previous);
        const SubmitError why = pushed == TaskQueue::PushResult::Full ? SubmitError::QueueFull
                                                                      : SubmitError::NotRunning;
        if (why == SubmitError::QueueFull) {
            _rejected.fetch_add(1);
            const PoolStats st = stats();
            _events.emit<PoolQueueFullEvent>(st.activeWorkers, st.idleWorkers, st.queuedTasks, task);
        }
        _events.emit<TaskRejectedEvent>(task, why);
        taskFinished();
        return std::unexpected(why);
    }

    ensureCapacity();
    return {};
}

/**
 * @brief Creates a FunctionTask and forwards it to submit(TaskPtr).
 */
SubmitResult ThreadPool::submit(FunctionTask::Func fn, std::string name, Priority priority) {
    return submit(std::make_shared<FunctionTask>(std::move(fn), std::move(name), priority));
}

// ───────────────────────────── workers ─────────────────────────────

/**
 * @brief Creates one worker under the workers mutex, starts its thread, and reaps finished workers.
 * @details The finished workers are destroyed after the lock is released, because their destructors join the
 *          threads. See the warning and the todo in ThreadPool.h about the catch clause, which pops the last
 *          element of the list whenever the allocation of the new worker throws.
 * @return true if the worker was created and started.
 */
bool ThreadPool::trySpawnWorker() {
    std::vector<std::unique_ptr<WorkerThread>> graveyard;  // destroyed (joined) after the lock is released
    {
        std::lock_guard lk(_workersMutex);
        if (_state.load() != State::Running) return false;
        if (_live.load() >= _config.maxThreads) return false;

        reapFinishedLocked(graveyard);

        const std::size_t id = _nextWorkerId.fetch_add(1);
        _live.fetch_add(1);
        _idle.fetch_add(1);  // a new worker is born idle
        try {
            _workers.emplace_back(new WorkerThread(*this, id));
            _workers.back()->start();
        }
        catch (...) {  // e.g. std::system_error when the OS refuses a thread
            _workers.pop_back();
            _live.fetch_sub(1);
            _idle.fetch_sub(1);
            return false;
        }
    }
    return true;
}

/**
 * @brief Partitions the worker list and moves the finished workers into @p graveyard.
 * @details std::stable_partition keeps the relative order of the live workers. The finished tail is moved out
 *          and then erased from the list. Caller holds the workers mutex.
 */
void ThreadPool::reapFinishedLocked(std::vector<std::unique_ptr<WorkerThread>>& graveyard) {
    auto it = std::stable_partition(_workers.begin(), _workers.end(),
                                    [](const auto& w) { return !w->isFinished(); });
    for (auto f = it; f != _workers.end(); ++f) graveyard.push_back(std::move(*f));
    _workers.erase(it, _workers.end());
}

/**
 * @brief Spawns workers while queued tasks outnumber idle workers and the live count is below maxThreads.
 * @details The loop condition re-reads the counters on every iteration. A failed spawn ends the loop, so the
 *          call cannot spin when the OS refuses threads.
 */
void ThreadPool::ensureCapacity() {
    // Dekker-style handshake with retiring workers: they re-run this check after decrementing the
    // counters, so a task queued while a worker retires is never left without a consumer.
    while (_state.load() == State::Running &&
           _queue.size() > _idle.load() &&
           _live.load() < _config.maxThreads) {
        if (!trySpawnWorker()) break;
        const PoolStats st = stats();
        _events.emit<PoolScaledUpEvent>(st.activeWorkers, st.idleWorkers, st.queuedTasks, _live.load());
    }
}

// ───────────────────────────── observation ─────────────────────────────

/**
 * @brief Builds the snapshot from the atomic counters and the queue size.
 * @details The idle count is clamped to the live count, so activeWorkers cannot underflow when the two counters
 *          are read at different instants. The queue size is read under the queue mutex.
 */
PoolStats ThreadPool::stats() const noexcept {
    const std::size_t live = _live.load();
    const std::size_t idle = std::min(_idle.load(), live);
    return { live - idle, idle, _queue.size(),
             _completed.load(), _failed.load(), _cancelled.load(), _rejected.load() };
}

/**
 * @brief Compares the calling thread's pool with this pool.
 */
bool ThreadPool::onWorkerThread() const noexcept { return WorkerThread::currentPool() == this; }


} // namespace TK4CPP::TP
