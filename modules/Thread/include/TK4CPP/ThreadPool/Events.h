/**
 * @file Events.h
 * @brief Event payloads and the per-pool EventBus.
 * @details
 * Every ThreadPool owns one EventBus (see ThreadPool::events()). Subscribe with EventBus::on(); keep the
 * returned Connection alive for as long as the handler must stay registered.
 *
 * Events are delivered synchronously, on the thread that caused them. Handlers must therefore be fast and
 * thread-safe, and must not block for long.
 *
 * Catalogue of events, with the thread that emits each one and the workerId it carries:
 *
 * | Event | Emitted when | Emitting thread | workerId |
 * |---|---|---|---|
 * | TaskSubmittedEvent | submit() passed validation, before the push. Also on each retry. | caller of submit() | 0 |
 * | TaskStartedEvent | run() has changed the status to Running. | worker | the worker |
 * | TaskCompletedEvent | execute() returned normally. | worker | the worker |
 * | TaskFailedEvent | execute() threw, after onError(). | worker | the worker |
 * | TaskCancelledEvent | a cancelled task was popped by a worker, or discarded by shutdownNow(). | worker, or caller of shutdown | the worker, or 0 |
 * | TaskRejectedEvent | the queue push failed in submit(). | caller of submit() | 0 |
 * | WorkerStartedEvent | loop() began. | worker | the worker |
 * | WorkerBusyEvent | a worker popped a task. | worker | the worker |
 * | WorkerIdleEvent | a worker finished a task. | worker | the worker |
 * | WorkerStoppedEvent | loop() is about to return. | worker | the worker |
 * | PoolStartedEvent | start() finished spawning. | caller of start() | 0 |
 * | PoolScaledUpEvent | a worker was added. | caller of submit(), or a retiring worker | 0 |
 * | PoolScaledDownEvent | a worker retired. | worker | 0 |
 * | PoolQueueFullEvent | a bounded queue refused a task. | caller of submit() | 0 |
 * | PoolShutdownEvent | shutdown() finished joining the workers. | caller of shutdown() | 0 |
 *
 * Submissions refused before the push (not running, invalid task) emit no event at all.
 *
 * @code
 * auto c = pool.events().on<TaskCompletedEvent>([](const TaskCompletedEvent& e) {
 *     std::cout << e.task->name() << " took " << e.elapsed.count() << " us\n";
 * });
 * @endcode
 */
#pragma once

#include "Signal.h"
#include "Types.h"

#include <chrono>
#include <cstddef>
#include <exception>
#include <memory>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

/**
 * @brief Namespace of the ThreadPool module (see the module overview in ThreadPool.h).
 */
namespace TK4CPP::TP {

/// Forward declaration. The events hold a shared pointer to a task, so only the name is needed here.
class ITask;

// ───────────────────────────── Task events ─────────────────────────────

/**
 * @brief Base of all task related events.
 * @details Carries the task and the worker involved. The task pointer is null when the task is not
 *          shared-owned (see ITask::run()).
 */
struct TaskEvent {
    /**
     * @brief Constructs the base part of a task event.
     * @param t The task. Moved into the event.
     * @param w The worker id, or 0 when no worker is involved.
     */
    TaskEvent(std::shared_ptr<ITask> t, std::size_t w) : task(std::move(t)), workerId(w) {}

    std::shared_ptr<ITask> task;      ///< The task the event refers to.
    std::size_t            workerId;  ///< Worker involved (0 when none, e.g. on submit).
};

/**
 * @brief A submit() call passed validation; the task is about to be queued.
 * @details Emitted before the push, so it precedes TaskRejectedEvent for a refused push. Emitted again for
 *          every resubmission, for example by RetryHandler. workerId is 0.
 */
struct TaskSubmittedEvent : TaskEvent { using TaskEvent::TaskEvent; };

/**
 * @brief A worker is about to run the task. The status is already Running.
 */
struct TaskStartedEvent : TaskEvent { using TaskEvent::TaskEvent; };

/**
 * @brief The task finished without throwing.
 * @details Emitted after the status has been stored as Completed. The elapsed time is measured only around execute().
 */
struct TaskCompletedEvent : TaskEvent {
    /**
     * @brief Constructs the event.
     * @param t The task.
     * @param w The worker that ran the task.
     * @param e Wall-clock time spent in execute().
     */
    TaskCompletedEvent(std::shared_ptr<ITask> t, std::size_t w, std::chrono::microseconds e)
        : TaskEvent(std::move(t), w), elapsed(e) {}

    std::chrono::microseconds elapsed;  ///< Wall-clock time spent in execute().
};

/**
 * @brief The task threw. The task is in TaskStatus::Failed and may be resubmitted.
 * @details Emitted after onError() has returned. A RetryHandler resubmits the task from inside this handler.
 */
struct TaskFailedEvent : TaskEvent {
    /**
     * @brief Constructs the event.
     * @param t The failed task.
     * @param w The worker that ran the task.
     * @param ex The exception captured by run().
     * @param msg Message of the exception, from what(), or "Unknown exception" for a non-std exception.
     * @param e Wall-clock time spent in execute() before it threw.
     */
    TaskFailedEvent(std::shared_ptr<ITask> t, std::size_t w, std::exception_ptr ex,
                    std::string msg, std::chrono::microseconds e)
        : TaskEvent(std::move(t), w), exception(std::move(ex)),
          errorMessage(std::move(msg)), elapsed(e) {}

    /// The exception that execute() threw. Rethrow it with std::rethrow_exception() to inspect its type.
    std::exception_ptr        exception;
    std::string               errorMessage;  ///< what() of the exception, or "Unknown exception".
    /// Wall-clock time spent in execute() before it threw.
    std::chrono::microseconds elapsed;
};

/**
 * @brief The task was cancelled before it started, by cancel() or by shutdownNow().
 * @details Emitted by a worker that pops a cancelled task (workerId is that worker), or by the thread calling
 *          shutdownNow() for each queued task it discards (workerId is 0).
 */
struct TaskCancelledEvent : TaskEvent { using TaskEvent::TaskEvent; };

/**
 * @brief submit() failed after TaskSubmittedEvent had been emitted.
 * @details Only the push failure path emits this event. Early refusals (not running, invalid task) do not.
 */
struct TaskRejectedEvent : TaskEvent {
    /**
     * @brief Constructs the event.
     * @param t The refused task.
     * @param r Why the push failed: QueueFull or NotRunning.
     */
    TaskRejectedEvent(std::shared_ptr<ITask> t, SubmitError r)
        : TaskEvent(std::move(t), 0), reason(r) {}

    /// Why the push failed. QueueFull for a full bounded queue, NotRunning when the queue was closed meanwhile.
    SubmitError reason;
};

// ───────────────────────────── Worker events ─────────────────────────────

/**
 * @brief Base of all worker related events.
 * @details Carries the id of the worker, which is unique within its pool.
 */
struct WorkerEvent {
    /**
     * @brief Constructs the base part of a worker event.
     * @param id The worker id.
     */
    explicit WorkerEvent(std::size_t id) : workerId(id) {}
    /// Id of the worker the event refers to.
    std::size_t workerId;
};

/**
 * @brief A worker thread was created and its loop has begun.
 */
struct WorkerStartedEvent : WorkerEvent { using WorkerEvent::WorkerEvent; };

/**
 * @brief A worker finished a task and is waiting for the next one.
 * @details Emitted after every runTask(), including runs that ended Cancelled.
 */
struct WorkerIdleEvent : WorkerEvent {
    /**
     * @brief Constructs the event.
     * @param id The worker id.
     * @param completed Tasks run so far by this worker (see WorkerThread::tasksCompleted()).
     */
    WorkerIdleEvent(std::size_t id, std::size_t completed) : WorkerEvent(id), tasksCompleted(completed) {}
    std::size_t tasksCompleted;  ///< Tasks run so far by this worker.
};

/**
 * @brief A worker picked up a task.
 * @details The idle duration covers the time from the start of the wait to the successful pop.
 */
struct WorkerBusyEvent : WorkerEvent {
    /**
     * @brief Constructs the event.
     * @param id The worker id.
     * @param idle Time the worker spent waiting for the task.
     */
    WorkerBusyEvent(std::size_t id, std::chrono::milliseconds idle) : WorkerEvent(id), idleDuration(idle) {}
    std::chrono::milliseconds idleDuration;  ///< How long the worker had been waiting.
};

/**
 * @brief A worker thread is exiting, because of an idle timeout or a pool shutdown.
 * @details Emitted once per worker, after its loop has left. For an idle timeout it is followed by
 *          PoolScaledDownEvent.
 */
struct WorkerStoppedEvent : WorkerEvent {
    /**
     * @brief Constructs the event.
     * @param id The worker id.
     * @param completed Tasks run by this worker over its lifetime.
     */
    WorkerStoppedEvent(std::size_t id, std::size_t completed) : WorkerEvent(id), tasksCompleted(completed) {}
    /// Tasks run by the worker over its lifetime. Cancelled tasks are not included.
    std::size_t tasksCompleted;
};

// ───────────────────────────── Pool events ─────────────────────────────

/**
 * @brief Base of pool events. Carries a snapshot of the pool load taken when the event was emitted.
 */
struct PoolEvent {
    /**
     * @brief Constructs the base part of a pool event.
     * @param active Workers running a task.
     * @param idle Workers waiting for a task.
     * @param queued Tasks waiting in the queue.
     */
    PoolEvent(std::size_t active, std::size_t idle, std::size_t queued)
        : activeWorkers(active), idleWorkers(idle), queuedTasks(queued) {}

    /// Workers running a task at the time of the snapshot.
    std::size_t activeWorkers;
    /// Workers waiting for a task at the time of the snapshot.
    std::size_t idleWorkers;
    /// Tasks waiting in the queue at the time of the snapshot.
    std::size_t queuedTasks;
};

/**
 * @brief start() completed: the pool is Running. Its minThreads spawn attempts have been made; some may have failed.
 */
struct PoolStartedEvent : PoolEvent { using PoolEvent::PoolEvent; };

/** @brief A worker was added because the load exceeded the idle capacity. */
struct PoolScaledUpEvent : PoolEvent {
    /**
     * @brief Constructs the event.
     * @param a Active workers at the snapshot.
     * @param i Idle workers at the snapshot.
     * @param q Queued tasks at the snapshot.
     * @param n Live workers after the spawn.
     */
    PoolScaledUpEvent(std::size_t a, std::size_t i, std::size_t q, std::size_t n)
        : PoolEvent(a, i, q), newWorkerCount(n) {}
    std::size_t newWorkerCount;  ///< Number of workers after scaling.
};

/** @brief Idle workers above minThreads were retired. */
struct PoolScaledDownEvent : PoolEvent {
    /**
     * @brief Constructs the event.
     * @param a Active workers at the snapshot.
     * @param i Idle workers at the snapshot.
     * @param q Queued tasks at the snapshot.
     * @param r Number of workers retired (always 1 for an event emitted by the pool).
     */
    PoolScaledDownEvent(std::size_t a, std::size_t i, std::size_t q, std::size_t r)
        : PoolEvent(a, i, q), removedWorkers(r) {}
    /// Number of workers this event reports as retired. The pool emits one event per retired worker, so this is 1.
    std::size_t removedWorkers;
};

/** @brief A task was rejected because the bounded queue was full. */
struct PoolQueueFullEvent : PoolEvent {
    /**
     * @brief Constructs the event.
     * @param a Active workers at the snapshot.
     * @param i Idle workers at the snapshot.
     * @param q Queued tasks at the snapshot (the queue is full).
     * @param t The task that was refused.
     */
    PoolQueueFullEvent(std::size_t a, std::size_t i, std::size_t q, std::shared_ptr<ITask> t)
        : PoolEvent(a, i, q), rejectedTask(std::move(t)) {}
    /// The task that the full queue refused.
    std::shared_ptr<ITask> rejectedTask;
};

/** @brief shutdown() completed (all workers joined). */
struct PoolShutdownEvent : PoolEvent {
    /**
     * @brief Constructs the event.
     * @param a Active workers at the snapshot.
     * @param i Idle workers at the snapshot.
     * @param q Queued tasks at the snapshot.
     * @param g Whether the shutdown was graceful.
     * @param p Tasks queued when the shutdown started.
     */
    PoolShutdownEvent(std::size_t a, std::size_t i, std::size_t q, bool g, std::size_t p)
        : PoolEvent(a, i, q), graceful(g), pendingTasks(p) {}
    bool        graceful;      ///< true: the queue was drained; false: pending tasks were cancelled.
    std::size_t pendingTasks;  ///< Tasks still queued when shutdown started.
};

// ───────────────────────────── Event bus ─────────────────────────────

/**
 * @brief Concept satisfied by every event type that the EventBus can carry.
 * @details True if E derives from TaskEvent, WorkerEvent or PoolEvent.
 * @tparam E Candidate event type.
 */
template<class E>
concept PoolEventType =
    std::is_base_of_v<TaskEvent, E> || std::is_base_of_v<WorkerEvent, E> || std::is_base_of_v<PoolEvent, E>;

/**
 * @brief Typed publish/subscribe hub, one per ThreadPool.
 * @details
 * Each event type has its own Signal inside the bus, so subscribing to one type does not affect the others.
 * Unlike a global singleton, two pools never see each other's events.
 *
 * Thread-safety: on() and emit() may be called concurrently from any threads. A subscription can be created
 * or destroyed from inside a handler.
 *
 * Cost of an emission with no subscriber: emit() checks the signal's listener count (one atomic load) and
 * returns. The event object is not constructed. The arguments are still evaluated by the caller, which
 * matters for expressions such as describe(error) in ITask::run().
 *
 * @sa Signal, Connection, PoolEventType
 */
class EventBus {
public:
    /**
     * @brief Subscribes a callable to events of type @p E.
     * @details The callable is stored in the signal for E. The subscription lasts until the returned Connection
     *          is destroyed or disconnected, unless Connection::release() is called on it.
     * @tparam E Event type.
     * @tparam F Callable type.
     * @param handler Callable invocable as `void(const E&)`. Moved into the signal.
     * @return A Connection. Discarding it immediately removes the subscription; the [[nodiscard]] attribute warns about that.
     * @note The handler may run on any worker thread and concurrently with other handlers. It must be thread-safe.
     */
    template<PoolEventType E, class F>
    [[nodiscard]] Connection on(F&& handler) {
        return signal<E>().connect(std::forward<F>(handler));
    }

    /**
     * @brief Subscribes a non-const member function of @p object to events of type @p E.
     * @details Wraps the call in a lambda that holds a reference to @p object. The object must outlive the Connection.
     * @tparam C Class type of the object.
     * @tparam E Event type.
     * @param object The object to call. Captured by reference.
     * @param method Member function pointer, `void (C::*)(const E&)`.
     * @return A Connection for the subscription.
     * @warning Destroying @p object while the connection is alive and events are being emitted is undefined behaviour.
     *          Destroy the Connection (or the owner of both) first.
     */
    template<class C, PoolEventType E>
    [[nodiscard]] Connection on(C& object, void (C::*method)(const E&)) {
        return signal<E>().connect([&object, method](const E& e) { (object.*method)(e); });
    }

    /**
     * @brief Overload of the member function subscription for a const member function.
     * @details Same semantics as the non-const overload above.
     * @tparam C Class type of the object.
     * @tparam E Event type.
     * @param object The object to call. Captured by reference.
     * @param method Member function pointer, `void (C::*)(const E&) const`.
     * @return A Connection for the subscription.
     */
    template<class C, PoolEventType E>
    [[nodiscard]] Connection on(C& object, void (C::*method)(const E&) const) {
        return signal<E>().connect([&object, method](const E& e) { (object.*method)(e); });
    }

    /**
     * @brief Tells whether somebody listens to events of type @p E.
     * @details Cheap and lock-free. The answer may be stale by the time the caller acts on it.
     * @tparam E Event type.
     * @return true if at least one handler is connected for E.
     */
    template<PoolEventType E>
    [[nodiscard]] bool hasListeners() const noexcept { return signal<E>().hasListeners(); }

    /**
     * @brief Builds an @p E from @p args and delivers it to every subscriber.
     * @details Nothing is constructed when nobody is subscribed. Otherwise the event is built once on the stack
     *          and passed by const reference to each handler, in subscription order.
     * @tparam E Event type.
     * @tparam Args Constructor argument types of E.
     * @param args Arguments forwarded to the constructor of E.
     * @par Complexity
     * \f$ O(s) \f$ for \f$ s \f$ subscribers, plus one event construction.
     */
    template<PoolEventType E, class... Args>
    void emit(Args&&... args) const {
        const auto& s = signal<E>();
        if (!s.hasListeners()) return;
        const E event(std::forward<Args>(args)...);
        s.emit(event);
    }

private:
    /**
     * @brief Returns the signal for event type @p E.
     * @tparam E Event type. Must be one of the types in _signals.
     * @return Reference to the signal. Found at compile time by std::get on the tuple.
     */
    template<class E> Signal<E>& signal() { return std::get<Signal<E>>(_signals); }
    /**
     * @brief Const overload of signal().
     * @tparam E Event type.
     * @return Const reference to the signal.
     */
    template<class E> const Signal<E>& signal() const { return std::get<Signal<E>>(_signals); }

    /**
     * One Signal per event type. The tuple is fixed at compile time, so there is no runtime lookup by type.
     * Adding an event type requires adding a Signal for it here.
     */
    std::tuple<
        Signal<TaskSubmittedEvent>, Signal<TaskStartedEvent>, Signal<TaskCompletedEvent>,
        Signal<TaskFailedEvent>, Signal<TaskCancelledEvent>, Signal<TaskRejectedEvent>,
        Signal<WorkerStartedEvent>, Signal<WorkerIdleEvent>, Signal<WorkerBusyEvent>,
        Signal<WorkerStoppedEvent>,
        Signal<PoolStartedEvent>, Signal<PoolScaledUpEvent>, Signal<PoolScaledDownEvent>,
        Signal<PoolQueueFullEvent>, Signal<PoolShutdownEvent>
    > _signals;
};

} // namespace TK4CPP::TP
