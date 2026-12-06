/**
 * @file Executor.h
 * @brief Execution back-end abstraction and a minimal thread pool.
 */
#pragma once

#include <TK4CPP/Scheduler/Export.h>

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

namespace TK4CPP::Scheduler {

/**
 * @brief Runs job executions off the dispatcher thread.
 *
 * @details Implement this to run jobs on an existing thread pool (ThreadPoolAdapter does so for TK4CPP::TP).
 * JobScheduler calls submit from three places: the dispatcher thread (due triggers), the thread that calls
 * JobScheduler::start (recovered executions), and the thread that calls JobScheduler::triggerJobNow. It never
 * calls submit while holding the scheduler's mutex. JobScheduler calls shutdown at most once, from
 * JobScheduler::shutdown, and only for a started scheduler. A submit that races with shutdown is refused by
 * the executor, so implementations must handle a submit after shutdown has begun.
 *
 * @par Thread-safety
 * Implementations must be thread-safe: submit may be called from the dispatcher and from application threads
 * at the same time.
 * @note The interface has only pure virtual and inline members, so it is not exported and needs no export macro.
 * @sa ThreadPoolExecutor, ThreadPoolAdapter, JobScheduler::Options
 */
class IExecutor {
public:
    /// @brief Destroys the executor. Implementations stop their workers here if they have not been stopped.
    virtual ~IExecutor() = default;

    /**
     * @brief Queues a task.
     *
     * @details Called on the dispatcher thread, on the thread that calls JobScheduler::start, or on the thread
     * that calls JobScheduler::triggerJobNow. Keep it short: a blocking submit on the dispatcher delays every
     * trigger. The task passed in never throws, because the scheduler catches handler and listener exceptions
     * inside it.
     *
     * @param task  Work to run exactly once.
     * @param label Human readable origin of the task (the job id), for logs and pool events.
     * @return true if the task was accepted and will run. A task discarded later by shutdown(false) does not run
     *         and is not reported to listeners; a tracked (recoverable) execution keeps its in-flight record and is
     *         re-run at the next start(). false if the task was refused (stopped executor, full queue): it never
     *         runs, and the scheduler reports the refusal to its listeners.
     */
    [[nodiscard]] virtual bool submit(std::function<void()> task, std::string_view label) = 0;

    /**
     * @brief Stops the executor and waits for tasks already running.
     * @param drainQueue If true, queued tasks are executed first; if false they are discarded without running.
     * @details Must not be called from one of the executor's own tasks: the executor would wait for itself.
     */
    virtual void shutdown(bool drainQueue) = 0;
};

/**
 * @brief Fixed-size FIFO thread pool, the default executor of JobScheduler.
 * @details The constructor starts the workers. Submitted tasks go to one unbounded FIFO queue; a worker
 * pops the front task, runs it, and discards any exception that escapes it. shutdown() refuses new tasks,
 * optionally clears the queue, and joins the workers.
 *
 * @par Thread-safety
 * submit and shutdown may be called from any thread. The queue and the stop flag share one mutex; a
 * condition variable wakes the workers.
 * @par Complexity
 * submit: O(1) amortised. shutdown: O(q) to clear q queued tasks, plus the join.
 * @sa IExecutor, ThreadPoolAdapter
 */
class TK4CPP_SCHEDULER_EXPORT ThreadPoolExecutor final : public IExecutor {
public:
    /**
     * @brief Starts the worker threads.
     * @param threads Number of workers. A value of 0 is treated as 1.
     * @post `max(threads, 1)` workers are running and waiting for tasks.
     */
    explicit ThreadPoolExecutor(std::size_t threads);
    /// @brief Calls shutdown(true): queued tasks run, then the workers are joined.
    ~ThreadPoolExecutor() override;
    /// @brief Not copyable: owns threads.
    ThreadPoolExecutor(const ThreadPoolExecutor&) = delete;
    /// @brief Not assignable: owns threads.
    ThreadPoolExecutor& operator=(const ThreadPoolExecutor&) = delete;

    /**
     * @brief Queues the task for a worker (see IExecutor::submit).
     * @param task  Work to run exactly once.
     * @param label Job id; not used by this executor.
     * @details Refused, and returns false, once shutdown has begun. The queue is unbounded, so an accepted task
     * is never refused for lack of capacity. The label is not used.
     * @par Complexity
     * O(1) amortised.
     */
    [[nodiscard]] bool submit(std::function<void()> task, std::string_view label) override;
    /**
     * @brief Refuses new tasks, optionally drops the queue, and joins all workers.
     * @param drainQueue true: the workers finish every queued task. false: queued tasks are removed and
     *        destroyed without running; running tasks always finish.
     * @details Algorithm:
     * -# Under the mutex: set stop_; if drainQueue is false, clear the queue.
     * -# Wake all workers.
     * -# Join every joinable worker. A worker exits when the queue is empty and stop_ is set.
     * A second call is harmless: after the join no worker is joinable.
     * @warning Must not be called from a task of this executor: joining the calling thread throws std::system_error.
     * @par Complexity
     * O(q) for the clear, plus the wait for running tasks and for the queue when drainQueue is true.
     */
    void shutdown(bool drainQueue) override;

private:
    /**
     * @brief Body of each worker thread: pops and runs tasks until the executor is stopped and the queue is empty.
     * @par Algorithm
     * -# Wait on the condition variable until stop_ is set or the queue is non-empty.
     * -# If the queue is empty (so stop_ is set), return.
     * -# Pop the front task under the mutex, release the mutex and run the task.
     * -# Catch and discard any exception from the task, so the worker survives.
     * -# Go to 1.
     * @note Tasks keep draining after stop_ is set while the queue is non-empty, so shutdown(true) runs everything queued.
     */
    void workerLoop();

    /// Guards queue_ and stop_.
    std::mutex mutex_;
    /// Signalled on submit and on shutdown.
    std::condition_variable cv_;
    /// Pending tasks in submission order.
    std::deque<std::function<void()>> queue_;
    /// Worker threads, started by the constructor and joined by shutdown().
    std::vector<std::thread> workers_;
    /// Set by shutdown(); when true, submit refuses tasks. Guarded by mutex_.
    bool stop_{false};
};

} // namespace TK4CPP::Scheduler
