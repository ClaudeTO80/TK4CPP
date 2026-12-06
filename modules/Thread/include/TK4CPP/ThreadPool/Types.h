/**
 * @file Types.h
 * @brief Small value types shared by the whole ThreadPool module.
 * @details
 * Contains the enumerations used by tasks, by submission and by the queue, and two constexpr
 * functions that turn the enumerations into human readable strings for logs. Nothing here allocates,
 * and nothing here depends on the other headers of the module, so this header can be included on its own.
 */
#pragma once

#include <cstdint>

/**
 * @brief Namespace of the ThreadPool module (see the module overview in ThreadPool.h).
 */
namespace TK4CPP::TP {

/**
 * @brief Scheduling priority of a task. Higher values are dequeued first.
 * @details
 * The underlying type is int, and the numeric values are the keys used by TaskQueue. Values other than
 * the three named enumerators can be produced by a cast; they are accepted and ordered by their numeric value.
 */
enum class Priority : int {
    /// Lowest priority. Dequeued after Normal and High tasks.
    Low    = 0,
    /// Default priority.
    Normal = 5,
    /// Highest named priority. Dequeued before Normal and Low tasks that are waiting.
    High   = 10
};

/**
 * @brief Lifecycle state of a task.
 * @details
 * Legal transitions are enforced by ITask (see ITask::prepareForSubmit(), ITask::run(), ITask::cancel()
 * and ITask::abortSubmit()). The complete state diagram is in the ITask documentation.
 *
 * Terminal states are Completed and Cancelled. A Failed task is not terminal: it can be submitted again,
 * which is what RetryHandler does.
 */
enum class TaskStatus : std::uint8_t {
    Pending,    ///< Created, not yet submitted.
    Queued,     ///< Accepted by a pool (or re-armed for a retry), waiting for a worker.
    Running,    ///< Currently executing on a worker.
    Completed,  ///< execute() returned normally.
    Cancelled,  ///< Cancelled before it started.
    Failed      ///< execute() threw.
};

/**
 * @brief Reason why ThreadPool::submit() refused a task.
 * @details
 * The reason is returned in the std::expected error channel of ThreadPool::submit(). Refusals reported
 * through the event bus (TaskRejectedEvent) carry the same values. A refusal by NotRunning or InvalidTask
 * at the entry of submit() produces no event at all.
 */
enum class SubmitError : std::uint8_t {
    NotRunning,  ///< The pool is not started, or is shutting down.
    QueueFull,   ///< The bounded queue is full (OverflowPolicy::Reject).
    InvalidTask  ///< Null task, or a task that is already queued/running/finished.
};

/**
 * @brief What submit() does when the bounded queue is full.
 * @details
 * Only meaningful when ThreadPoolConfig::maxQueueSize is greater than 0. With an unbounded queue the
 * policy is never consulted.
 */
enum class OverflowPolicy : std::uint8_t {
    Reject,  ///< Fail immediately with SubmitError::QueueFull.
    Block    ///< Wait for room. Falls back to Reject when called from a pool worker.
};

/**
 * @brief Returns the name of a TaskStatus value.
 * @param s Status to name.
 * @return A static string literal ("Pending", "Queued", "Running", "Completed", "Cancelled" or "Failed");
 *         "Unknown" for an out-of-range value. The pointer never needs to be freed.
 * @note Constexpr and noexcept, so it can be used in static_assert and in log formatting without allocation.
 */
[[nodiscard]] constexpr const char* toString(TaskStatus s) noexcept {
    switch (s) {
    case TaskStatus::Pending:   return "Pending";
    case TaskStatus::Queued:    return "Queued";
    case TaskStatus::Running:   return "Running";
    case TaskStatus::Completed: return "Completed";
    case TaskStatus::Cancelled: return "Cancelled";
    case TaskStatus::Failed:    return "Failed";
    }
    return "Unknown";
}

/**
 * @brief Returns a short human readable description of a SubmitError.
 * @param e Error to describe.
 * @return A static string literal ("pool not running", "queue full", "invalid task"); "unknown" for an
 *         out-of-range value.
 */
[[nodiscard]] constexpr const char* toString(SubmitError e) noexcept {
    switch (e) {
    case SubmitError::NotRunning:  return "pool not running";
    case SubmitError::QueueFull:   return "queue full";
    case SubmitError::InvalidTask: return "invalid task";
    }
    return "unknown";
}

} // namespace TK4CPP::TP
