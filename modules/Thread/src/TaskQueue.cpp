/**
 * @file TaskQueue.cpp
 * @brief Implementation of TaskQueue: heap maintenance under one mutex, with two condition variables.
 * @details The heap is kept with std::push_heap and std::pop_heap over a std::vector. The algorithm is
 *          described in the TaskQueue class documentation in TaskQueue.h.
 */
#include "TK4CPP/ThreadPool/TaskQueue.h"

#include <algorithm>

/**
 * @brief Implementation of the TK4CPP::TP namespace for the queue.
 */
namespace TK4CPP::TP {

/**
 * @brief Initialises the capacity. The queue starts open and empty.
 */
TaskQueue::TaskQueue(std::size_t maxSize) : _maxSize(maxSize) {}

/**
 * @brief Inserts @p task into the heap, waiting for room first when @p block is set.
 * @details Reads the priority from the task before the move, then sifts the new entry up. The notification of a
 *          consumer is done after the mutex is released. Entries that are equal in priority are ordered by the
 *          sequence counter, which is strictly increasing per queue.
 */
TaskQueue::PushResult TaskQueue::push(TaskPtr task, bool block) {
    {
        std::unique_lock lk(_mutex);
        if (block && _maxSize > 0)
            _notFull.wait(lk, [&] { return _closed || _heap.size() < _maxSize; });

        if (_closed) return PushResult::Closed;
        if (_maxSize > 0 && _heap.size() >= _maxSize) return PushResult::Full;

        const int prio = static_cast<int>(task->priority());
        _heap.push_back(Entry{ std::move(task), prio, _nextSeq++ });
        std::push_heap(_heap.begin(), _heap.end(), EntryLess{});
    }
    _notEmpty.notify_one();
    return PushResult::Ok;
}

/**
 * @brief Pops the heap top and moves its task out. Requires the mutex to be held and the heap to be non-empty.
 * @details std::pop_heap moves the top to the back. The task is moved out of the back element before the
 *          element is removed.
 */
TaskPtr TaskQueue::takeLocked() {
    std::pop_heap(_heap.begin(), _heap.end(), EntryLess{});
    TaskPtr t = std::move(_heap.back().task);
    _heap.pop_back();
    return t;
}

/**
 * @brief Waits for a task or for closure, then pops the top.
 * @details The wait predicate is (heap non-empty or closed). Producers are notified after the mutex is released.
 */
TaskQueue::PopResult TaskQueue::pop() {
    TaskPtr t;
    {
        std::unique_lock lk(_mutex);
        _notEmpty.wait(lk, [&] { return !_heap.empty() || _closed; });
        if (_heap.empty()) return { PopStatus::Closed, nullptr };  // closed and drained
        t = takeLocked();
    }
    _notFull.notify_one();
    return { PopStatus::Task, std::move(t) };
}

/**
 * @brief Waits with a timeout, then pops the top if one exists.
 * @details A wait_for with a predicate. On timeout the function returns Timeout without touching the heap.
 */
TaskQueue::PopResult TaskQueue::popFor(std::chrono::milliseconds timeout) {
    TaskPtr t;
    {
        std::unique_lock lk(_mutex);
        if (!_notEmpty.wait_for(lk, timeout, [&] { return !_heap.empty() || _closed; }))
            return { PopStatus::Timeout, nullptr };
        if (_heap.empty()) return { PopStatus::Closed, nullptr };
        t = takeLocked();
    }
    _notFull.notify_one();
    return { PopStatus::Task, std::move(t) };
}

/**
 * @brief Pops the top under the mutex, or returns null if the heap is empty.
 */
TaskPtr TaskQueue::tryPop() {
    TaskPtr t;
    {
        std::lock_guard lk(_mutex);
        if (_heap.empty()) return nullptr;
        t = takeLocked();
    }
    _notFull.notify_one();
    return t;
}

/**
 * @brief Moves every task out of the heap under the mutex, then wakes blocked producers.
 * @details The heap is cleared in the same critical section. The tasks are returned in the heap's storage order,
 *          which is not priority order.
 */
std::vector<TaskPtr> TaskQueue::drain() {
    std::vector<TaskPtr> out;
    {
        std::lock_guard lk(_mutex);
        out.reserve(_heap.size());
        for (auto& e : _heap) out.push_back(std::move(e.task));
        _heap.clear();
    }
    _notFull.notify_all();
    return out;
}

/**
 * @brief Sets the closed flag and drains the heap in one critical section, then wakes all waiters.
 * @details Setting the flag under the same lock as the removal is what prevents a blocked producer from
 *          inserting after the drain.
 */
std::vector<TaskPtr> TaskQueue::closeAndDrain() {
    std::vector<TaskPtr> out;
    {
        std::lock_guard lk(_mutex);
        _closed = true;  // set under the same lock: a blocked producer cannot slip in after the drain
        out.reserve(_heap.size());
        for (auto& e : _heap) out.push_back(std::move(e.task));
        _heap.clear();
    }
    _notEmpty.notify_all();
    _notFull.notify_all();
    return out;
}

/**
 * @brief Sets the closed flag under the mutex, then wakes all waiters on both condition variables.
 */
void TaskQueue::close() {
    {
        std::lock_guard lk(_mutex);
        _closed = true;
    }
    _notEmpty.notify_all();
    _notFull.notify_all();
}

/**
 * @brief Clears the closed flag under the mutex. Does not notify: while the queue is closed, pop() returns at once and blocked pushes return Closed, so no thread waits on the flag.
 */
void TaskQueue::reopen() {
    std::lock_guard lk(_mutex);
    _closed = false;
}

/**
 * @brief Reads the closed flag under the mutex.
 */
bool TaskQueue::isClosed() const {
    std::lock_guard lk(_mutex);
    return _closed;
}

/**
 * @brief Reads the heap size under the mutex.
 */
std::size_t TaskQueue::size() const {
    std::lock_guard lk(_mutex);
    return _heap.size();
}

/**
 * @brief Reads whether the heap is empty, under the mutex.
 */
bool TaskQueue::empty() const {
    std::lock_guard lk(_mutex);
    return _heap.empty();
}

} // namespace TK4CPP::TP
