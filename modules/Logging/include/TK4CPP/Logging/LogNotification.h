#pragma once

/**
 * @file LogNotification.h
 * @brief Value types delivered to log observers.
 * @details Declares LogNotification (one log record), LogSystemNotification (one lifecycle event),
 *          the subscription id type and the callback aliases. Observers are plain callbacks
 *          registered on the LogManager (see LogObserver). They receive these types by const
 *          reference. The objects are valid only for the duration of the call, so copy what you need to keep.
 */

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>

#include "TK4CPP/Logging/LogLevel.h"

namespace TK4CPP::Logging {

/**
 * @brief Identifies a registered observer callback; pass it to LogManager::unsubscribe().
 * @details Ids come from a counter that starts at 1 and is never reused in the process, so 0 is never a valid id.
 */
using SubscriptionId = std::uint64_t;

/**
 * @brief Immutable copy of a single log record, as seen by observers.
 * @details All fields are fixed at construction. The hub builds one notification per record, the first
 *          time a callback needs it, and shares it among all matching callbacks of that record.
 *          User code may also build one, for example to inject a record with LogManager::notify().
 */
class LogNotification {
public:
    /**
     * @brief Builds a notification.
     * @param level     Severity of the record.
     * @param logger    Name of the logger that produced it.
     * @param message   Formatted message payload, without timestamp or level.
     * @param file      Source file of the call site. Empty if not available.
     * @param line      Source line of the call site. 0 if not available.
     * @param func      Function name of the call site. Empty if not available.
     * @param timestamp Time at which the record was produced. Defaults to `std::chrono::system_clock::now()`.
     */
    LogNotification(Level level,
                    std::string logger,
                    std::string message,
                    std::string file = {},
                    int line = 0,
                    std::string func = {},
                    std::chrono::system_clock::time_point timestamp =
                        std::chrono::system_clock::now());

    /**
     * @brief Severity of the record.
     * @return The level passed to the logging call.
     */
    Level level() const noexcept;
    /**
     * @brief Name of the originating logger.
     * @return A reference valid for the lifetime of this object.
     */
    const std::string& loggerName() const noexcept;
    /**
     * @brief Formatted message payload, without timestamp, level or logger name.
     * @return A reference valid for the lifetime of this object.
     */
    const std::string& message() const noexcept;
    /**
     * @brief Source file of the call site.
     * @return The file name passed by the macro. Empty for records without a source location, such as records logged directly through spdlog.
     */
    const std::string& file() const noexcept;
    /**
     * @brief Source line of the call site.
     * @return The line number, or 0 when no source location is known.
     */
    int line() const noexcept;
    /**
     * @brief Function name of the call site.
     * @return The name from the logging macro, or empty when no source location is known.
     */
    const std::string& func() const noexcept;
    /**
     * @brief Time at which the record was produced.
     * @return For spdlog records, the time taken when the logging call started, so asynchronous queueing does not change it.
     */
    std::chrono::system_clock::time_point timestamp() const noexcept;

private:
    /**
     * @brief Severity of the record.
     */
    Level _level;
    /**
     * @brief Name of the originating logger.
     */
    std::string _loggerName;
    /**
     * @brief Formatted message payload.
     */
    std::string _message;
    /**
     * @brief Source file of the call site; empty if unknown.
     */
    std::string _file;
    /**
     * @brief Source line of the call site; 0 if unknown.
     */
    int _line;
    /**
     * @brief Function name of the call site; empty if unknown.
     */
    std::string _func;
    /**
     * @brief Time at which the record was produced.
     */
    std::chrono::system_clock::time_point _timestamp;
};

/**
 * @brief Notification about a lifecycle event of the logging system itself.
 * @details Events are built by LogManager while `_mutex` is held and dispatched after it is released.
 *          A callback therefore sees a description of a change, not a snapshot of the state: the state
 *          may already have changed again when the callback runs.
 */
class LogSystemNotification {
public:
    /**
     * @brief Kind of lifecycle event.
     * @details The order of the events of one operation is as follows. init() dispatches SinkAdded once per
     *          sink, in order, then Initialized. getLogger() dispatches LoggerCreated when it creates a logger.
     *          shutdown() dispatches LoggerDestroyed for each logger, then Shutdown.
     */
    enum class Event {
        LoggerCreated,   ///< A named logger was created; detail = logger name.
        LoggerDestroyed, ///< A logger was released by shutdown(); detail = logger name.
        SinkAdded,       ///< A sink was created during init(); detail = sink name.
        FlushAll,        ///< LogManager::flushAll() completed.
        LevelChanged,    ///< A level was changed; detail = logger name, or "*" for the global level.
        Initialized,     ///< LogManager::init() (or implicit initialisation) completed.
        Shutdown         ///< LogManager::shutdown() completed.
    };

    /**
     * @brief Builds a system notification.
     * @param event  What happened.
     * @param detail Event-specific detail. See Event.
     */
    explicit LogSystemNotification(Event event, std::string detail = {});

    /**
     * @brief The event kind.
     * @return The event value.
     */
    Event event() const noexcept;
    /**
     * @brief Event-specific detail string.
     * @return The sink or logger name, `*` for a global level change, `LogManager` for Initialized and Shutdown, or empty for FlushAll.
     */
    const std::string& detail() const noexcept;

private:
    /**
     * @brief Kind of event.
     */
    Event _event;
    /**
     * @brief Event-specific detail string.
     */
    std::string _detail;
};

/**
 * @brief Callback invoked for every log record accepted by an observer's filters.
 * @details Receives the record by const reference, valid only during the call. Runs on the logging
 *          thread, or on the worker thread in asynchronous mode. Exceptions are discarded (see LogObserver).
 */
using LogHandler = std::function<void(const LogNotification&)>;

/**
 * @brief Callback invoked for every LogSystemNotification.
 * @details Receives the event by const reference, valid only during the call. Runs on the thread that
 *          caused the event. Exceptions are discarded (see LogObserver).
 */
using SystemHandler = std::function<void(const LogSystemNotification&)>;

} // namespace TK4CPP::Logging
