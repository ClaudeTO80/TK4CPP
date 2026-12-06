/**
 * @file ThreadPool.h
 * @brief Dynamic, prioritised thread pool with event notifications.
 * @details
 * This is the public entry point of the TK4CPP ThreadPool module. It declares:
 * - PoolStats, a snapshot of the pool counters.
 * - SubmitResult, the std::expected type returned by every submission.
 * - ThreadPool, the pool itself.
 *
 * Related headers, included by this one: Task.h (units of work), TaskQueue.h (the queue),
 * WorkerThread.h (the workers), Events.h (the event bus) and ThreadPoolConfig.h (tuning). The observers
 * (Observers.h, PoolLogger.h) are separate headers and are not needed by the pool itself.
 *
 * Namespace: TK4CPP::TP. CMake target: TK4CPP::ThreadPool. Dependencies: standard library and Threads only.
 */
#pragma once

#include "Events.h"
#include "Export.h"
#include "Task.h"
#include "TaskQueue.h"
#include "ThreadPoolConfig.h"
#include "Types.h"
#include "WorkerThread.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <expected>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

/**
 * @brief Namespace of the ThreadPool module. Contains the pool, its tasks, its queue, its events and its observers.
 * @details Public types: ThreadPool, ThreadPoolConfig, ITask, TaskPtr, FunctionTask, Priority, TaskStatus,
 *          SubmitError, OverflowPolicy, PoolStats, SubmitResult, TaskQueue, EventBus, the event structs,
 *          Connection and Signal, and the observers MetricsCollector, RetryHandler, FileLogger and PoolLogger.
 *          WorkerThread is public but is an internal implementation detail.
 */
namespace TK4CPP::TP {

/**
 * @brief Point-in-time counters of a pool.
 * @details Returned by ThreadPool::stats(). The numbers are read one at a time, so under concurrency the
 *          fields may disagree by a few units with each other. The cumulative counters only grow.
 * @invariant activeWorkers + idleWorkers <= workers alive at the time of the read, up to the same few-unit skew.
 */
struct PoolStats {
    std::size_t activeWorkers;   ///< Workers currently running a task.
    std::size_t idleWorkers;     ///< Workers waiting for a task.
    std::size_t queuedTasks;     ///< Tasks waiting in the queue.
    std::size_t totalCompleted;  ///< Tasks that finished without throwing (cumulative).
    std::size_t totalFailed;     ///< Tasks that threw (cumulative).
    std::size_t totalCancelled;  ///< Tasks cancelled before running (cumulative).
    std::size_t totalRejected;   ///< submit() calls refused because the queue was full (cumulative).
};

/**
 * @brief Result of a submit operation: an empty value on success, or the reason of the refusal.
 * @details Returned by ThreadPool::submit() and ThreadPool::submit(FunctionTask::Func, std::string, Priority).
 *          Marked [[nodiscard]] at the call sites, so a refusal cannot be ignored silently.
 * @see [std::expected](https://en.cppreference.com/w/cpp/utility/expected)
 */
using SubmitResult = std::expected<void, SubmitError>;

/**
 * @brief Thread pool with priorities, dynamic scaling and an event bus.
 * @details
 * - Scale up: when a task is queued and no worker is idle, a worker is added (up to maxThreads).
 * - Scale down: a worker above minThreads retires after idleTimeout.
 * - Shutdown: graceful (drain the queue) or immediate (cancel queued tasks and ask running tasks to stop).
 *
 * Every member function is thread-safe, except that the destructor must not run concurrently with any
 * other call. The pool is neither copyable nor movable. Event handlers run on the thread that caused the
 * event (see Events.h).
 *
 * Lifecycle states (ThreadPool::State):
 * @dot
 * digraph PoolLifecycle {
 *   node [shape=box, style=rounded, fontname="Helvetica"];
 *   Created  -> Running  [label="start(): spawns minThreads workers"];
 *   Running  -> Running  [label="start(): no-op"];
 *   Running  -> Stopping [label="shutdown(): CAS Running to Stopping"];
 *   Stopping -> Stopped  [label="queue closed, all workers joined"];
 *   Stopped  -> Running  [label="start(): queue reopened"];
 *   Stopped  -> Stopped  [label="shutdown(): no-op"];
 * }
 * @enddot
 *
 * submit() is refused with NotRunning in Created, Stopping and Stopped. shutdown() is a no-op unless the
 * pool is Running.
 *
 * @par Algorithm (submit)
 * 1. If the task is null, return InvalidTask.
 * 2. If the state is not Running, return NotRunning. No event is emitted for this refusal.
 * 3. Call task->prepareForSubmit(). If the task is already queued, running or finished, return InvalidTask.
 *    No event is emitted for this refusal.
 * 4. Increment the pending count, then emit TaskSubmittedEvent. This happens before the push, so
 *    "submitted" always precedes "started" in the event stream.
 * 5. Choose blocking mode: block = (overflowPolicy == Block) and the caller is not a worker of this pool.
 * 6. Push the task into the queue, blocking if block is true.
 * 7a. On Ok: call ensureCapacity() and return success.
 * 7b. On Full or Closed: call abortSubmit(previous). For Full, increment the rejected counter and emit
 *     PoolQueueFullEvent. Then emit TaskRejectedEvent, decrement the pending count (taskFinished), and return
 *     QueueFull or NotRunning.
 *
 * @par Algorithm (scale up, ensureCapacity)
 * While the state is Running, and queue size > idle count, and live count < maxThreads:
 * 1. Call trySpawnWorker(). If it fails, stop.
 * 2. Emit PoolScaledUpEvent with the new live count.
 *
 * In symbols, with q the queue size, i the idle count, l the live count and M = maxThreads:
 * \f[ \text{spawn} \iff \text{state} = \texttt{Running} \land q > i \land l < M \f]
 * A new worker is counted as idle at birth, so a single queued task can start one worker and no more.
 *
 * @par Algorithm (shutdown)
 * 1. If the caller is one of this pool's workers, throw std::logic_error.
 * 2. Take the lifecycle mutex. CAS the state from Running to Stopping. If that fails, return.
 * 3. Record the queue size as pendingAtCall.
 * 4. If waitForPending is false, call discardPendingAndClose(): request a stop on every running task,
 *    close and drain the queue, then cancel, count and emit TaskCancelledEvent for each queued task.
 * 5. Close the queue (wakes waiting workers). Workers keep popping until the queue is closed and empty,
 *    which is the graceful drain.
 * 6. Move the worker list out under the workers mutex, then destroy it outside the lock. Destroying the
 *    list joins every worker thread.
 * 7. Store Stopped and emit PoolShutdownEvent with the graceful flag and pendingAtCall.
 *
 * Retries triggered while a shutdown is in progress are refused, because the state is no longer Running.
 * A failed task that is refused stays Failed.
 *
 * @par Complexity
 * - submit(): \f$ O(\log n) \f$ for the push, plus at most one spawn per call.
 * - stats(): \f$ O(1) \f$ plus one lock acquisition for the queue size.
 * - shutdown(): time for the queued tasks (graceful) or \f$ O(n) \f$ to discard them (immediate), then the
 *   time for running tasks to finish.
 *
 * @invariant 0 <= live <= maxThreads at all times after construction.
 * @invariant At quiescence (no submit() in progress), pending == queued + running, where pending is the
 *            number of tasks accepted and not yet finished.
 *
 * @par References
 * - [std::jthread](https://en.cppreference.com/w/cpp/thread/jthread)
 * - [std::expected](https://en.cppreference.com/w/cpp/utility/expected)
 *
 * @code
 * ThreadPool pool(ThreadPoolConfig::cpuBound());
 * pool.start();
 * auto fut = pool.submitWithFuture([] { return 42; });
 * if (fut) std::cout << fut->get() << '\n';
 * pool.shutdown();
 * @endcode
 *
 * @sa ThreadPoolConfig, ITask, TaskQueue, EventBus, MetricsCollector, RetryHandler, PoolLogger
 */
class TK4CPP_TP_API ThreadPool {
public:
    /**
     * @brief Creates a pool in the Created state. No thread is started.
     * @param config Tuning parameters. Copied and sanitised: maxThreads is raised to at least minThreads and to
     *               at least 1. See ThreadPoolConfig.
     * @post isRunning() == false, workerCount() == 0, stats() reports zero counters.
     * @post config() returns the sanitised copy.
     */
    explicit ThreadPool(ThreadPoolConfig config = ThreadPoolConfig::defaults());

    /**
     * @brief Performs a graceful shutdown if the pool is still running.
     * @details Equivalent to shutdown(true): waits until every queued and running task has finished, then joins
     *          the workers. Exceptions from shutdown() are caught and discarded, as a destructor must not throw.
     * @warning Destroying the pool from one of its own workers is not supported. The shutdown exception is
     *          discarded, and the members are then destroyed while workers may still be running.
     */
    ~ThreadPool();

    /**
     * @brief Copying is forbidden: a pool owns threads and a bus that observers are connected to.
     */
    ThreadPool(const ThreadPool&) = delete;
    /**
     * @brief Copy assignment is forbidden, for the same reason.
     */
    ThreadPool& operator=(const ThreadPool&) = delete;

    // ── Submission ─────────────────────────────────────────────────────────

    /**
     * @brief Queues an already built task.
     * @details Runs the submit algorithm described in the class documentation. The task is validated and
     *          armed by ITask::prepareForSubmit(), then pushed into the queue. A worker is added if needed.
     * @param task The task. Must not be null, and must be in a state that allows submission (Pending, or
     *             Failed for a retry).
     * @return Success, or the reason of the refusal: NotRunning, QueueFull or InvalidTask.
     * @pre The task is owned by a shared_ptr. The pool keeps the TaskPtr alive while the task is queued.
     * @post On success the task is Queued or Running, and TaskSubmittedEvent has been emitted.
     * @post On refusal the task is unchanged (Pending or Failed), and TaskRejectedEvent has been emitted if the push failed.
     * @note A refusal before the push (NotRunning, InvalidTask) emits no event.
     * @note Calls from a worker of a pool with OverflowPolicy::Block do not wait: they are refused with QueueFull instead.
     */
    [[nodiscard]] SubmitResult submit(TaskPtr task);

    /**
     * @brief Wraps @p fn in a FunctionTask and queues it.
     * @details Equivalent to submit(std::make_shared<FunctionTask>(fn, name, priority)). The FunctionTask is
     *          created here, so the caller does not need the TaskPtr.
     * @param fn Callable to run, invocable as `void()`.
     * @param name Label used in events and logs. Default "task".
     * @param priority Scheduling priority. Default Normal.
     * @return The same as submit(TaskPtr).
     * @note The result of @p fn is not available. Use submitWithFuture() if it is needed.
     */
    [[nodiscard]] SubmitResult submit(FunctionTask::Func fn,
                                      std::string name = "task",
                                      Priority priority = Priority::Normal);

    /**
     * @brief Queues a callable and returns a future for its result.
     * @details
     * The callable is moved into a std::packaged_task. The future of that packaged task is returned, and the
     * packaged task itself is wrapped in a FunctionTask and submitted.
     *
     * - If @p fn throws, the exception is stored in the future and rethrown by get(). The task itself then
     *   counts as Completed, because the packaged task does not rethrow to the worker.
     * - If the task is discarded by shutdownNow() before it runs, the packaged task is destroyed without
     *   running. The future then throws std::future_error with code broken_promise.
     *
     * @tparam F Callable type. Invoked as an lvalue. Its result type R is std::invoke_result_t<std::decay_t<F>&>.
     * @param fn Callable. Moved into the task.
     * @param name Label. Default "task".
     * @param priority Scheduling priority. Default Normal.
     * @return The future on success, or the SubmitError reason of the refusal.
     * @note Being a template, it is defined in this header.
     * @see [std::packaged_task](https://en.cppreference.com/w/cpp/thread/packaged_task)
     */
    template<class F>
    [[nodiscard]] auto submitWithFuture(F&& fn, std::string name = "task",
                                        Priority priority = Priority::Normal)
        -> std::expected<std::future<std::invoke_result_t<std::decay_t<F>&>>, SubmitError>
    {
        using R = std::invoke_result_t<std::decay_t<F>&>;
        std::packaged_task<R()> packaged(std::forward<F>(fn));
        std::future<R> future = packaged.get_future();
        auto r = submit(FunctionTask::Func([p = std::move(packaged)]() mutable { p(); }),
                        std::move(name), priority);
        if (!r) return std::unexpected(r.error());
        return future;
    }

    // ── Lifecycle ──────────────────────────────────────────────────────────

    /**
     * @brief Starts minThreads workers. No-op if already running. May be called again after shutdown().
     * @details
     * Takes the lifecycle mutex. From Created or Stopped it sets the state to Running (reopening the queue
     * if it was Stopped), spawns minThreads workers, and emits PoolStartedEvent.
     *
     * @post isRunning() == true.
     * @warning If the OS refuses every thread, start() still reports Running with zero workers, and the
     *          queued tasks have no consumer until a later submit() succeeds in creating one. The return value
     *          does not signal this.
     * @warning Must not be called from a worker of this pool while shutdown() is in progress. shutdown() holds
     *          the lifecycle mutex while it joins the workers, so the call would wait for the join that waits for it.
     */
    void start();

    /**
     * @brief Stops the pool and joins every worker.
     * @details
     * The shutdown algorithm is described in the class documentation. In short: with waitForPending true, all
     * queued tasks run before the workers exit (graceful); with false, the queue is cancelled and running tasks
     * are asked to stop (immediate). The call returns after every worker thread has been joined.
     *
     * Safe to call more than once. Only the first call that finds the state Running does the work; the others
     * return at once. The call blocks until the joins finish, so it must not be called while holding a lock that a
     * task or handler needs.
     *
     * @param waitForPending true: run all queued tasks first. false: cancel them.
     * @throws std::logic_error if called from one of the pool's own workers.
     * @post isRunning() == false, workerCount() == 0.
     * @post PoolShutdownEvent has been emitted, with graceful == waitForPending.
     * @sa shutdownNow(), start()
     */
    void shutdown(bool waitForPending = true);

    /**
     * @brief Equivalent to shutdown(false): cancels queued tasks and signals running ones to stop.
     * @details Running tasks finish on their own. A task that ignores its stop token runs to completion
     *          before shutdownNow() returns, because the join waits for it.
     */
    void shutdownNow();

    /**
     * @brief Blocks until every accepted task has finished.
     * @details Waits until the pending count reaches zero, that is, until the queue is empty and no task is
     *          running, and every event of the finished tasks has been delivered. A task that a handler resubmits
     *          during its TaskFailedEvent is counted before its old run is counted as finished, so waitForAll()
     *          also waits for retries.
     * @warning Calling it from a worker of this pool deadlocks. The calling task is itself pending, so the
     *          count cannot reach zero.
     * @note Returns immediately if nothing was submitted or everything has already finished.
     */
    void waitForAll();

    /**
     * @brief waitForAll() with a timeout.
     * @param timeout Maximum time to wait.
     * @return true if the pending count reached zero within the timeout; false if the timeout expired first.
     * @warning The same self-wait deadlock as waitForAll() applies, but it ends at the timeout and returns false.
     */
    [[nodiscard]] bool waitForAll(std::chrono::milliseconds timeout);

    // ── Observation ────────────────────────────────────────────────────────

    /**
     * @brief Returns the event bus of this pool.
     * @return Reference to the bus. Valid for the lifetime of the pool. Subscribing and unsubscribing are thread-safe.
     * @sa EventBus::on()
     */
    EventBus& events() noexcept { return _events; }

    /**
     * @brief Returns a point-in-time snapshot of the pool counters.
     * @details The cumulative counters (completed, failed, cancelled, rejected) and the live and idle counts are
     *          atomics. The queue size is read under the queue's mutex. The fields are not read together under a
     *          single lock, so they can disagree by a few units under concurrency.
     * @return The snapshot. activeWorkers is live minus idle, with idle capped at live.
     */
    [[nodiscard]] PoolStats   stats() const noexcept;
    /**
     * @brief Returns the number of workers alive and not yet retired or stopped.
     * @return The live count. Includes idle workers. A worker that has retired but whose thread has not yet
     *         exited is not counted.
     */
    [[nodiscard]] std::size_t workerCount() const noexcept { return _live.load(); }
    /**
     * @brief Tells whether the pool accepts submissions.
     * @return true in state Running; false in Created, Stopping and Stopped.
     */
    [[nodiscard]] bool        isRunning() const noexcept { return _state.load() == State::Running; }
    /**
     * @brief Returns the configuration in force.
     * @return The sanitised copy made at construction. It never changes afterwards.
     * @sa ThreadPoolConfig
     */
    [[nodiscard]] const ThreadPoolConfig& config() const noexcept { return _config; }

    /**
     * @brief Tells whether the calling thread is a worker of this pool.
     * @return true if WorkerThread::currentPool() of the calling thread is this pool. False for workers of other
     *         pools and for every non-worker thread.
     * @sa WorkerThread::currentPool()
     */
    [[nodiscard]] bool onWorkerThread() const noexcept;

private:
    /// Workers read the configuration, the queue, the counters and the bus, and they call back into the pool.
    friend class WorkerThread;
    /**
     * @brief Lifecycle state of the pool.
     * @details
     * - Created: constructed, never started. No workers, submissions refused.
     * - Running: accepting submissions, workers exist.
     * - Stopping: shutdown() is in progress. Submissions are refused, and the queue is being drained or discarded.
     * - Stopped: all workers joined. start() may run again.
     * The state changes only along the edges of the lifecycle diagram.
     */
    enum class State { Created, Running, Stopping, Stopped };

    /**
     * @brief Creates one worker thread if the pool is Running and below maxThreads.
     * @details Under the workers mutex, it reaps finished workers, assigns the next id and increments the live
     *          and idle counters (a new worker is idle). It then creates the worker and starts its thread. If the
     *          thread cannot be created, the counters and the list are restored and false is returned.
     * @return true if a worker was created. false if the state is not Running, if the live count is at
     *         maxThreads, or if the OS refused the thread.
     * @post On true, workerCount() has increased by one.
     *
     * @par Algorithm
     * 1. Lock the workers mutex. Return false if the state is not Running or live >= maxThreads.
     * 2. Reap finished workers. Their objects are moved out and destroyed after the lock is released, so the
     *    join does not happen under the mutex.
     * 3. Take the next worker id. Increment live and idle.
     * 4. Create the WorkerThread and start its thread. On std::system_error, remove the new worker, decrement
     *    live and idle, and return false.
     *
     * @warning If `new WorkerThread(...)` itself throws (for example std::bad_alloc), the catch block still calls
     *          pop_back() on _workers. That removes the last existing worker from the list, which is a running worker,
     *          and its destructor then blocks on a join that cannot finish. The catch clause assumes the object
     *          was already appended, which is true only for a failure in start().
     * @todo Create the worker in a local std::unique_ptr, append it only after start() succeeded, and
     *       remove the pop_back() from the first failure path.
     */
    bool trySpawnWorker();
    /**
     * @brief Adds workers while queued tasks outnumber idle workers and the pool is below maxThreads.
     * @details Called after every successful push and by a worker that retired. The while loop stops at the
     *          first failed spawn, so a refused thread does not cause a busy loop.
     *
     * Condition for one more worker, with q the queue size, i the idle count, l the live count and M = maxThreads:
     * \f[ q > i \,\land\, l < M \,\land\, \text{state} = \texttt{Running} \f]
     *
     * @par Algorithm
     * 1. While the condition holds, call trySpawnWorker(). Stop if it returns false.
     * 2. Emit PoolScaledUpEvent with the activeWorkers, idleWorkers and queuedTasks snapshot, and the new live count.
     *
     * @par Complexity
     * \f$ O(k) \f$ where \f$ k \f$ is the number of workers added in this call.
     * @par Dekker-style handshake
     * The source comments describe a handshake: a producer pushes and then reads idle and live, and a retiring
     * worker decrements live and idle and then calls ensureCapacity() itself. The intent is that a task queued
     * while a worker retires is always served by some worker. The documentation does not re-derive the memory
     * ordering argument, which depends on the queue mutex and on the atomic counters, so treat it as the design
     * intent rather than a proven property.
     */
    void ensureCapacity();
    /**
     * @brief Moves finished workers out of the worker list.
     * @details Partitions the list so that unfinished workers come first (stable order), then moves the
     *          finished ones into @p graveyard and erases them from the list.
     * @param graveyard Receives the finished workers. The caller destroys it after releasing the lock, which
     *                  joins those threads.
     * @pre The caller holds _workersMutex.
     * @post Every element of _workers satisfies !isFinished() at the time of the partition.
     * @par Complexity
     * \f$ O(w) \f$ where \f$ w \f$ is the number of workers.
     */
    void reapFinishedLocked(std::vector<std::unique_ptr<WorkerThread>>& graveyard);
    /**
     * @brief Cancels every queued task and asks every running task to stop. Used by immediate shutdown.
     * @details Running tasks are signalled first, under the workers mutex. The queue is then closed and drained
     *          in one step. Each drained task is cancelled, counted, announced with TaskCancelledEvent (worker id 0),
     *          and its pending count is released.
     * @return The number of queued tasks that were discarded.
     * @post The queue is closed, so no worker can pop a task after this call.
     * @par Complexity
     * \f$ O(n) \f$ for the \f$ n \f$ queued tasks.
     */
    std::size_t discardPendingAndClose();
    /**
     * @brief Decrements the pending count, and wakes waitForAll() when it reaches zero.
     * @details The done mutex is taken around the notification only when the count reaches zero, and the waiter
     *          re-checks the count under the same mutex. This avoids a lost wake-up between its check and its wait.
     * @note Called once for every task that the pool accepted and that finished, was cancelled, or was rejected.
     */
    void taskFinished() noexcept;


    /// Sanitised configuration, fixed at construction.
    ThreadPoolConfig _config;
    /// The priority queue of accepted tasks. Its capacity comes from maxQueueSize.
    TaskQueue        _queue;
    /// The per-pool event bus. Emitted to by the pool, the workers and the tasks.
    EventBus         _events;

    /// Protects _workers, and serialises spawning, reaping and the snapshot of the worker list during shutdown.
    /// Lock order: lifecycle mutex, then workers mutex, then a worker's current-task mutex.
    std::mutex                                 _workersMutex;
    /// Owned worker objects, including finished workers that have not been reaped yet. Protected by _workersMutex.
    std::vector<std::unique_ptr<WorkerThread>> _workers;
    /// Serialises start() and shutdown(). shutdown() holds it while joining workers, so start() waits for the
    /// shutdown to end.
    std::mutex                                 _lifecycleMutex;  // serialises start()/shutdown()

    /// Current lifecycle state. Read lock-free by submit() and isRunning().
    std::atomic<State>       _state{ State::Created };
    /// Workers alive. Incremented under the workers mutex on spawn. Decremented by a retiring worker (CAS) or by a
    /// worker leaving on shutdown.
    std::atomic<std::size_t> _live{ 0 };       // workers alive (not yet retired/stopped)
    /// Workers waiting for a task. A new worker is counted as idle at birth.
    std::atomic<std::size_t> _idle{ 0 };       // workers waiting for a task
    /// Accepted tasks not yet finished, including the tasks being submitted. waitForAll() waits for this to reach zero.
    std::atomic<std::size_t> _pending{ 0 };    // accepted tasks not yet finished (queued + running)
    /// Source of worker ids. Incremented once per spawn, so ids are not reused.
    std::atomic<std::size_t> _nextWorkerId{ 0 };
    /// Cumulative count of tasks that completed. Reported as PoolStats::totalCompleted.
    std::atomic<std::size_t> _completed{ 0 };
    /// Cumulative count of tasks that failed. Reported as PoolStats::totalFailed.
    std::atomic<std::size_t> _failed{ 0 };
    /// Cumulative count of tasks cancelled before running, either by a worker or during an immediate shutdown.
    std::atomic<std::size_t> _cancelled{ 0 };
    /// Cumulative count of submissions refused because the bounded queue was full. Other refusals are not counted.
    std::atomic<std::size_t> _rejected{ 0 };

    /// Pairs with _doneCv for waitForAll(). Taken only around the notification in taskFinished() and around the wait.
    std::mutex              _doneMutex;
    /// Signalled when the pending count reaches zero.
    std::condition_variable _doneCv;
};

} // namespace TK4CPP::TP
