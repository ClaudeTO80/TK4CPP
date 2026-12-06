#pragma once

/**
 * @file NotificationSink.h
 * @brief Private: spdlog sink that fans log records out to observer callbacks.
 * @details This is the only observable part of the module. It is small, and it is private: it is
 *          not installed. Every logger created with notifications enabled ends with this sink.
 */

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "spdlog/sinks/sink.h"

#include "TK4CPP/Logging/LogLevel.h"
#include "TK4CPP/Logging/LogNotification.h"

/**
 * @brief Private helpers and the observer hub of the logging module.
 */
namespace TK4CPP::Logging::detail {

/**
 * @brief Converts a Level to the spdlog equivalent.
 * @param l Level to convert.
 * @return The spdlog level with the same meaning; Level::Off maps to `spdlog::level::off`.
 * @details An explicit switch, so the result does not depend on the numeric values of the enumerators.
 */
constexpr spdlog::level::level_enum toSpdLevel(Level l) noexcept {
    switch (l) {
    case Level::Trace:    return spdlog::level::trace;
    case Level::Debug:    return spdlog::level::debug;
    case Level::Info:     return spdlog::level::info;
    case Level::Warn:     return spdlog::level::warn;
    case Level::Error:    return spdlog::level::err;
    case Level::Critical: return spdlog::level::critical;
    case Level::Off:      return spdlog::level::off;
    }
    return spdlog::level::info;
}

/**
 * @brief Converts a spdlog level to the Level equivalent.
 * @param l spdlog level to convert.
 * @return The matching Level. Any value with no Level equivalent, including spdlog's `n_levels`, maps to Level::Off.
 */
constexpr Level fromSpdLevel(spdlog::level::level_enum l) noexcept {
    switch (l) {
    case spdlog::level::trace:    return Level::Trace;
    case spdlog::level::debug:    return Level::Debug;
    case spdlog::level::info:     return Level::Info;
    case spdlog::level::warn:     return Level::Warn;
    case spdlog::level::err:      return Level::Error;
    case spdlog::level::critical: return Level::Critical;
    default:                      return Level::Off;
    }
}

/**
 * @brief Sink delivering records and lifecycle events to registered callbacks.
 * @details Subscriptions are stored copy-on-write. A dispatch works on an immutable snapshot, so
 *          callbacks run with no lock held, and they may subscribe, unsubscribe or log without deadlocking.
 *          A thread-local flag stops re-entrant dispatch from the same thread.
 * @par Complexity
 * Each subscribe or unsubscribe copies the list: O(S) time and memory, for S subscriptions. Each
 * record costs O(S) comparisons plus one copy of the message and location, made only when at least
 * one callback accepts the record. With no subscriber, the check is O(1).
 * @sa LogManager, LogObserver
 */
class NotificationSink final : public spdlog::sinks::sink {
public:
    /**
     * @brief Adds a log callback.
     * @param handler      Callback to invoke.
     * @param minLevel     Records below this level are not delivered.
     * @param loggerFilter If not empty, only records of this logger are delivered.
     * @return Its subscription id.
     * @throws std::bad_alloc if the new snapshot cannot be allocated. The previous snapshot stays in effect.
     */
    SubscriptionId addLog(LogHandler handler, Level minLevel, std::string loggerFilter);
    /**
     * @brief Adds a lifecycle callback.
     * @param handler Callback to invoke.
     * @return Its subscription id.
     * @throws std::bad_alloc if the new snapshot cannot be allocated. The previous snapshot stays in effect.
     */
    SubscriptionId addSystem(SystemHandler handler);
    /**
     * @brief Removes a callback.
     * @param id Subscription to remove.
     * @return true if it existed.
     * @note Declared `noexcept`: an allocation failure while the new snapshot is built terminates the program.
     */
    bool remove(SubscriptionId id) noexcept;
    /**
     * @brief True if at least one callback is registered.
     * @return true when the atomic count is non-zero. Read with relaxed ordering, so it is a hint, not a barrier.
     */
    bool hasSubscribers() const noexcept { return _count.load(std::memory_order_relaxed) != 0; }

    /**
     * @brief Delivers a hand-made log notification to the log callbacks.
     * @param n Record to deliver.
     * @details Used by LogManager::notify(). Has no effect when there are no subscribers, or when
     *          called from inside a callback on the same thread.
     */
    void dispatch(const LogNotification& n);
    /**
     * @brief Delivers a lifecycle notification to the lifecycle callbacks.
     * @param n Event to deliver.
     * @details Same guards as the log overload. Every system callback receives the event, in subscription order.
     */
    void dispatch(const LogSystemNotification& n);

    /**
     * @brief spdlog entry point: converts a record and delivers it to the matching log callbacks.
     * @param msg Record that has already passed the logger threshold.
     * @details The sink itself applies no threshold, since its level is spdlog's default, trace.
     *          The algorithm is described on NotificationSink::log in src/NotificationSink.cpp.
     */
    void log(const spdlog::details::log_msg& msg) override;
    /**
     * @brief Flushes nothing: the sink keeps no buffer.
     */
    void flush() override {}
    /**
     * @brief Ignored: this sink does not format records, so patterns do not apply.
     */
    void set_pattern(const std::string&) override {}
    /**
     * @brief Ignored: this sink does not format records.
     */
    void set_formatter(std::unique_ptr<spdlog::formatter>) override {}

private:
    /**
     * @brief One log subscription as stored in a snapshot.
     */
    struct LogEntry {
        /**
         * @brief Subscription id.
         */
        SubscriptionId id;
        /**
         * @brief Callback of the subscription.
         */
        LogHandler     handler;
        /**
         * @brief Minimum level of the subscription.
         */
        Level          minLevel;
        /**
         * @brief Logger name filter. Empty means every logger.
         */
        std::string    filter;
    };
    /**
     * @brief One lifecycle subscription as stored in a snapshot.
     */
    struct SystemEntry {
        /**
         * @brief Subscription id.
         */
        SubscriptionId id;
        /**
         * @brief Callback of the subscription.
         */
        SystemHandler  handler;
    };
    /**
     * @brief Immutable list of subscriptions.
     * @details Never modified after it is published. Writers copy it, change the copy, and publish the copy.
     */
    struct Snapshot {
        /**
         * @brief Log subscriptions, in subscription order.
         */
        std::vector<LogEntry>    logs;
        /**
         * @brief Lifecycle subscriptions, in subscription order.
         */
        std::vector<SystemEntry> systems;
    };

    /**
     * @brief Returns the current snapshot.
     * @return A shared pointer to an immutable snapshot.
     * @details Takes `_mutex` briefly. The caller keeps the pointer for the whole dispatch, so the list cannot change under it.
     */
    std::shared_ptr<const Snapshot> snapshot() const;

    /**
     * @brief Serialises writers and the snapshot read. Never held while a callback runs.
     */
    mutable std::mutex              _mutex;
    /**
     * @brief Current snapshot. Replaced by writers, never modified. Initially empty.
     */
    std::shared_ptr<const Snapshot> _snap = std::make_shared<const Snapshot>();
    /**
     * @brief Next subscription id to assign. Starts at 1, so 0 is never valid.
     */
    SubscriptionId                  _nextId = 1;
    /**
     * @brief Number of registered subscriptions, log and system. Read without the mutex by hasSubscribers().
     */
    std::atomic<std::size_t>        _count{0};
};

} // namespace TK4CPP::Logging::detail
