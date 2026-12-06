#pragma once

/**
 * @file LogLayer.h
 * @brief Umbrella header of the logging module, with the logging macros.
 * @details Includes every public header and defines the logging macros; application code
 *          should include this file. Each macro takes a logger name, an `{fmt}` format string
 *          and its arguments. The call-site file, line and function are attached to the record.
 *          The arguments are not evaluated when the record's level is suppressed.
 * @par Logging pipeline
 * The diagram follows one record from a macro call to the sinks and the observers.
 * @dot
 * digraph LogPipeline {
 *   rankdir=LR;
 *   node [shape=box, fontsize=10];
 *   call  [label="LL_INFO(name, ...)\ncall site"];
 *   getl  [label="LogManager::getLogger(name)\nlookup or create"];
 *   lg    [label="spdlog::logger\n(one per name)"];
 *   gate  [label="level >= logger threshold?", shape=diamond];
 *   drop  [label="discarded"];
 *   queue [label="thread pool queue\n(asyncQueue only)"];
 *   fan   [label="sink fan-out", shape=ellipse];
 *   sinkA [label="sink A\n(e.g. Console)"];
 *   sinkB [label="sink B\n(e.g. RotatingFile)"];
 *   hub   [label="NotificationSink (hub)"];
 *   obs   [label="LogObserver callbacks"];
 *   call -> getl [label="name"];
 *   getl -> lg [label="shared_ptr<logger>"];
 *   lg -> gate [label="should_log(level)"];
 *   gate -> drop [label="no"];
 *   gate -> queue [label="yes, async"];
 *   gate -> fan [label="yes, sync"];
 *   queue -> fan [label="worker thread"];
 *   fan -> sinkA [label="level >= sink A threshold"];
 *   fan -> sinkB [label="level >= sink B threshold"];
 *   fan -> hub [label="notifications enabled"];
 *   hub -> obs [label="min level and name filters"];
 * }
 * @enddot
 * @par References
 * - [spdlog](https://github.com/gabime/spdlog), the logging back end.
 * - [std::source_location](https://en.cppreference.com/w/cpp/utility/source_location), used for the call site.
 */

#include "TK4CPP/Logging/LogConfig.h"
#include "TK4CPP/Logging/LogContext.h"
#include "TK4CPP/Logging/LogLevel.h"
#include "TK4CPP/Logging/LogManager.h"
#include "TK4CPP/Logging/LogNotification.h"
#include "TK4CPP/Logging/LogObserver.h"

#include <spdlog/spdlog.h>

/**
 * @brief Returns the named logger as `std::shared_ptr<spdlog::logger>`.
 * @param name Logger name.
 * @details Expands to LogManager::instance().getLogger(name). The logger is created on first use,
 *          and the manager initialises itself implicitly if needed. The lookup of an existing
 *          name is a hash lookup under a shared lock. The macro is evaluated even when the record
 *          that follows is suppressed.
 * @sa LogManager::getLogger
 */
#define LL_GET_LOGGER(name) ::TK4CPP::Logging::LogManager::instance().getLogger(name)

/**
 * @brief Logs at an explicit spdlog level.
 * @param logger_name Name of the logger; evaluated once.
 * @param lvl         spdlog level, for example `spdlog::level::info`. Use a constant: the
 *                    expansion mentions it twice.
 * @param ...         Format string and arguments in `{fmt}` syntax.
 * @details The record is built only if the logger accepts `lvl`, so the arguments are not
 *          evaluated for suppressed levels. The call site is passed as `__FILE__`, `__LINE__` and
 *          `SPDLOG_FUNCTION`. The macro declares a local variable named `_ll_logger`; arguments
 *          that refer to a variable with that name would be shadowed.
 * @par Algorithm
 * -# Obtain the logger handle with LL_GET_LOGGER. This always happens.
 * -# Test `should_log(lvl)`, which is true when `lvl` is at least the logger threshold. If false,
 *    stop: the format arguments are not evaluated.
 * -# Call `log()` with the call site and the arguments. Each sink whose threshold accepts `lvl`
 *    formats the record with its own pattern and writes it. The hub then receives it if
 *    notifications are enabled.
 * -# If `lvl` is at or above the flush level, the sinks are flushed.
 * @par Complexity
 * O(1) for the lookup, plus the formatting cost of the record once per accepting sink.
 */
#define LL_LOG(logger_name, lvl, ...)                                                          \
    do {                                                                                       \
        const auto _ll_logger = LL_GET_LOGGER(logger_name);                                    \
        if (_ll_logger->should_log(lvl)) {                                                     \
            _ll_logger->log(::spdlog::source_loc{__FILE__, __LINE__, SPDLOG_FUNCTION}, lvl,    \
                            __VA_ARGS__);                                                      \
        }                                                                                      \
    } while (0)

/**
 * @name Severity shortcuts
 * @{
 */
/**
 * @brief Logs at trace level (`spdlog::level::trace`).
 * @param name Logger name.
 * @param ... Format string and arguments.
 * @sa LL_LOG
 */
#define LL_TRACE(name, ...)    LL_LOG(name, ::spdlog::level::trace,    __VA_ARGS__)
/**
 * @brief Logs at debug level (`spdlog::level::debug`).
 * @param name Logger name.
 * @param ... Format string and arguments.
 * @sa LL_LOG
 */
#define LL_DEBUG(name, ...)    LL_LOG(name, ::spdlog::level::debug,    __VA_ARGS__)
/**
 * @brief Logs at info level (`spdlog::level::info`).
 * @param name Logger name.
 * @param ... Format string and arguments.
 * @sa LL_LOG
 */
#define LL_INFO(name, ...)     LL_LOG(name, ::spdlog::level::info,     __VA_ARGS__)
/**
 * @brief Logs at warning level (`spdlog::level::warn`).
 * @param name Logger name.
 * @param ... Format string and arguments.
 * @sa LL_LOG
 */
#define LL_WARN(name, ...)     LL_LOG(name, ::spdlog::level::warn,     __VA_ARGS__)
/**
 * @brief Logs at error level (`spdlog::level::err`).
 * @details The spdlog level is named `err`; it corresponds to Level::Error.
 * @param name Logger name.
 * @param ... Format string and arguments.
 * @sa LL_LOG
 */
#define LL_ERROR(name, ...)    LL_LOG(name, ::spdlog::level::err,      __VA_ARGS__)
/**
 * @brief Logs at critical level (`spdlog::level::critical`).
 * @param name Logger name.
 * @param ... Format string and arguments.
 * @sa LL_LOG
 */
#define LL_CRITICAL(name, ...) LL_LOG(name, ::spdlog::level::critical, __VA_ARGS__)
/**
 * @}
 */

/**
 * @brief Pastes two tokens without macro-expanding them.
 * @details Internal helper of LL_DETAIL_CAT.
 */
#define LL_DETAIL_CAT2(a, b) a##b
/**
 * @brief Pastes two tokens after macro-expanding them, so that `__LINE__` becomes a number first.
 * @details Internal helper of LL_SCOPE.
 */
#define LL_DETAIL_CAT(a, b) LL_DETAIL_CAT2(a, b)

/**
 * @brief Declares a ScopedLogContext that lasts until the end of the enclosing block.
 * @param ctx_name Text identifying the scope; converted to std::string.
 * @param ...      Optional logger name. Default: "default".
 * @details The guard object is named from `__LINE__`, so each LL_SCOPE on its own line has a unique name.
 * @warning Two LL_SCOPE uses on the same source line in the same block collide and do not compile.
 * @sa ScopedLogContext
 */
#define LL_SCOPE(ctx_name, ...) \
    ::TK4CPP::Logging::ScopedLogContext LL_DETAIL_CAT(_ll_scope_ctx_, __LINE__)(ctx_name __VA_OPT__(,) __VA_ARGS__)
