/**
 * @file LogNotification.cpp
 * @brief Implementation of LogNotification and LogSystemNotification.
 * @details Constructors take their strings by value and move them into the members. The accessors
 *          are trivial, and they are declared in TK4CPP/Logging/LogNotification.h.
 */

#include "TK4CPP/Logging/LogNotification.h"

namespace TK4CPP::Logging {

/**
 * @brief Builds a log notification; the strings are moved into the members.
 * @details See the declaration in LogNotification.h for the parameters.
 */
LogNotification::LogNotification(Level level,
                                 std::string logger,
                                 std::string message,
                                 std::string file,
                                 int line,
                                 std::string func,
                                 std::chrono::system_clock::time_point timestamp)
    : _level(level)
    , _loggerName(std::move(logger))
    , _message(std::move(message))
    , _file(std::move(file))
    , _line(line)
    , _func(std::move(func))
    , _timestamp(timestamp) {}

/**
 * @brief Returns the severity of the record.
 * @return The level.
 */
Level LogNotification::level() const noexcept { return _level; }
/**
 * @brief Returns the name of the originating logger.
 * @return A reference to the member.
 */
const std::string& LogNotification::loggerName() const noexcept { return _loggerName; }
/**
 * @brief Returns the formatted message payload.
 * @return A reference to the member.
 */
const std::string& LogNotification::message() const noexcept { return _message; }
/**
 * @brief Returns the source file of the call site.
 * @return A reference to the member; empty if unknown.
 */
const std::string& LogNotification::file() const noexcept { return _file; }
/**
 * @brief Returns the source line of the call site.
 * @return The line, or 0 if unknown.
 */
int LogNotification::line() const noexcept { return _line; }
/**
 * @brief Returns the function name of the call site.
 * @return A reference to the member; empty if unknown.
 */
const std::string& LogNotification::func() const noexcept { return _func; }
/**
 * @brief Returns the time at which the record was produced.
 * @return The stored time point.
 */
std::chrono::system_clock::time_point LogNotification::timestamp() const noexcept { return _timestamp; }

/**
 * @brief Builds a lifecycle notification; the detail string is moved into the member.
 * @details See the declaration in LogNotification.h.
 */
LogSystemNotification::LogSystemNotification(Event event, std::string detail)
    : _event(event), _detail(std::move(detail)) {}

/**
 * @brief Returns the event kind.
 * @return The event.
 */
LogSystemNotification::Event LogSystemNotification::event() const noexcept { return _event; }
/**
 * @brief Returns the event detail string.
 * @return A reference to the member.
 */
const std::string& LogSystemNotification::detail() const noexcept { return _detail; }

} // namespace TK4CPP::Logging
