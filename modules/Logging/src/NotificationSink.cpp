/**
 * @file NotificationSink.cpp
 * @brief Implementation of the observer hub (detail::NotificationSink).
 * @details The subscription list is copy-on-write: writers copy a snapshot under a mutex and publish
 *          the copy, while dispatch reads the current snapshot and runs callbacks with no lock held.
 *          Recursion is prevented with a thread-local flag set for the duration of a dispatch.
 */

#include "NotificationSink.h"

#include <optional>
#include <string_view>

#include "spdlog/details/log_msg.h"

namespace TK4CPP::Logging::detail {

/**
 * @brief Internal helpers of the hub: the dispatch flag, its guard and the exception-safe call.
 */
namespace {

/**
 * @brief True while the current thread runs an observer callback.
 * @details Thread-local, so each thread has its own recursion guard. In asynchronous mode the worker
 *          thread has its own flag, and a record queued by a callback is delivered outside the flag.
 */
thread_local bool t_dispatching = false;

/**
 * @brief Sets t_dispatching for the lifetime of the object.
 * @details Clears the flag in its destructor, so the flag is reset on every exit path.
 */
struct DispatchGuard {
    /**
     * @brief Sets the thread's dispatch flag.
     */
    DispatchGuard() noexcept { t_dispatching = true; }
    /**
     * @brief Clears the thread's dispatch flag.
     */
    ~DispatchGuard() { t_dispatching = false; }
};

/**
 * @brief Calls a handler with an argument, discarding any exception it throws.
 * @tparam Handler Callable type of the handler.
 * @tparam Arg     Type of the argument, passed by const reference.
 * @param handler  Callable to invoke. An empty handler is skipped.
 * @param arg      Argument to pass.
 * @details The function is `noexcept`: a faulty observer cannot disturb the logging call or the other observers.
 */
template <class Handler, class Arg>
void safeInvoke(const Handler& handler, const Arg& arg) noexcept {
    try {
        if (handler) handler(arg);
    } catch (...) {
    }
}

} // namespace

/**
 * @brief Returns the current snapshot.
 * @return A shared pointer to the immutable snapshot. The pointer keeps the snapshot alive for the caller.
 * @details Takes `_mutex` for the copy of the pointer only, so the lock is not held during dispatch.
 */
std::shared_ptr<const NotificationSink::Snapshot> NotificationSink::snapshot() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _snap;
}

/**
 * @brief Adds a log subscription (copy-on-write).
 * @details Steps: copy the current snapshot; assign the next id; append the entry; publish the copy;
 *          increment `_count`. All of this happens under `_mutex`.
 * @par Complexity
 * O(S) for S current subscriptions, because the snapshot is copied.
 */
SubscriptionId NotificationSink::addLog(LogHandler handler, Level minLevel, std::string loggerFilter) {
    std::lock_guard<std::mutex> lock(_mutex);
    auto next = std::make_shared<Snapshot>(*_snap);
    const SubscriptionId id = _nextId++;
    next->logs.push_back({id, std::move(handler), minLevel, std::move(loggerFilter)});
    _snap = std::move(next);
    _count.fetch_add(1, std::memory_order_relaxed);
    return id;
}

/**
 * @brief Adds a lifecycle subscription (copy-on-write).
 * @details Same steps as addLog().
 * @par Complexity
 * O(S) for S current subscriptions.
 */
SubscriptionId NotificationSink::addSystem(SystemHandler handler) {
    std::lock_guard<std::mutex> lock(_mutex);
    auto next = std::make_shared<Snapshot>(*_snap);
    const SubscriptionId id = _nextId++;
    next->systems.push_back({id, std::move(handler)});
    _snap = std::move(next);
    _count.fetch_add(1, std::memory_order_relaxed);
    return id;
}

/**
 * @brief Removes a subscription (copy-on-write).
 * @details Under `_mutex`: copy the snapshot, erase the entries with the id from both lists, and return
 *          false if nothing was erased. Otherwise publish the copy and decrement `_count` by the number erased.
 *          A dispatch in progress keeps the old snapshot and is not affected.
 * @par Complexity
 * O(S).
 */
bool NotificationSink::remove(SubscriptionId id) noexcept {
    std::lock_guard<std::mutex> lock(_mutex);
    auto next = std::make_shared<Snapshot>(*_snap);
    const auto logs = std::erase_if(next->logs, [id](const LogEntry& e) { return e.id == id; });
    const auto sys  = std::erase_if(next->systems, [id](const SystemEntry& e) { return e.id == id; });
    if (logs + sys == 0) return false;
    _snap = std::move(next);
    _count.fetch_sub(logs + sys, std::memory_order_relaxed);
    return true;
}

/**
 * @brief Delivers a hand-made log notification to the matching log callbacks.
 * @details Returns at once when there are no subscribers or the thread is already dispatching.
 *          Otherwise takes the snapshot, sets the dispatch flag, and invokes each log entry whose
 *          minimum level and name filter accept the record. The record is passed as it is: no copy.
 * @par Complexity
 * O(S) for S log subscriptions.
 */
void NotificationSink::dispatch(const LogNotification& n) {
    if (!hasSubscribers() || t_dispatching) return;
    const auto snap = snapshot();
    DispatchGuard guard;
    for (const auto& e : snap->logs) {
        if (n.level() < e.minLevel) continue;
        if (!e.filter.empty() && e.filter != n.loggerName()) continue;
        safeInvoke(e.handler, n);
    }
}

/**
 * @brief Delivers a lifecycle notification to every system callback, in subscription order.
 * @details Same guards as the log overload, with no filter.
 * @par Complexity
 * O(S) for S system subscriptions.
 */
void NotificationSink::dispatch(const LogSystemNotification& n) {
    if (!hasSubscribers() || t_dispatching) return;
    const auto snap = snapshot();
    DispatchGuard guard;
    for (const auto& e : snap->systems) safeInvoke(e.handler, n);
}

/**
 * @brief spdlog entry point: converts a record and delivers it to the matching log callbacks.
 * @details
 * @par Algorithm
 * -# If there are no subscribers, or this thread is already dispatching, return. This is the fast path,
 *    and it allocates nothing.
 * -# Take the current snapshot.
 * -# Convert the spdlog level to Level with fromSpdLevel(), and view the logger name.
 * -# Enter the dispatch scope (set the thread flag).
 * -# For each log entry in order:
 *    - skip it if the record's level is below the entry's minimum level;
 *    - skip it if the entry has a filter and the filter differs from the logger name;
 *    - otherwise, on the first accepting entry only, build one LogNotification from the record:
 *      the logger name, the message payload, the file, the line, the function and the time;
 *    - invoke the callback through safeInvoke().
 * -# Leave the scope, which clears the thread flag.
 * @par Complexity
 * O(S) comparisons per record for S log subscriptions. One copy of the message and location, which is
 * O(|m|) in the message length, is made only when at least one entry accepts the record.
 * @note Records logged from inside a callback on the same thread are not delivered to callbacks again
 *       in synchronous mode. In asynchronous mode they are queued and delivered later, on the worker
 *       thread, where the flag is clear (see LogObserver).
 */
void NotificationSink::log(const spdlog::details::log_msg& msg) {
    // Fast path: no observers (or called from inside a callback) -> nothing to do.
    if (!hasSubscribers() || t_dispatching) return;

    const auto snap = snapshot();
    const Level level = fromSpdLevel(msg.level);
    const std::string_view name{msg.logger_name.data(), msg.logger_name.size()};

    DispatchGuard guard;
    std::optional<LogNotification> note; // built lazily, once, for the first matching callback
    for (const auto& e : snap->logs) {
        if (level < e.minLevel) continue;
        if (!e.filter.empty() && e.filter != name) continue;
        if (!note) {
            note.emplace(level,
                         std::string(name),
                         std::string(msg.payload.data(), msg.payload.size()),
                         msg.source.filename ? msg.source.filename : "",
                         msg.source.line,
                         msg.source.funcname ? msg.source.funcname : "",
                         msg.time);
        }
        safeInvoke(e.handler, *note);
    }
}

} // namespace TK4CPP::Logging::detail
