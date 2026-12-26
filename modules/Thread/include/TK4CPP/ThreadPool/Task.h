/**
 * @file Task.h
 * @brief Task abstraction executed by the ThreadPool.
 * @details
 * Defines ITask, the base class of every unit of work, TaskPtr, the shared ownership handle used by the
 * module, and FunctionTask, a ready-made task that wraps a move-only callable.
 *
 * The header has no implementation logic of its own. The state machine, the run() algorithm and the
 * cancellation rules are implemented in src/Task.cpp and are summarised in the ITask documentation.
 */
#pragma once

#include "Events.h"
#include "Export.h"
#include "Types.h"

#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <type_traits>
#include <utility>

/**
 * @brief Namespace of the ThreadPool module (see the module overview in ThreadPool.h).
 */
namespace TK4CPP::TP {

/**
 * @brief Base class of every unit of work.
 * @details
 * Derive and implement execute(), optionally override onError(), or use FunctionTask for callables.
 *
 * Ownership: tasks are shared-owned. The pool stores a TaskPtr and keeps it alive until the task has
 * finished, been cancelled or been discarded. run() obtains the owning pointer for events through
 * `weak_from_this()`, so a task that is not owned by a std::shared_ptr can still be run directly; its
 * events then carry a null task pointer. The class is not copyable.
 *
 * Thread-safety: status(), cancel(), requestStop(), stopToken(), stopRequested() and workerId() may be
 * called from any thread at any time. A given task's execute() runs on at most one thread at a time,
 * because run() only proceeds after a successful Pending or Queued to Running compare-and-swap.
 *
 * Lifecycle state machine (TaskStatus):
 * @dot
 * digraph TaskStates {
 *   node [shape=box, style=rounded, fontname="Helvetica"];
 *   Pending   -> Queued    [label="submit(): prepareForSubmit()"];
 *   Queued    -> Running   [label="worker pops; run() CAS"];
 *   Running   -> Completed [label="execute() returns"];
 *   Running   -> Failed    [label="execute() throws"];
 *   Failed    -> Queued    [label="resubmit (retry): prepareForSubmit()"];
 *   Pending   -> Cancelled [label="cancel()"];
 *   Queued    -> Cancelled [label="cancel(); reclaimed when popped"];
 *   Queued    -> Pending   [label="abortSubmit(): first submit refused"];
 *   Queued    -> Failed    [label="abortSubmit(): retry refused"];
 *   Running   -> Running   [label="cancel(): requestStop() only"];
 * }
 * @enddot
 *
 * Completed and Cancelled are terminal: prepareForSubmit() refuses them. A Failed task may be submitted
 * again, and each new attempt gets a fresh stop token.
 *
 * @par Algorithm (lifecycle transitions)
 * 1. submit() calls prepareForSubmit(), which moves Pending or Failed to Queued by CAS.
 * 2. A worker pops the task and calls run(), which moves Pending or Queued to Running by CAS.
 * 3. execute() either returns (Completed) or throws (Failed). Events are emitted last.
 * 4. cancel() moves Pending or Queued to Cancelled. A Running task only gets its stop request.
 *
 * @invariant The status always equals one of the six TaskStatus values, and it changes only along the
 * edges of the diagram above.
 * @invariant A task is in the pool queue (or running) only while its status is Queued (or Running).
 *
 * @par References
 * - [std::enable_shared_from_this](https://en.cppreference.com/w/cpp/memory/enable_shared_from_this)
 * - [std::stop_token](https://en.cppreference.com/w/cpp/thread/stop_token)
 *
 * @sa FunctionTask, ThreadPool::submit(), TaskQueue
 */
class TK4CPP_TP_API ITask : public std::enable_shared_from_this<ITask> {
public:
    /**
     * @brief Constructs a task in the Pending state.
     * @param name Label used in events and logs. Stored by value. There is no setter.
     * @param priority Scheduling priority. Read once by TaskQueue::push() when the task is queued, and kept
     *                 for the object's lifetime through priority().
     * @post status() == TaskStatus::Pending, workerId() == 0, stopRequested() == false.
     * @post createdAt() is the system clock time at construction.
     */
    explicit ITask(std::string name = "task", Priority priority = Priority::Normal);
    /**
     * @brief Destroys the task. The destructor does not wait for execute(). It must not run while the task is running.
     * @pre No thread is inside run() for this task. A pool holds its TaskPtr until the task has finished,
     *      so a pool-managed task satisfies this.
     */
    virtual ~ITask() = default;

    /**
     * @brief Copying is forbidden: a task is identified by its address (RetryHandler and events rely on that).
     */
    ITask(const ITask&) = delete;
    /**
     * @brief Copy assignment is forbidden, for the same reason as the copy constructor.
     */
    ITask& operator=(const ITask&) = delete;

    /**
     * @brief Runs the task on the calling thread. Called by the pool workers; it can also be called directly.
     * @details
     * If the task is Pending or Queued it is executed. If it is Cancelled, the call only reports that and,
     * when a bus is given, emits TaskCancelledEvent. For Completed, Failed or Running the call leaves the
     * task untouched and returns its current status.
     *
     * Never throws: exceptions from execute() and from onError() are caught and converted to a
     * TaskFailedEvent. Exceptions escaping event handlers are swallowed by the signal primitive.
     *
     * @param bus Event destination, may be null. When null, no events are emitted.
     * @param workerId Id of the calling worker, stored in workerId() and reported in events.
     * @return Completed, Failed or Cancelled for a task that was run or found cancelled. Any other value
     *         (Running, Completed or Failed) is the current status of a task that was not runnable and was
     *         left untouched.
     * @pre The caller has a valid `this` (it is not required that the task is owned by a shared_ptr).
     * @post If the return value is Completed or Failed, status() equals the return value.
     * @post TaskCompletedEvent and TaskFailedEvent are emitted only after the terminal status has been stored.
     *
     * @par Algorithm
     * 1. Take the owning pointer `self` from weak_from_this(). It is null if the task is not shared-owned.
     * 2. Loop: if status is Pending or Queued, CAS it to Running and leave the loop. Otherwise, if status is
     *    Cancelled and a bus is given, emit TaskCancelledEvent, then return the status.
     * 3. Store workerId and, if a bus is given, emit TaskStartedEvent.
     * 4. Record t0 (steady clock), call execute() inside try/catch, and capture std::exception_ptr on throw.
     * 5. Measure elapsed = now - t0 in microseconds.
     * 6a. On success: store Completed (release), emit TaskCompletedEvent(elapsed), return Completed.
     * 6b. On failure: store Failed (release), call onError(error), emit TaskFailedEvent with the what()
     *     message (or "Unknown exception"), return Failed.
     *
     * @par Complexity
     * O(1) in the library code, plus the cost of execute() and of the handlers. The message string of a
     * failed task is built with describe() even when no handler is subscribed, because it is an argument of
     * emit(). A pool-run task therefore pays that cost on every failure.
     *
     * @par Thread safety
     * Safe to call concurrently on the same task: only one caller wins the Pending/Queued to Running CAS, and
     * the others return the status they observed.
     *
     * @sa cancel(), ThreadPool, WorkerThread::runTask()
     */
    TaskStatus run(const EventBus* bus = nullptr, std::size_t workerId = 0) noexcept;

    /**
     * @brief Cancels the task.
     * @details
     * A Pending or Queued task is moved to Cancelled and its stop token is signalled. It will never run: the
     * queue slot is reclaimed lazily when a worker pops it, and run() then reports Cancelled. A Running task
     * only gets its stop token signalled; it must poll stopRequested() to terminate early. A Completed,
     * Failed or Cancelled task is unchanged.
     *
     * Cancellation does not emit an event by itself. The pool emits TaskCancelledEvent for a cancelled task
     * when a worker pops it, or when shutdownNow() discards it from the queue.
     *
     * @return true if the task was cancelled before it started, false otherwise (including a Running task,
     *         for which only a stop request is made).
     * @post If the return value is true, status() == TaskStatus::Cancelled and stopRequested() == true.
     * @post If the task is Running, stopRequested() == true afterwards and status() is still Running.
     *
     * @par Algorithm
     * 1. Load the status. While it is Pending or Queued, CAS it to Cancelled; on success request_stop() and return true.
     * 2. If the status is Running, request_stop() and return false.
     * 3. Otherwise return false.
     *
     * @par Complexity
     * O(1) amortised; the CAS loop retries only when another thread changed the status concurrently.
     *
     * @warning A cancelled Queued task still occupies its slot in a bounded queue until a worker pops it.
     *          Its slot therefore counts against OverflowPolicy::Reject until then.
     *
     * @sa requestStop(), stopToken(), TaskCancelledEvent
     */
    bool cancel() noexcept;

    /**
     * @brief Signals cooperative cancellation to a running execute(), without changing the status.
     * @details
     * Unlike cancel(), this does not touch the status. It is what the pool uses on running tasks during
     * shutdownNow(). Calling it on a task that is not running has no effect beyond setting the stop state,
     * which the next attempt of a retry replaces.
     * @post stopRequested() == true.
     */
    void requestStop() noexcept { _stop.request_stop(); }

    /**
     * @brief Returns a stop token that becomes signalled by cancel() or requestStop().
     * @return A std::stop_token associated with the current attempt. A token obtained before a retry
     *         refers to the previous attempt's stop state and is not reset.
     * @note Poll it inside execute() (for example with `stop.stop_requested()`), or pass it to a callee.
     * @warning The stop state is replaced when a Failed task is resubmitted (see prepareForSubmit()). A token
     *          saved from an earlier attempt does not observe later cancellation.
     * @see [std::stop_token](https://en.cppreference.com/w/cpp/thread/stop_token)
     */
    [[nodiscard]] std::stop_token stopToken() const noexcept { return _stop.get_token(); }
    /**
     * @brief Tells whether cancellation has been requested for the current attempt.
     * @return true after cancel() on a running task, or after requestStop(), until a retry replaces the stop state.
     */
    [[nodiscard]] bool stopRequested() const noexcept { return _stop.stop_requested(); }

    /**
     * @brief Tells whether the task ended in the Cancelled state.
     * @return true if status() == TaskStatus::Cancelled. Note that a task cancelled while Running still reports
     *         Failed or Completed, not Cancelled, because its status is set by run().
     */
    [[nodiscard]] bool        isCancelled() const noexcept { return status() == TaskStatus::Cancelled; }
    /**
     * @brief Returns the current lifecycle state.
     * @return One of the TaskStatus values. Loaded with acquire ordering, so a reader that observes a terminal
     *         state also observes the writes that execute() made before it stored that state.
     */
    [[nodiscard]] TaskStatus  status() const noexcept { return _status.load(std::memory_order_acquire); }
    /**
     * @brief Returns the label given at construction.
     * @return Reference to the name, valid for the lifetime of the task.
     */
    [[nodiscard]] const std::string& name() const noexcept { return _name; }
    /**
     * @brief Returns the scheduling priority given at construction.
     * @return The priority used by TaskQueue to order the task.
     */
    [[nodiscard]] Priority    priority() const noexcept { return _priority; }
    /**
     * @brief Returns the wall-clock time at which the task object was constructed.
     * @return A system_clock time point. It is not updated on resubmission.
     */
    [[nodiscard]] std::chrono::system_clock::time_point createdAt() const noexcept { return _createdAt; }
    /**
     * @brief Returns the id of the worker that last started the task.
     * @return The worker id, or 0 before the first run. The id is stored when the task starts, so it is
     *         meaningful only for tasks that have run.
     */
    [[nodiscard]] std::size_t workerId() const noexcept { return _workerId.load(std::memory_order_relaxed); }

    /**
     * @brief Validates the task and arms it for queueing. Called by ThreadPool::submit() before the push.
     * @details
     * A Pending task becomes Queued. A Failed task (a retry) also becomes Queued, and its stop state is
     * replaced by a fresh std::stop_source so that the new attempt starts uncancelled. Any other status is
     * refused and nothing changes.
     *
     * @return The previous status (Pending, or Failed for a retry), or std::nullopt if the task is already
     *         Queued or Running, or ended Completed or Cancelled and is therefore not submittable.
     * @post On a non-empty result, status() == TaskStatus::Queued.
     * @post On std::nullopt, status() is unchanged.
     *
     * @warning The stop state is reassigned without synchronisation. A concurrent stopToken(), requestStop()
     *          or cancel() on the same task during a retry's resubmission is a data race. Retries are the only
     *          case in which the reassignment happens.
     *
     * @par Algorithm
     * 1. CAS Pending to Queued. On success return Pending.
     * 2. Otherwise, if the status is Failed, CAS Failed to Queued. On success replace `_stop` and return Failed.
     * 3. Otherwise return std::nullopt.
     *
     * @par Complexity
     * O(1).
     */
    std::optional<TaskStatus> prepareForSubmit() noexcept;

    /**
     * @brief Undoes prepareForSubmit() after the pool refused the task.
     * @details CAS the status from Queued back to @p previous. If the status is no longer Queued, nothing changes.
     * @param previous The value returned by the matching prepareForSubmit() call.
     * @pre prepareForSubmit() succeeded for this task and returned @p previous.
     * @post status() == previous, if it was Queued before the call.
     * @note Called only from ThreadPool::submit() on the push failure path. The stop state from a retry's
     *       prepareForSubmit() is not restored.
     */
    void abortSubmit(TaskStatus previous) noexcept;

protected:
    /**
     * @brief The work to perform. Implemented by derived classes.
     * @details Called by run() on the worker thread, with the task in the Running state. It may throw; any
     *          exception is caught by run() and converted to a TaskFailedEvent.
     * @note Poll stopRequested() or the stop token regularly if the work can be cancelled while running.
     */
    virtual void execute() = 0;

    /**
     * @brief Optional hook called after execute() has thrown, before the TaskFailedEvent is emitted.
     * @details The default does nothing. It receives the exception thrown by execute(). An exception thrown by
     *          the hook is swallowed, so the worker is not affected. The status is already Failed when the hook runs.
     */
    virtual void onError(std::exception_ptr) {}

private:
    /// Label of the task, copied from the constructor argument.
    std::string                           _name;
    /// Scheduling priority, fixed at construction.
    Priority                              _priority;
    /// Lifecycle state. Written by the transition functions with release or acq_rel ordering, read with acquire ordering.
    std::atomic<TaskStatus>               _status{ TaskStatus::Pending };
    /// Construction time of the object.
    std::chrono::system_clock::time_point _createdAt;
    /// Id of the worker that last started the task. Written by run() with relaxed ordering.
    std::atomic<std::size_t>              _workerId{ 0 };
    /// Stop state of the current attempt. Signalled by cancel() and requestStop(). Replaced on each retry by
    /// prepareForSubmit(), which is not synchronised with concurrent readers (see its warning).
    std::stop_source                      _stop;
};

/**
 * @brief Shared ownership handle used throughout the module.
 * @details The pool, the queue, the events and the observers all hold a TaskPtr. A task is destroyed
 *          when the last handle goes away.
 */
using TaskPtr = std::shared_ptr<ITask>;

/**
 * @brief Task that wraps any callable. Move-only callables are supported.
 * @details The callable is stored in FunctionTask::Func. Its return value, if any, is
 *          discarded. To obtain a result, use ThreadPool::submitWithFuture() instead.
 * @sa ThreadPool::submit(FunctionTask::Func, std::string, Priority)
 */
class TK4CPP_TP_API FunctionTask : public ITask {
public:
    /**
     * @brief Move-only type-erased callable taking no arguments and returning nothing.
     * @details Replaces std::move_only_function<void()>, which the libc++ of AppleClang and of Clang 18 and 20
     *          does not provide. Copies are deleted; the wrapped callable is destroyed with the wrapper.
     *          Calling an empty wrapper throws std::bad_function_call.
     */
    class Func {
    public:
        /// @brief Creates an empty wrapper.
        Func() noexcept = default;

        /**
         * @brief Wraps a callable.
         * @param f Callable invocable as `void()`. Moved into the wrapper, or copied when it is an lvalue
         *          of a copyable type.
         */
        template <typename F>
            requires(!std::same_as<std::remove_cvref_t<F>, Func> && std::invocable<std::remove_cvref_t<F>&>)
        Func(F&& f) : _impl(std::make_unique<Model<std::remove_cvref_t<F>>>(std::forward<F>(f))) {}

        Func(Func&&) noexcept = default;
        Func& operator=(Func&&) noexcept = default;
        Func(const Func&) = delete;
        Func& operator=(const Func&) = delete;
        ~Func() = default;

        /// @brief True if a callable is stored.
        explicit operator bool() const noexcept { return _impl != nullptr; }

        /**
         * @brief Invokes the stored callable.
         * @throws std::bad_function_call if the wrapper is empty.
         */
        void operator()() const {
            if (!_impl)
                throw std::bad_function_call();
            _impl->call();
        }

    private:
        /// Type-erasure interface.
        struct Concept {
            virtual ~Concept() = default;
            virtual void call() = 0;
        };

        /// Holds the callable of type F.
        template <typename F>
        struct Model final : Concept {
            template <typename U>
            explicit Model(U&& u) : fn(std::forward<U>(u)) {}
            void call() override { fn(); }
            F fn;
        };

        /// The stored callable. Null when the wrapper is empty.
        std::unique_ptr<Concept> _impl;
    };

    /**
     * @brief Wraps a callable in a task.
     * @param fn Callable to run. Moved into the task. It must be invocable as `void()`.
     * @param name Label used in events and logs. Default "fn_task".
     * @param priority Scheduling priority.
     * @pre fn is callable. An empty Func throws std::bad_function_call when executed,
     *      which run() turns into a TaskFailedEvent.
     */
    explicit FunctionTask(Func fn, std::string name = "fn_task", Priority priority = Priority::Normal)
        : ITask(std::move(name), priority), _fn(std::move(fn)) {}

protected:
    /**
     * @brief Invokes the wrapped callable. Exceptions propagate to run().
     */
    void execute() override { _fn(); }

private:
    /// The wrapped callable. Owned by the task and destroyed with it.
    Func _fn;
};

} // namespace TK4CPP::TP
