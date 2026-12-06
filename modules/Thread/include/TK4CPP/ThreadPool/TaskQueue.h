/**
 * @file TaskQueue.h
 * @brief Thread-safe priority queue feeding the workers.
 * @details
 * Defines TaskQueue, the single queue of a ThreadPool. It is a binary max-heap of entries ordered by
 * (priority, insertion sequence), protected by one mutex, with two condition variables: one signals
 * "not empty" to consumers and one signals "not full" to blocked producers.
 */
#pragma once

#include "Export.h"
#include "Task.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

/**
 * @brief Namespace of the ThreadPool module (see the module overview in ThreadPool.h).
 */
namespace TK4CPP::TP {

/**
 * @brief Bounded or unbounded priority queue.
 * @details
 * Ordering: higher Priority first; FIFO among equal priorities. The FIFO rule is strict and is based on an
 * insertion counter (`seq`), not on timestamps, so two tasks queued at the same instant keep their
 * submission order.
 *
 * Closing: close() and closeAndDrain() reject further pushes. Tasks already queued can still be popped
 * after close(). A pop on a closed and empty queue returns PopStatus::Closed.
 *
 * Capacity: 0 means unbounded. A bounded queue rejects a push when it holds maxSize tasks, or waits
 * for room if the push is blocking.
 *
 * Thread-safety: every member function is safe to call concurrently. The queue holds shared ownership
 * of its tasks while they are queued.
 *
 * @par Algorithm (heap ordering)
 * Each entry carries key (p, s): p is the priority as int and s the insertion sequence. The heap uses the
 * comparator "a is less than b" when a.p < b.p, or when a.p == b.p and a.s > b.s. The top of the heap is
 * therefore the entry with the largest priority, and among equal priorities the one with the smallest
 * sequence, which is the next task to dequeue.
 *
 * Dequeue order, stated formally: the next task is the one whose key maximises
 * \f[ \text{key}(e) = (p_e,\; -s_e) \f]
 * under lexicographic order.
 *
 * @par Complexity
 * - push(), pop(), popFor() and tryPop(): \f$ O(\log n) \f$ where \f$ n \f$ is the number of queued tasks.
 * - size(), empty(), isClosed(): \f$ O(1) \f$ under the mutex.
 * - drain() and closeAndDrain(): \f$ O(n) \f$.
 *
 * @sa ThreadPool, ITask
 */
class TK4CPP_TP_API TaskQueue {
public:
    /**
     * @brief Outcome of push().
     * @details
     * - Ok: the task was inserted. Consumers waiting on the queue are woken.
     * - Full: the queue is bounded and holds maxSize tasks, and the push was not blocking. A blocking push
     *   waits for room instead, so it does not return Full.
     * - Closed: the queue was closed before or while the push waited.
     */
    enum class PushResult { Ok, Full, Closed };
    /**
     * @brief Outcome of pop() and popFor().
     * @details
     * - Task: a task was removed. PopResult::task is set.
     * - Timeout: popFor() waited for the whole timeout and nothing arrived. Not produced by pop().
     * - Closed: the queue is closed and empty. Pops return immediately from then on.
     */
    enum class PopStatus  { Task, Timeout, Closed };

    /**
     * @brief Result of pop()/popFor(). `task` is set only when status == Task.
     * @details The result owns the task it carries. Ownership moves to the caller.
     */
    struct PopResult {
        /// Outcome of the pop. Determines whether task is set.
        PopStatus status;
        /// The popped task on PopStatus::Task, otherwise null.
        TaskPtr   task;
    };

    /**
     * @brief Creates an open, empty queue.
     * @param maxSize Capacity in tasks. 0 means unbounded. The pool passes ThreadPoolConfig::maxQueueSize.
     * @post isClosed() == false, empty() == true, capacity() == maxSize.
     */
    explicit TaskQueue(std::size_t maxSize = 0);

    /**
     * @brief Inserts a task.
     * @details
     * When the queue is bounded and full, a non-blocking push returns Full at once. A blocking push waits on
     * the not-full condition until room appears or the queue is closed. Closing wakes blocked producers and
     * they return Closed.
     *
     * @param task Task to enqueue. Its priority is read now, and it is stored for the heap key.
     * @param block If true and the queue is full, wait for room instead of failing.
     * @return Ok, Full or Closed. On Ok the task is owned by the queue.
     * @pre task != nullptr. The priority is read through the pointer without a check, so a null task is undefined behaviour.
     * @post On Ok, size() has increased by one and the task has a sequence number greater than all earlier pushes.
     * @post On Full or Closed, the queue is unchanged and the caller still owns `task`.
     *
     * @par Algorithm
     * 1. Lock the queue mutex.
     * 2. If block and bounded, wait on not-full until (closed or size < maxSize).
     * 3. If closed, return Closed. If bounded and size >= maxSize, return Full.
     * 4. Append Entry{task, priority, nextSeq++} and sift it up (std::push_heap).
     * 5. Unlock, then notify one consumer on the not-empty condition. The notification happens after unlock.
     *
     * @par Complexity
     * \f$ O(\log n) \f$ for the heap insertion. A blocking push may wait for an arbitrary time.
     */
    PushResult push(TaskPtr task, bool block = false);

    /**
     * @brief Blocks until a task is available, or the queue is closed and empty.
     * @details A pop on a non-empty queue returns at once, even if the queue is closed. Only a closed and
     *          empty queue returns PopStatus::Closed.
     * @return PopResult with status Task (and the task) or Closed. Never Timeout.
     * @par Algorithm
     * 1. Lock the queue mutex and wait on not-empty until (queue non-empty or closed).
     * 2. If the queue is empty (so it is closed), return Closed.
     * 3. Remove the top of the heap (std::pop_heap, then move the task out and pop the vector).
     * 4. Unlock, then notify one producer on the not-full condition.
     * @par Complexity
     * \f$ O(\log n) \f$ plus the wait.
     */
    PopResult pop();

    /**
     * @brief Like pop(), but gives up after @p timeout.
     * @details Used by the worker loop to implement idle retirement. The wait is one condition wait with a
     *          predicate, so spurious wake-ups do not shorten the timeout.
     * @param timeout Maximum wait. A zero or negative duration returns at once with Timeout if the queue is empty.
     * @return Task, Timeout or Closed.
     * @par Complexity
     * \f$ O(\log n) \f$ plus the wait, at most @p timeout.
     */
    PopResult popFor(std::chrono::milliseconds timeout);

    /**
     * @brief Non-blocking pop.
     * @return The removed task, or a null TaskPtr if the queue is empty. A closed but non-empty queue still
     *         yields its tasks.
     * @par Complexity
     * \f$ O(\log n) \f$.
     * @note Not used by ThreadPool itself. It is part of the queue's public interface.
     */
    TaskPtr tryPop();

    /**
     * @brief Removes and returns every queued task, in no particular order.
     * @details The tasks are not cancelled and their status is unchanged. The caller takes ownership of them.
     *          The queue stays in its current open or closed state. Blocked producers are woken.
     * @return All tasks that were queued at the moment of the call.
     * @par Complexity
     * \f$ O(n) \f$.
     * @note Not used by ThreadPool itself. ThreadPool discards tasks with closeAndDrain() instead.
     */
    std::vector<TaskPtr> drain();

    /**
     * @brief Atomically closes the queue and removes every queued task.
     * @details The close flag and the removal happen under one lock acquisition. A producer that was blocked
     *          in push() therefore cannot slip a task in after the drain. Used by ThreadPool::shutdownNow().
     * @return The tasks that were queued. The caller must cancel and account for them.
     * @post isClosed() == true, size() == 0.
     * @par Complexity
     * \f$ O(n) \f$ for the move-out, then the notifications.
     */
    std::vector<TaskPtr> closeAndDrain();

    /**
     * @brief Rejects further pushes and wakes every waiter.
     * @details Tasks already queued can still be popped. Blocked producers return Closed. Consumers that
     *          were waiting on an empty queue return Closed at once.
     * @post isClosed() == true.
     * @note Idempotent.
     */
    void close();

    /**
     * @brief Re-enables pushes after close(). Used when a pool is restarted.
     * @details Only the closed flag is cleared. Any tasks left in the queue remain in it.
     * @post isClosed() == false.
     */
    void reopen();

    /**
     * @brief Tells whether the queue is closed.
     * @return true after close(), closeAndDrain() and before reopen().
     */
    [[nodiscard]] bool        isClosed() const;
    /**
     * @brief Returns the number of queued tasks, including cancelled tasks that have not been popped yet.
     * @return Number of entries in the heap, read under the mutex.
     */
    [[nodiscard]] std::size_t size() const;
    /**
     * @brief Tells whether no task is queued.
     * @return true if size() == 0 at the moment of the check.
     */
    [[nodiscard]] bool        empty() const;
    /**
     * @brief Returns the capacity given at construction.
     * @return The maximum size, or 0 for an unbounded queue. Read without the mutex; the value never changes.
     */
    [[nodiscard]] std::size_t capacity() const noexcept { return _maxSize; }

private:
    /**
     * @brief One element of the heap: a task together with its ordering key.
     * @details Copies of priority and seq are kept in the entry so that comparisons never dereference the task.
     */
    struct Entry {
        /// The queued task. Owned by the entry while it is in the heap.
        TaskPtr       task;
        /// Priority of the task at push time, as int. The primary heap key.
        int           priority;
        /// Insertion sequence number, unique per queue and increasing. The secondary key: smaller first.
        std::uint64_t seq;
    };
    /**
     * @brief Strict weak ordering used by std::push_heap and std::pop_heap.
     * @details Makes the heap a max-heap by (priority, -seq). See the class documentation for the rule.
     */
    struct EntryLess {
        /**
         * @brief Returns true if @p a should be dequeued after @p b.
         * @param a Left entry.
         * @param b Right entry.
         * @return a.priority < b.priority, or, when equal, a.seq > b.seq.
         */
        bool operator()(const Entry& a, const Entry& b) const noexcept {
            if (a.priority != b.priority) return a.priority < b.priority;
            return a.seq > b.seq;
        }
    };

    /**
     * @brief Removes the top of the heap and returns its task. The caller must hold _mutex and the heap must be non-empty.
     * @return The task that was at the top.
     * @pre The mutex is locked by the caller, and _heap is not empty.
     * @par Complexity
     * \f$ O(\log n) \f$.
     */
    TaskPtr takeLocked();

    /// Protects every data member below. Mutable so that const observers can lock it.
    mutable std::mutex      _mutex;
    /// Signalled when a task is pushed or the queue is closed. Waited on by pop() and popFor().
    std::condition_variable _notEmpty;
    /// Signalled when a task is popped, drained, or the queue is closed. Waited on by blocking push().
    std::condition_variable _notFull;
    /// The binary max-heap, managed with std::push_heap and std::pop_heap.
    std::vector<Entry>      _heap;
    /// Capacity. 0 means unbounded. Fixed at construction.
    std::size_t             _maxSize;
    /// Next insertion sequence number. Incremented once per successful push.
    std::uint64_t           _nextSeq = 0;
    /// True after close() or closeAndDrain() until reopen().
    bool                    _closed  = false;
};

} // namespace TK4CPP::TP
