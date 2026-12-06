/**
 * @file Observers.h
 * @brief Ready-made observers: MetricsCollector, RetryHandler, FileLogger.
 * @details
 * All observers subscribe to a pool's EventBus in their constructor and unsubscribe in their destructor (the
 * Connection objects are members, so their destructors disconnect the handlers). They may be destroyed while
 * the pool is running. Destruction waits for handlers that are in flight on other threads (Connection
 * semantics, see Signal.h).
 *
 * Lifetime: RetryHandler keeps a reference to its pool, so the pool must outlive it. MetricsCollector,
 * PoolLogger and FileLogger keep no reference to the pool. Their Connections become no-ops if the pool is
 * destroyed first.
 *
 * Destroying an observer from inside one of its own handlers is not supported: the members are destroyed
 * while that handler is still running.
 *
 * Observers are not copyable.
 */
#pragma once

#include "Export.h"
#include "PoolLogger.h"
#include "ThreadPool.h"

#include <chrono>
#include <cstddef>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * @brief Namespace of the ThreadPool module (see the module overview in ThreadPool.h).
 */
namespace TK4CPP::TP {

/**
 * @brief Aggregates task and worker statistics of one pool.
 * @details
 * The collector is driven entirely by events:
 * - TaskSubmittedEvent: increments totalSubmitted (including resubmissions).
 * - TaskRejectedEvent: decrements totalSubmitted and increments totalRejected.
 * - TaskCompletedEvent: increments totalCompleted and updates the execution-time sums.
 * - TaskFailedEvent and TaskCancelledEvent: increment totalFailed and totalCancelled.
 * - WorkerStartedEvent and WorkerStoppedEvent: track the number of alive workers and the peak.
 *
 * The counters start at zero when the collector is constructed. Events emitted before that are not seen.
 *
 * Thread-safety: every counter is updated under one mutex, and getMetrics() copies the values under the same mutex.
 *
 * @invariant For a collector that was constructed before the first submission, at quiescence
 * \f[ \texttt{totalSubmitted} = \texttt{totalCompleted} + \texttt{totalFailed} + \texttt{totalCancelled}, \f]
 * since every accepted run ends in exactly one of the three outcomes. The invariant is broken for a
 * collector created while submissions were in progress (see the warning in this class documentation).
 *
 * @warning totalSubmitted is unsigned and is decremented on each TaskRejectedEvent. If a collector is
 *          constructed while a submit() is in progress, the rejection is seen without its submission, and
 *          totalSubmitted wraps around. Construct collectors before submitting work.
 *
 * @sa Metrics, ThreadPool::stats()
 */
class TK4CPP_TP_API MetricsCollector {
public:
    /**
     * @brief Snapshot of the collected numbers.
     * @details Plain values. Copies are independent of the collector. The average and maximum are over completed tasks only.
     */
    struct Metrics {
        std::size_t totalSubmitted = 0;  ///< Tasks accepted into the queue.
        /// Tasks that completed normally, counted by TaskCompletedEvent.
        std::size_t totalCompleted = 0;
        /// Runs that ended with an exception, counted by TaskFailedEvent. A retried task is counted once per failure.
        std::size_t totalFailed    = 0;
        /// Cancelled tasks reported by TaskCancelledEvent, from workers and from immediate shutdown.
        std::size_t totalCancelled = 0;
        std::size_t totalRejected  = 0;  ///< submit() refused (queue full or pool stopping).
        std::size_t peakWorkers    = 0;  ///< Highest number of simultaneously alive workers.
        std::chrono::microseconds totalExecutionTime{ 0 };  ///< Sum over completed tasks.
        std::chrono::microseconds avgExecutionTime{ 0 };    ///< Mean over completed tasks.
        std::chrono::microseconds maxExecutionTime{ 0 };    ///< Longest completed task.
    };

    /**
     * @brief Subscribes to the pool's events. Counters start at zero.
     * @param pool Pool to watch. The collector does not keep a reference to it.
     * @post Seven handlers are connected to the pool's bus, and are disconnected by the destructor.
     */
    explicit MetricsCollector(ThreadPool& pool);
    /**
     * @brief Disconnects every handler. Waits for handlers that are running on other threads.
     */
    ~MetricsCollector() = default;

    /**
     * @brief Copying is forbidden: the handlers capture `this`.
     */
    MetricsCollector(const MetricsCollector&) = delete;
    /**
     * @brief Copy assignment is forbidden, for the same reason.
     */
    MetricsCollector& operator=(const MetricsCollector&) = delete;

    /**
     * @brief Returns a thread-safe copy of the current numbers.
     * @return The Metrics value, copied under the collector's mutex.
     */
    [[nodiscard]] Metrics getMetrics() const;

    /**
     * @brief Zeroes the counters. peakWorkers restarts from the current number of alive workers.
     * @post totalSubmitted == totalCompleted == totalFailed == totalCancelled == totalRejected == 0.
     * @post peakWorkers == the number of workers alive at the time of the call.
     */
    void reset();

private:
    /// Protects _m and _aliveWorkers.
    mutable std::mutex      _mutex;
    /// The collected values.
    Metrics                 _m;
    /// Workers alive, from WorkerStartedEvent and WorkerStoppedEvent. Floor-clamped at zero on stop.
    std::size_t             _aliveWorkers = 0;
    /// The eight subscriptions. Declared last, so the destructor disconnects the handlers before the mutex and the
    /// counters are destroyed.
    std::vector<Connection> _connections;  // last: disconnected first
};

/**
 * @brief Resubmits failed tasks up to a fixed number of times.
 * @details
 * A task is identified by its address. The handler keeps, per task, the number of retries made in the current
 * failure sequence. Resubmission happens on the worker that observed the failure, from inside the
 * TaskFailedEvent handler, and uses the pool's normal submit() path. It is therefore subject to the queue limit.
 *
 * If the pool refuses the resubmission, the task stays Failed and the handler forgets it. Such a refusal is
 * counted in neither retriesPerformed() nor retriesExhausted().
 *
 * The sequence for a task that keeps failing is:
 * \f[ \text{attempts} = 1 + R \quad\text{at most, with } R = \texttt{maxRetries}, \f]
 * that is, the first run plus up to R resubmissions; the failure after the R-th retry is counted as exhausted.
 *
 * @par Algorithm (failure)
 * 1. On TaskFailedEvent, look up the task's attempt count. If it is at least maxRetries, erase the entry,
 *    increment the exhausted counter, and return.
 * 2. Otherwise increment the attempt count, under the mutex.
 * 3. Outside the mutex, call pool.submit(task). On success increment the performed counter. On refusal,
 *    under the mutex, erase the entry.
 *
 * @par Algorithm (settle)
 * On TaskCompletedEvent or TaskCancelledEvent, erase the task's entry. A successful retry therefore leaves no state behind.
 *
 * @par Complexity
 * Expected \f$ O(1) \f$ per event (hash map). The retry itself costs one submit().
 *
 * @warning With maxRetries == 0, every failure is counted as exhausted, and no retry is attempted.
 * @warning Retries are refused once the pool stops being Running (during shutdown). Such refusals are not counted.
 *
 * @sa ITask::onError(), ThreadPool::waitForAll()
 */
class TK4CPP_TP_API RetryHandler {
public:
    /**
     * @brief Subscribes to the pool's failure and settlement events.
     * @param pool Pool to watch and to resubmit into. Must outlive the handler, which keeps a reference to it.
     * @param maxRetries Retries per task after the first failure. 0 disables retrying. Default 3.
     * @post Three handlers are connected: TaskFailedEvent, TaskCompletedEvent and TaskCancelledEvent.
     */
    explicit RetryHandler(ThreadPool& pool, std::size_t maxRetries = 3);
    /**
     * @brief Disconnects every handler. Waits for handlers that are running on other threads.
     */
    ~RetryHandler() = default;

    /**
     * @brief Copying is forbidden: the handlers capture `this`.
     */
    RetryHandler(const RetryHandler&) = delete;
    /**
     * @brief Copy assignment is forbidden, for the same reason.
     */
    RetryHandler& operator=(const RetryHandler&) = delete;

    /**
     * @brief Returns the number of resubmissions that the pool accepted.
     * @return Count, read under the mutex.
     */
    [[nodiscard]] std::size_t retriesPerformed() const;
    /**
     * @brief Returns the number of failures for which no retry was left.
     * @return Count, read under the mutex. Includes every failure when maxRetries is 0.
     */
    [[nodiscard]] std::size_t retriesExhausted() const;

private:
    /**
     * @brief Handles TaskFailedEvent: decides whether to resubmit the task.
     * @details See the class documentation for the algorithm. The attempt count is updated under the mutex, and
     *          the resubmission is done after the mutex is released, because submit() emits events and may take
     *          other locks.
     * @param e The failure event. Ignored if e.task is null.
     */
    void onFailed(const TaskFailedEvent& e);
    /**
     * @brief Forgets the attempt count of a task that completed or was cancelled.
     * @details Used for both TaskCompletedEvent and TaskCancelledEvent. Ignored if e.task is null.
     * @param e The settlement event.
     */
    void onSettled(const TaskEvent& e);

    /// The pool to watch and to resubmit into.
    ThreadPool&                                  _pool;
    /// Retries per failure sequence, fixed at construction.
    const std::size_t                            _maxRetries;
    /// Protects _attempts, _performed and _exhausted.
    mutable std::mutex                           _mutex;
    /// Retries made so far, keyed by task address. Entries exist only while a failure sequence is in progress.
    std::unordered_map<const ITask*, std::size_t> _attempts;
    /// Resubmissions accepted by the pool.
    std::size_t                                  _performed = 0;
    /// Failures for which the retry budget was spent.
    std::size_t                                  _exhausted = 0;
    /// The three subscriptions. Declared last, so they are disconnected first on destruction.
    std::vector<Connection>                      _connections;
};

/**
 * @brief Appends timestamped pool events to a text file.
 * @details Opens the file in append mode and owns the stream. Events are formatted by a PoolLogger that
 *          writes both informational and error lines to that file, with a local time prefix.
 *
 * Each line is flushed as it is written, so a crash loses at most the line being written. Lines from
 * different threads do not interleave, because the underlying PoolLogger serialises its writes.
 *
 * @sa PoolLogger, LogCategory
 */
class TK4CPP_TP_API FileLogger {
public:
    /**
     * @brief Opens the log file and starts logging the pool's events.
     * @param pool Pool to watch. The logger does not keep a reference to it.
     * @param filename File opened in append mode. Created if it does not exist.
     * @param categories Event groups to record. Default: tasks and pool events, not worker events.
     * @throws std::runtime_error if the file cannot be opened.
     * @post The file is open, and the PoolLogger is subscribed.
     */
    FileLogger(ThreadPool& pool, const std::string& filename,
               LogCategory categories = LogCategory::Tasks | LogCategory::Pool);
    /**
     * @brief Disconnects the logger first, then closes the file.
     * @details The member order guarantees that the file is still open while the logger's handlers are
     *          disconnected, so no handler writes to a closed stream.
     */
    ~FileLogger();

    /**
     * @brief Copying is forbidden: the logger owns a stream and handlers that capture `this`.
     */
    FileLogger(const FileLogger&) = delete;
    /**
     * @brief Copy assignment is forbidden, for the same reason.
     */
    FileLogger& operator=(const FileLogger&) = delete;

private:
    /// The file stream. Declared before _logger, so it is destroyed after the logger.
    std::ofstream _file;    // must outlive _logger
    /// The formatter and subscriber. Destroyed before _file.
    PoolLogger    _logger;
};

} // namespace TK4CPP::TP
