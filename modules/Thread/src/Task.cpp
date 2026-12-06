/**
 * @file Task.cpp
 * @brief Implementation of ITask: the run() algorithm, cancellation, and submission state transitions.
 * @details The algorithms are described in the ITask class documentation in Task.h. The transitions use
 *          compare-and-swap on a single atomic status, so no mutex is needed.
 */
#include "TK4CPP/ThreadPool/Task.h"

/**
 * @brief Implementation of the TK4CPP::TP namespace for tasks.
 */
namespace TK4CPP::TP {

/**
 * Helpers private to this translation unit.
 */
namespace {

/**
 * @brief Returns the what() message of a std::exception, or "Unknown exception" for any other type.
 * @details Rethrows the stored exception and catches it by type. The rethrow is not observable to the caller.
 * @param ex The exception to describe. Must not be null.
 * @return The message.
 * @note Builds a std::string, so it can allocate and can throw std::bad_alloc. run() calls it inside a try block.
 */
std::string describe(const std::exception_ptr& ex) {
    try {
        std::rethrow_exception(ex);
    }
    catch (const std::exception& e) {
        return e.what();
    }
    catch (...) {
        return "Unknown exception";
    }
}

} // namespace

/**
 * @brief Stores the name and priority, sets the creation time, and leaves the status Pending.
 */
ITask::ITask(std::string name, Priority priority)
    : _name(std::move(name))
    , _priority(priority)
    , _createdAt(std::chrono::system_clock::now())
{
}

/**
 * @brief Implements the run algorithm from the class documentation.
 * @details The first loop is a CAS loop: it repeats when another thread changed the status between the load and
 *          the exchange. The exception is captured with std::current_exception and the status is stored before any
 *          event. The elapsed time is measured with std::chrono::steady_clock.
 */
TaskStatus ITask::run(const EventBus* bus, std::size_t workerId) noexcept {
    // Not owned by a shared_ptr (direct use): events then carry a null task.
    const TaskPtr self = weak_from_this().lock();

    TaskStatus cur = _status.load(std::memory_order_acquire);
    for (;;) {
        if (cur == TaskStatus::Pending || cur == TaskStatus::Queued) {
            if (_status.compare_exchange_weak(cur, TaskStatus::Running, std::memory_order_acq_rel))
                break;
            continue;  // cur was refreshed by the failed CAS
        }
        if (cur == TaskStatus::Cancelled && bus)
            bus->emit<TaskCancelledEvent>(self, workerId);
        return cur;
    }

    _workerId.store(workerId, std::memory_order_relaxed);
    if (bus) bus->emit<TaskStartedEvent>(self, workerId);

    std::exception_ptr error;
    const auto t0 = std::chrono::steady_clock::now();
    try {
        execute();
    }
    catch (...) {
        error = std::current_exception();
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - t0);

    // Events go out last: after this point a handler may resubmit the task
    // and another worker may start it while this call is still unwinding.
    if (!error) {
        _status.store(TaskStatus::Completed, std::memory_order_release);
        if (bus) bus->emit<TaskCompletedEvent>(self, workerId, elapsed);
        return TaskStatus::Completed;
    }

    _status.store(TaskStatus::Failed, std::memory_order_release);
    try { onError(error); } catch (...) { /* the hook must not break the worker */ }
    if (bus) {
        try { bus->emit<TaskFailedEvent>(self, workerId, error, describe(error), elapsed); }
        catch (...) {}
    }
    return TaskStatus::Failed;
}

/**
 * @brief Implements the cancel algorithm: a CAS loop for Pending and Queued, then a stop request for Running.
 * @details The stop request is made after a successful CAS, so a task that has already been cancelled is not
 *          signalled twice.
 */
bool ITask::cancel() noexcept {
    TaskStatus cur = _status.load(std::memory_order_acquire);
    while (cur == TaskStatus::Pending || cur == TaskStatus::Queued) {
        if (_status.compare_exchange_weak(cur, TaskStatus::Cancelled, std::memory_order_acq_rel)) {
            _stop.request_stop();
            return true;
        }
    }
    if (cur == TaskStatus::Running) _stop.request_stop();
    return false;
}

/**
 * @brief Implements the submit transition: Pending or Failed to Queued, by CAS.
 * @details For a retry, a new std::stop_source replaces the old one after the CAS succeeds. That assignment is
 *          not synchronised with concurrent readers of the stop state (see the warning in ITask::prepareForSubmit()).
 */
std::optional<TaskStatus> ITask::prepareForSubmit() noexcept {
    TaskStatus cur = TaskStatus::Pending;
    if (_status.compare_exchange_strong(cur, TaskStatus::Queued, std::memory_order_acq_rel))
        return TaskStatus::Pending;

    if (cur == TaskStatus::Failed &&
        _status.compare_exchange_strong(cur, TaskStatus::Queued, std::memory_order_acq_rel)) {
        _stop = std::stop_source{};  // fresh token for the new attempt
        return TaskStatus::Failed;
    }
    return std::nullopt;
}

/**
 * @brief Restores @p previous after a refused push, by CAS from Queued.
 * @details If the CAS fails, the status has moved on (for example, the task was cancelled), and it is left alone.
 */
void ITask::abortSubmit(TaskStatus previous) noexcept {
    TaskStatus expected = TaskStatus::Queued;
    _status.compare_exchange_strong(expected, previous, std::memory_order_acq_rel);
}

} // namespace TK4CPP::TP
