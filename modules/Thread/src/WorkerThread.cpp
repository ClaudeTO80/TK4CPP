/**
 * @file WorkerThread.cpp
 * @brief Implementation of the pool worker: thread start, the worker loop, retirement and task execution.
 * @details The worker loop and the algorithms are described in the WorkerThread class documentation in
 *          WorkerThread.h.
 */
#include "TK4CPP/ThreadPool/WorkerThread.h"
#include "TK4CPP/ThreadPool/ThreadPool.h"

#include <string>

#if defined(__linux__) || defined(__APPLE__)
#  include <pthread.h>
#endif

/**
 * @brief Implementation of the TK4CPP::TP namespace for the worker.
 */
namespace TK4CPP::TP {

/**
 * Helpers private to this translation unit.
 */
namespace {

/**
 * Pool whose worker loop the current thread is running. Set once at the start of WorkerThread::loop(), and
 * therefore nullptr on every other thread.
 */
thread_local const ThreadPool* t_currentPool = nullptr;

/**
 * @brief Gives the OS thread a name, so that debuggers and process monitors show it.
 * @details Linux: pthread_setname_np with at most 15 characters, the kernel limit. macOS: at most 63
 *          characters. Other systems: no-op. Failure is ignored.
 * @param name The name to set.
 */
void setCurrentThreadName(const std::string& name) {
#if defined(__linux__)
    pthread_setname_np(pthread_self(), name.substr(0, 15).c_str());  // Linux limit: 15 chars
#elif defined(__APPLE__)
    pthread_setname_np(name.substr(0, 63).c_str());
#else
    (void)name;
#endif
}

} // namespace

/**
 * @brief Stores the pool reference and the id. No thread is started.
 */
WorkerThread::WorkerThread(ThreadPool& pool, std::size_t id) : _pool(pool), _id(id) {}

/**
 * @brief Default destructor: the std::jthread member joins the thread.
 * @details The join waits for loop() to return. That requires the owning pool to have closed the queue.
 */
WorkerThread::~WorkerThread() = default;  // std::jthread joins

/**
 * @brief Starts the thread that runs loop().
 * @details The lambda captures this worker. The std::jthread is move-assigned to _thread only after its
 *          constructor has succeeded.
 */
void WorkerThread::start() {
    _thread = std::jthread([this] { loop(); });
}

/**
 * @brief Returns the thread-local pool pointer.
 */
const ThreadPool* WorkerThread::currentPool() noexcept { return t_currentPool; }

/**
 * @brief Requests a stop on the task in _current, under _currentMutex.
 * @details A task is either present or absent for the whole call, because runTask() changes _current only under
 *          the same mutex.
 */
void WorkerThread::requestStopCurrentTask() noexcept {
    std::lock_guard lk(_currentMutex);
    if (_current) _current->requestStop();
}

/**
 * @brief Retires the worker if the live count is above minThreads, using a CAS loop on the pool's live counter.
 * @details On a failed compare-exchange, the variable is refreshed by the CAS and the condition is checked again.
 *          A successful retirement decrements the idle counter too, because the worker was idle when it timed out.
 */
bool WorkerThread::tryRetire() {
    // Only retire while we stay above minThreads; the CAS makes concurrent retirements safe.
    std::size_t live = _pool._live.load();
    while (live > _pool._config.minThreads) {
        if (_pool._live.compare_exchange_weak(live, live - 1)) {
            _pool._idle.fetch_sub(1);
            return true;
        }
    }
    return false;
}

/**
 * @brief Runs one task on this worker and records its outcome in the pool's counters.
 * @details The task is published in _current while it runs, so that requestStopCurrentTask() can signal it.
 *          The local TaskPtr is released before taskFinished(), so the task can be destroyed before waitForAll()
 *          returns, if no other owner exists.
 */
void WorkerThread::runTask(TaskPtr task) {
    {
        std::lock_guard lk(_currentMutex);
        _current = task;
    }
    const TaskStatus result = task->run(&_pool._events, _id);
    {
        std::lock_guard lk(_currentMutex);
        _current.reset();
    }

    switch (result) {
    case TaskStatus::Completed: _pool._completed.fetch_add(1); break;
    case TaskStatus::Failed:    _pool._failed.fetch_add(1);    break;
    case TaskStatus::Cancelled: _pool._cancelled.fetch_add(1); break;
    default: break;
    }
    if (result != TaskStatus::Cancelled) _tasksCompleted.fetch_add(1);

    task.reset();            // drop captured state before waiters are released
    _pool.taskFinished();
}

/**
 * @brief The worker loop: wait for a task, run it, or retire on timeout, or exit on pool shutdown.
 * @details Follows the numbered algorithm in the WorkerThread class documentation. The decrement of the live
 *          counter on shutdown happens once, on the Closed path, and retirement decrements it once on the Timeout
 *          path. The _finished flag is stored last, so the pool reaps the worker only after the loop has ended.
 */
void WorkerThread::loop() {
    t_currentPool = &_pool;
    setCurrentThreadName(_pool._config.name + "-" + std::to_string(_id));
    _pool._events.emit<WorkerStartedEvent>(_id);

    const auto idleTimeout =
        std::chrono::duration_cast<std::chrono::milliseconds>(_pool._config.idleTimeout);
    bool retired = false;

    for (;;) {
        const auto idleSince = std::chrono::steady_clock::now();
        auto r = idleTimeout.count() > 0 ? _pool._queue.popFor(idleTimeout) : _pool._queue.pop();

        if (r.status == TaskQueue::PopStatus::Task) {
            _idle.store(false);
            _pool._idle.fetch_sub(1);
            _pool._events.emit<WorkerBusyEvent>(_id,
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - idleSince));

            runTask(std::move(r.task));

            _pool._idle.fetch_add(1);
            _idle.store(true);
            _pool._events.emit<WorkerIdleEvent>(_id, _tasksCompleted.load());
            continue;
        }

        if (r.status == TaskQueue::PopStatus::Timeout) {
            if (tryRetire()) { retired = true; break; }
            continue;
        }

        // Closed and drained: pool shutdown.
        _pool._live.fetch_sub(1);
        _pool._idle.fetch_sub(1);
        break;
    }

    _pool._events.emit<WorkerStoppedEvent>(_id, _tasksCompleted.load());
    if (retired) {
        const PoolStats s = _pool.stats();
        _pool._events.emit<PoolScaledDownEvent>(s.activeWorkers, s.idleWorkers, s.queuedTasks, 1);
        // A task may have been queued while we were deciding to retire: make sure somebody serves it.
        _pool.ensureCapacity();
    }
    _finished.store(true);
}

} // namespace TK4CPP::TP
