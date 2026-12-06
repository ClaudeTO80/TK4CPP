/**
 * @file WorkerThread.h
 * @brief Pool worker. Internal: instances are created and owned by ThreadPool.
 * @details
 * A WorkerThread is one std::jthread that runs WorkerThread::loop(). The pool creates workers in
 * trySpawnWorker(), keeps them in its worker list, and reaps them after they finish. Application code
 * never constructs a WorkerThread. Its public accessors exist for diagnostics and are read-only.
 */
#pragma once

#include "Export.h"
#include "Task.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <thread>

/**
 * @brief Namespace of the ThreadPool module (see the module overview in ThreadPool.h).
 */
namespace TK4CPP::TP {

/// Forward declaration of the owning pool. The worker keeps a reference to it.
class ThreadPool;

/**
 * @brief A pool thread: pops tasks, runs them, and retires after idleTimeout when above minThreads.
 * @details
 * The worker loop, as a state machine:
 * @dot
 * digraph WorkerLoop {
 *   node [shape=box, style=rounded, fontname="Helvetica"];
 *   Start  [label="Start: emit WorkerStarted"];
 *   Wait   [label="Wait: popFor(idleTimeout), or pop() if idleTimeout is 0"];
 *   Busy   [label="Busy: emit WorkerBusy, then runTask()"];
 *   Idle   [label="Idle: emit WorkerIdle"];
 *   Decide [shape=diamond, label="live > minThreads ?"];
 *   Retire [label="Retire: live--, idle--"];
 *   Exit   [label="Exit: emit WorkerStopped, set finished"];
 *   Scale  [label="emit PoolScaledDown, ensureCapacity()"];
 *   Start  -> Wait;
 *   Wait   -> Busy   [label="Task popped"];
 *   Busy   -> Idle   [label="runTask() returns"];
 *   Idle   -> Wait   [label="next iteration"];
 *   Wait   -> Decide [label="Timeout"];
 *   Decide -> Retire [label="yes (CAS)"];
 *   Decide -> Wait   [label="no: keep waiting"];
 *   Retire -> Exit   [label="retired = true"];
 *   Wait   -> Exit   [label="Closed and drained: pool shutdown"];
 *   Exit   -> Scale  [label="only if retired"];
 * }
 * @enddot
 *
 * Each WorkerThread owns exactly one thread for its whole life. The thread starts in start() and ends in
 * loop(). The owning ThreadPool joins it when the object is destroyed.
 *
 * @par Algorithm (loop)
 * 1. Set the thread-local pool pointer and the OS thread name ("<name>-<id>", truncated to 15 characters
 *    on Linux). Emit WorkerStartedEvent.
 * 2. Repeat:
 *    a. Record idleSince. Wait with popFor(idleTimeout), or pop() when idleTimeout is 0.
 *    b. On Task: set _idle = false, decrement the pool's idle counter, emit WorkerBusyEvent with the wait
 *       duration, call runTask(), increment the idle counter, set _idle = true, emit WorkerIdleEvent, and
 *       continue.
 *    c. On Timeout: call tryRetire(). If it succeeds, set retired and leave the loop. Otherwise continue.
 *    d. On Closed (queue closed and empty): decrement live and idle counters and leave the loop.
 * 3. Emit WorkerStoppedEvent with the number of tasks run.
 * 4. If retired: emit PoolScaledDownEvent (removedWorkers == 1) and call ThreadPool::ensureCapacity(), so
 *    that a task queued while this worker was deciding to retire still has a consumer.
 * 5. Set _finished = true. The pool reaps the object later.
 *
 * @par Complexity
 * Each loop iteration costs one queue pop, \f$ O(\log n) \f$, plus the task. Retirement is \f$ O(1) \f$.
 *
 * @par Thread safety
 * Only the worker's own thread writes _idle, _finished and _tasksCompleted; other threads read them
 * through atomics. _current is shared with requestStopCurrentTask() and is protected by _currentMutex.
 * Public accessors are safe from any thread.
 *
 * @invariant _idle is false from the moment the worker pops a task until runTask() returns, and true
 *            otherwise.
 * @invariant The pool's live counter never drops below minThreads through retirement (see tryRetire()).
 *
 * @sa ThreadPool, TaskQueue::popFor(), TaskQueue::pop()
 */
class TK4CPP_TP_API WorkerThread {
public:
    /**
     * @brief Joins the thread. The owning pool must have closed the queue first.
     * @details std::jthread joins in its destructor. The worker loop returns only after its pop reports Closed
     *          or Timeout followed by retirement, so the join waits for the queue to be closed.
     * @pre The owning pool called TaskQueue::close() (or closeAndDrain()) before destroying the worker.
     *      Otherwise the loop is blocked in pop() and the join never returns.
     */
    ~WorkerThread();

    /**
     * @brief Copying is forbidden: a worker owns a thread.
     */
    WorkerThread(const WorkerThread&) = delete;
    /**
     * @brief Copy assignment is forbidden, for the same reason.
     */
    WorkerThread& operator=(const WorkerThread&) = delete;

    /**
     * @brief Returns the worker id, unique within one pool.
     * @return The id assigned by the pool at spawn time. Ids are never reused within a pool.
     */
    [[nodiscard]] std::size_t id() const noexcept { return _id; }
    /**
     * @brief Tells whether the worker is waiting for a task.
     * @return true while the worker waits in the queue or between tasks, false while it runs a task.
     */
    [[nodiscard]] bool        isIdle() const noexcept { return _idle.load(); }
    /**
     * @brief Tells whether loop() has returned, so the thread is ending or has ended.
     * @return true after loop() has stored _finished. The pool reaps finished workers when it spawns a new one.
     */
    [[nodiscard]] bool        isFinished() const noexcept { return _finished.load(); }
    /**
     * @brief Returns the number of tasks this worker has run to an outcome other than cancelled.
     * @return Count of tasks that finished as Completed or Failed. Tasks that were cancelled before they
     *         started are not counted.
     */
    [[nodiscard]] std::size_t tasksCompleted() const noexcept { return _tasksCompleted.load(); }

    /**
     * @brief Signals cooperative cancellation to the task being executed, if any.
     * @details Takes _currentMutex and calls requestStop() on the task. Does nothing when the worker is idle.
     *          Used by ThreadPool::shutdownNow(). The mutex is not held while the task runs.
     * @note Can be called from any thread.
     */
    void requestStopCurrentTask() noexcept;

    /**
     * @brief Returns the pool whose worker the calling thread is.
     * @return The owning pool if the calling thread is a WorkerThread loop, otherwise nullptr. The value is
     *         stored in a thread-local variable set at the start of loop().
     */
    [[nodiscard]] static const ThreadPool* currentPool() noexcept;

private:
    /// The pool creates and reaps workers, and reads their counters.
    friend class ThreadPool;
    /**
     * @brief Creates a worker that is not yet running.
     * @param pool The owning pool. The worker keeps a reference and must not outlive it.
     * @param id Id assigned by the pool.
     * @post isIdle() == true, isFinished() == false, tasksCompleted() == 0. No thread exists yet; start() creates it.
     */
    WorkerThread(ThreadPool& pool, std::size_t id);

    /**
     * @brief Creates the thread that runs loop().
     * @details Assigns a new std::jthread. If the OS refuses the thread, the constructor of std::jthread throws
     *          std::system_error and the member stays unassigned. The pool catches that case in trySpawnWorker().
     * @throws std::system_error if the thread cannot be created.
     * @pre Called once, by the pool, right after construction.
     */
    void start();
    /**
     * @brief The worker's main loop. Runs on the worker thread.
     * @details See the class documentation for the state machine and the numbered algorithm.
     * @post On return, _finished is true and the pool's live counter has been decremented exactly once for this worker.
     */
    void loop();
    /**
     * @brief Attempts to retire this worker after an idle timeout.
     * @details Retirement succeeds only while the live count is above minThreads. It is a compare-and-swap loop
     *          on the pool's live counter, so concurrent retirements cannot take the count below minThreads.
     *          On success the idle counter is decremented too.
     * @return true if this worker must exit; false if it must keep waiting.
     * @post On true, live is one lower than before the call, and the worker leaves loop().
     *
     * @par Algorithm
     * 1. Load live. While live > minThreads, CAS live to live - 1. On success decrement the idle counter and return true.
     * 2. Return false when live <= minThreads.
     *
     * @par Complexity
     * \f$ O(1) \f$ amortised; the loop repeats only when a concurrent retirement changed live.
     */
    bool tryRetire();
    /**
     * @brief Runs one task on this worker and records its outcome.
     * @details Publishes the task as the current task (so that requestStopCurrentTask() can reach it), calls
     *          ITask::run() with the pool's event bus and this worker's id, clears the current task, updates the
     *          pool's counters by outcome, and finally notifies the pool that one accepted task has finished.
     * @param task The task to run. The local reference is released before the pool is notified. If no other
     *             TaskPtr exists, the task is therefore destroyed before waitForAll() returns.
     *
     * @par Algorithm
     * 1. Set _current = task under _currentMutex.
     * 2. result = task->run(&pool.events, _id).
     * 3. Clear _current under _currentMutex.
     * 4. Increment the pool's completed, failed or cancelled counter according to result.
     * 5. Increment _tasksCompleted unless result is Cancelled.
     * 6. Release the local task pointer, then call ThreadPool::taskFinished().
     *
     * @note Events emitted during run() are delivered on this thread, while _current still holds the task.
     */
    void runTask(TaskPtr task);

    /// The owning pool. Not owned by the worker.
    ThreadPool&              _pool;
    /// Worker id, assigned by the pool and never changed.
    std::size_t              _id;
    /// True while the worker waits for a task. Written by the worker, read by isIdle().
    std::atomic<bool>        _idle{ true };
    /// Set last thing in loop(). Read by isFinished() and by the pool when it reaps the worker.
    std::atomic<bool>        _finished{ false };
    /// Tasks run by this worker that did not end Cancelled. Written by the worker only.
    std::atomic<std::size_t> _tasksCompleted{ 0 };
    /// Protects _current. Taken by runTask() and by requestStopCurrentTask(). Never held while a task executes.
    std::mutex               _currentMutex;
    /// The task being run, or null. Read by requestStopCurrentTask() under _currentMutex.
    TaskPtr                  _current;
    /// The OS thread running loop(). Joined when the worker is destroyed.
    std::jthread             _thread;
};

} // namespace TK4CPP::TP
