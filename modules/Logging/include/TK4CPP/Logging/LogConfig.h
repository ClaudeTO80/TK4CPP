#pragma once

/**
 * @file LogConfig.h
 * @brief Declarative configuration of the logging system.
 * @details Declares SinkConfig, one output destination, and LogConfig, the global options
 *          and the ordered list of sinks. Both are plain value types with fluent setters that
 *          return `*this`. This header creates nothing: LogManager::init() and
 *          LogManager::tryInit() turn a configuration into sinks and loggers, copying the
 *          configuration they receive.
 * @note The header exposes spdlog::sinks::sink through SinkConfig::customSink, so spdlog is a
 *       public dependency of the module.
 */

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "spdlog/sinks/sink.h"

#include "TK4CPP/Logging/LogLevel.h"

namespace TK4CPP::Logging {

/**
 * @brief Configuration of one output sink.
 * @details LogManager::init() creates each sink once, in the order of LogConfig::sinks, and
 *          every logger of that initialisation shares it. This is why several loggers writing
 *          to the same file never open it twice. The configuration is copied by init(), so
 *          changing a SinkConfig object afterwards has no effect on a running system.
 *
 *          Only the fields used by the selected #type are read; the others are ignored.
 *          The kinds are listed under Type.
 * @par Threshold
 * #level is applied with spdlog's `sink->set_level()`. A record reaches sink \f$ k \f$ only if
 * its level is at least the logger threshold and at least the sink threshold:
 * \f[ l_r \ge \max\bigl(L_{\text{logger}},\; L_{k}\bigr) \f]
 * The two thresholds are independent: a sink can be stricter than its logger, but never more
 * permissive.
 * @par Rotation (RotatingFile)
 * Before a record of formatted size \f$ s_r \f$ is written, the sink rotates when
 * \f[ S_{\text{active}} + s_r > M \quad\text{and}\quad S_{\text{active}} > 0 \f]
 * where \f$ M \f$ is #maxFileSize and \f$ S_{\text{active}} \f$ is the current size of the active
 * file. Rotation shifts the files: `base` becomes `base.1`, `base.1` becomes `base.2`, and so on
 * up to `base.<maxFiles>`, which is overwritten. The active file is therefore one of at most
 * \f$ \text{maxFiles} + 1 \f$ files, and its size stays at or below \f$ M \f$, except when a
 * single record is larger than \f$ M \f$. With #maxFiles equal to 0 no rotated copy is kept:
 * the active file is truncated at every rotation.
 * @par Daily rotation (DailyFile)
 * A new file named `base_YYYY-MM-DD.ext`, derived from #filePath, is opened when the first record
 * written at or after #rotationHour:#rotationMinute (local time) belongs to a new day. Rotation
 * is checked when a record is written, not by a timer, so an idle process does not rotate. The
 * retention limit is spdlog's default of 0 in this module, so every daily file is kept.
 * @par Fluent setters
 * @code
 * auto s = SinkConfig{SinkConfig::Type::RotatingFile}
 *              .withName("app").withFile("app.log")
 *              .withMaxSize(5 * 1024 * 1024).withMaxFiles(3);
 * @endcode
 * @sa LogConfig, LogManager::init
 */
struct SinkConfig {
    /**
     * @brief Kind of sink created by LogManager::init().
     * @details Each kind selects one spdlog sink class:
     * - Console: `spdlog::sinks::stdout_color_sink_mt`, on stdout, coloured by level.
     * - File: `spdlog::sinks::basic_file_sink_mt`, opened in append mode, never rotated.
     * - RotatingFile: `spdlog::sinks::rotating_file_sink_mt`, configured by #maxFileSize and #maxFiles.
     * - DailyFile: `spdlog::sinks::daily_file_sink_mt`, configured by #rotationHour and #rotationMinute.
     * - Syslog: `spdlog::sinks::syslog_sink_mt`, facility `LOG_USER`, formatting enabled.
     * - Custom: the object held in #customSink, used as it is.
     * @note For Syslog the identifier is #name, or `tk4cpp` when #name is empty. The trailing comment
     *       of the Syslog enumerator mentions only #name; this block gives the complete rule.
     * @warning Syslog is not available on Windows: LogManager::init() reports an invalid configuration.
     */
    enum class Type {
        Console,      ///< Coloured stdout.
        File,         ///< Plain file, never rotated.
        RotatingFile, ///< File rotated by size (see maxFileSize / maxFiles).
        DailyFile,    ///< File rotated every day at rotationHour:rotationMinute.
        Syslog,       ///< POSIX syslog (not available on Windows); #name is used as ident.
        Custom        ///< User supplied sink (see #customSink).
    };

    /**
     * @brief Creates a sink description of kind @p t with default settings.
     * @param t Kind of sink. Defaults to Type::Console.
     * @details Defaults: no name and no path, threshold Trace, no pattern of its own, rotation
     *          by 10 MiB (\f$ 10 \cdot 2^{20} \f$ bytes) with 5 rotated copies, daily rotation at 00:00.
     * @note Not `noexcept`: the members are default-constructed.
     */
    explicit SinkConfig(Type t = Type::Console) : type(t) {}

    Type        type = Type::Console;  ///< Kind of sink.
    std::string name;                  ///< Identifier, reported in LogSystemNotification::Event::SinkAdded.
    std::string filePath;              ///< Target path for file based sinks.
    Level       level = Level::Trace;  ///< Per-sink severity threshold.
    std::string pattern;               ///< spdlog pattern; empty = LogConfig::globalPattern.

    std::size_t maxFileSize = 10 * 1024 * 1024; ///< RotatingFile: size that triggers rotation, in bytes.
    std::size_t maxFiles    = 5;                ///< RotatingFile: number of rotated files kept.

    int rotationHour   = 0; ///< DailyFile: hour of the rotation (0-23).
    int rotationMinute = 0; ///< DailyFile: minute of the rotation (0-59).

    /**
     * @brief Sink used when #type is Type::Custom; ignored for other kinds.
     * @details The object is shared, not copied. LogManager::init() calls `set_level()` on it with
     *          #level, and it sets the pattern only when #pattern is non-empty; otherwise the
     *          formatter the object already has is kept. The manager holds a reference until
     *          shutdown(), so the object must stay valid for that period.
     * @warning Because the object is shared, the level and pattern changes made by init() are also
     *          visible to any other user of the same object.
     */
    std::shared_ptr<spdlog::sinks::sink> customSink;

    /**
     * @brief Sets #name: the identifier reported in the SinkAdded system event and used as the syslog identifier.
     * @param n New name.
     * @return `*this`, for chaining.
     */
    SinkConfig& withName(std::string n)      { name = std::move(n);      return *this; }
    /**
     * @brief Sets #level, the per-sink threshold.
     * @param l New threshold.
     * @return `*this`, for chaining.
     */
    SinkConfig& withLevel(Level l)           { level = l;                return *this; }
    /**
     * @brief Sets #pattern, an spdlog pattern for this sink only.
     * @param p Pattern string; empty selects LogConfig::globalPattern.
     * @return `*this`, for chaining.
     */
    SinkConfig& withPattern(std::string p)   { pattern = std::move(p);   return *this; }
    /**
     * @brief Sets #filePath, the target of the file based sinks.
     * @param path Path of the file. It is not validated here; an empty path makes LogManager::init() fail for file kinds.
     * @return `*this`, for chaining.
     */
    SinkConfig& withFile(std::string path)   { filePath = std::move(path); return *this; }
    /**
     * @brief Sets #maxFileSize, in bytes. Used by RotatingFile only.
     * @param b Size that triggers rotation.
     * @return `*this`, for chaining.
     */
    SinkConfig& withMaxSize(std::size_t b)   { maxFileSize = b;          return *this; }
    /**
     * @brief Sets #maxFiles, the number of rotated copies kept. Used by RotatingFile only.
     * @param n Number of rotated copies; 0 keeps none.
     * @return `*this`, for chaining.
     */
    SinkConfig& withMaxFiles(std::size_t n)  { maxFiles = n;             return *this; }
    /**
     * @brief Sets #customSink and switches #type to Type::Custom.
     * @param s Sink to use. The pointer is shared, not copied. A null pointer makes LogManager::init() fail.
     * @return `*this`, for chaining.
     */
    SinkConfig& withCustomSink(std::shared_ptr<spdlog::sinks::sink> s) {
        customSink = std::move(s);
        type = Type::Custom;
        return *this;
    }
};

/**
 * @brief Global configuration passed to LogManager::init().
 * @details Holds the ordered list of sinks and the options shared by all loggers of one
 *          initialisation. LogManager::init() copies it; the manager keeps no reference to the
 *          caller's object.
 * @par Which records reach what
 * Every logger is created at #globalLevel. A record is written to a sink only if it passes both
 * the logger threshold and the sink threshold (see SinkConfig::level). It reaches observers only
 * if it passes the logger threshold and the minimum level and name filter of each subscription
 * (see LogObserver).
 * @par Options at a glance
 * - #flushLevel: sinks are flushed after a record at this level or above is written.
 * - #notifyEnabled: when true, every logger gets an internal sink that feeds the observers.
 * - #asyncQueue: records are queued and written by one background thread.
 * @sa LogManager::init, LogManager::tryInit, LogConfig::consoleOnly
 */
struct LogConfig {
    /**
     * @brief Pattern applied to every sink that has no pattern of its own.
     * @details A Custom sink with an empty SinkConfig::pattern keeps its own formatter. The default
     *          `[%Y-%m-%d %H:%M:%S.%e] [%n] [%^%l%$] [%s:%#] %v` prints the timestamp with
     *          milliseconds, the logger name, the coloured level, the source file and line, and the
     *          message. An empty string leaves spdlog's own default pattern in place.
     */
    std::string globalPattern = "[%Y-%m-%d %H:%M:%S.%e] [%n] [%^%l%$] [%s:%#] %v";
    /**
     * @brief Initial threshold of the loggers.
     * @details Applied to each logger when it is created and to every existing logger by
     *          LogManager::setGlobalLevel(). Default: Info.
     */
    Level globalLevel = Level::Info;
    /**
     * @brief Records at this level or above flush their logger's sinks right after being written.
     * @details Implemented with spdlog's `flush_on`. In asynchronous mode the flush runs on the
     *          worker thread. Default: Error. Level::Off disables the behaviour, because no record
     *          level reaches it. Set it to Trace to flush after every record.
     */
    Level flushLevel = Level::Error;
    /**
     * @brief Output sinks, created in this order by LogManager::init().
     * @details An empty list is valid: the loggers then deliver records only to observers, provided
     *          #notifyEnabled is true.
     */
    std::vector<SinkConfig> sinks;
    /**
     * @brief Enables observers and system notifications.
     * @details When true, each logger created by this initialisation gets the internal
     *          notification sink as its last sink, and system events are dispatched. The flag is
     *          read when a logger is created; it cannot change until the next init(). When false,
     *          loggers do not reach observers, LogManager::notify() does nothing, and system events
     *          are not dispatched. Default: true.
     */
    bool notifyEnabled = true;
    /**
     * @brief Log through a background thread instead of the calling thread.
     * @details Records are queued in a spdlog thread pool with one worker. Sinks and observer
     *          callbacks then run on that worker, not on the thread that logged. Default: false.
     */
    bool asyncQueue = false;
    /**
     * @brief Capacity of the asynchronous queue, in messages.
     * @details Used only when #asyncQueue is true; values below 1 are raised to 1 by
     *          LogManager::init(). When the queue is full, the producing thread blocks until the
     *          worker frees a slot (spdlog overflow policy `block`). Default: 8192.
     */
    std::size_t asyncQueueSize = 8192;

    /**
     * @brief Sets #globalPattern.
     * @param p New default pattern.
     * @return `*this`, for chaining.
     */
    LogConfig& withPattern(std::string p) { globalPattern = std::move(p); return *this; }
    /**
     * @brief Sets #globalLevel.
     * @param l New initial threshold.
     * @return `*this`, for chaining.
     */
    LogConfig& withLevel(Level l)         { globalLevel = l;              return *this; }
    /**
     * @brief Sets #flushLevel.
     * @param l New flush level.
     * @return `*this`, for chaining.
     */
    LogConfig& withFlushLevel(Level l)    { flushLevel = l;               return *this; }
    /**
     * @brief Enables asynchronous logging by setting #asyncQueue and #asyncQueueSize.
     * @param queueSize Capacity of the message queue; producers block when it is full.
     * @return `*this`, for chaining.
     */
    LogConfig& withAsync(std::size_t queueSize = 8192) {
        asyncQueue = true;
        asyncQueueSize = queueSize;
        return *this;
    }
    /**
     * @brief Sets #notifyEnabled.
     * @param on New value.
     * @return `*this`, for chaining.
     */
    LogConfig& withNotifications(bool on = true) { notifyEnabled = on; return *this; }
    /**
     * @brief Appends a sink to #sinks.
     * @param s Sink description, copied into the list.
     * @return `*this`, for chaining.
     */
    LogConfig& addSink(SinkConfig s) { sinks.push_back(std::move(s)); return *this; }

    /**
     * @brief Console output only.
     * @param level Threshold of both the logger and the sink.
     * @return A configuration with #globalLevel equal to @p level and one Console sink named `console`
     *         at the same threshold.
     * @details LogManager::getLogger() uses this configuration when it initialises the manager
     *          implicitly.
     */
    static LogConfig consoleOnly(Level level = Level::Info);
    /**
     * @brief Console output plus a rotating file.
     * @param filePath Path of the rotating file.
     * @param level Threshold of the logger and of the file sink.
     * @return The configuration described below.
     * @details Creates the logger at @p level, a Console sink named `console` with threshold Debug, and
     *          a RotatingFile sink named `file` at threshold @p level, rotated at 20 MiB
     *          (\f$ 20 \cdot 2^{20} \f$ bytes) with 7 rotated copies. The console therefore shows records
     *          at \f$ \max(\text{level}, \text{Debug}) \f$ and above, not Debug and above as a reading
     *          of the sink alone might suggest. Disk usage of the file is bounded by about
     *          \f$ (7 + 1) \cdot 20\,\text{MiB} = 160\,\text{MiB} \f$.
     */
    static LogConfig fileAndConsole(const std::string& filePath, Level level = Level::Info);
    /**
     * @brief Production profile: asynchronous, console for warnings, a daily log and an error log.
     * @param logDir Directory of the log files. It is not created: if it does not exist, LogManager::init() fails with SinkCreationFailed.
     * @param appName Base name of the log files.
     * @return The configuration described below.
     * @details
     * - Logger threshold Info, asynchronous with a queue of 16384 messages, notifications enabled.
     * - Console sink `console`: threshold Warn, pattern `[%H:%M:%S] [%^%l%$] %v`.
     * - DailyFile sink `daily` at `logDir/appName.log`: threshold Info, rotated at 00:00.
     * - RotatingFile sink `errors` at `logDir/appName_errors.log`: threshold Error, 50 MiB per file
     *   (\f$ 50 \cdot 2^{20} \f$ bytes), 10 rotated copies.
     * @warning The daily sink has no retention limit, so old daily files are never deleted.
     */
    static LogConfig production(const std::string& logDir, const std::string& appName);
    /**
     * @brief Development profile: everything to the console, with function names.
     * @return A configuration with the logger and the console at Trace, and the pattern
     *         `[%H:%M:%S.%e] [%n] [%^%l%$] [%s:%#@%!] %v`, which adds the function name (`%!`).
     */
    static LogConfig development();
};

} // namespace TK4CPP::Logging
