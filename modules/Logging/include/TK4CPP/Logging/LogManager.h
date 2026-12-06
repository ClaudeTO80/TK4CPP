#pragma once

/**
 * @file LogManager.h
 * @brief Process-wide entry point of the logging module.
 * @details Declares LogError, the failure report of LogManager::tryInit(), and LogManager, which
 *          owns the sinks, the loggers, the optional asynchronous thread pool and the observer hub.
 *          Implementation: src/LogManager.cpp, src/NotificationSink.h and src/NotificationSink.cpp.
 */

#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <version>

#if defined(__cpp_lib_expected)
    #include <expected>
#endif

#include "spdlog/logger.h"
#include "spdlog/spdlog.h"

#include "TK4CPP/Logging/LogConfig.h"
#include "TK4CPP/Logging/LogLevel.h"
#include "TK4CPP/Logging/LogNotification.h"
#include "TK4CPP/Logging/LogObserver.h"

/**
 * @brief Forward declaration of spdlog's thread pool.
 * @details Only a shared pointer to it is stored by this header.
 */
namespace spdlog::details {
class thread_pool;
}

namespace TK4CPP::Logging {

/**
 * @brief Private implementation namespace of the logging module.
 * @details Forward declares NotificationSink, the observer hub defined in src/NotificationSink.h. The hub is not installed.
 */
namespace detail {
class NotificationSink;
}

/**
 * @brief Describes why LogManager::tryInit() failed.
 * @details Carried by the error channel of `std::expected<void, LogError>`. LogManager::init()
 *          reports the same message through `std::runtime_error`, but without the code.
 */
struct LogError {
    /**
     * @brief Failure category of a LogError.
     * @details Each value corresponds to one check made before anything is changed: an explicit
     *          second initialisation, a configuration that cannot be used, or a sink that cannot be
     *          created. An implicit initialisation does not count as an explicit one.
     */
    enum class Code {
        AlreadyInitialized, ///< init() was already called explicitly.
        InvalidConfig,      ///< The configuration is inconsistent (e.g. file sink without path).
        SinkCreationFailed  ///< A sink could not be created (e.g. file cannot be opened).
    };

    Code        code;    ///< Failure category.
    std::string message; ///< Human readable description.
};

/**
 * @brief Owns the sinks and loggers of the process and dispatches observer notifications.
 * @details LogManager is a singleton, reached through instance(). It is in one of two states:
 *          uninitialised, with no sinks and no loggers, or initialised, with a configuration.
 *          init() and getLogger() move it from uninitialised to initialised; shutdown() moves it
 *          back. Observer subscriptions survive shutdown().
 *
 * Typical use, with LL_INFO from LogLayer.h:
 * @code
 * auto& log = TK4CPP::Logging::LogManager::instance();
 * log.init(TK4CPP::Logging::LogConfig::fileAndConsole("app.log"));
 * LL_INFO("net", "listening on port {}", 8080);
 * log.shutdown();
 * @endcode
 *
 * @par Observers
 * There is no separate observable component: every logger also writes to one internal spdlog
 * sink, the hub, which forwards the records to the registered callbacks (see LogObserver).
 * Level filtering and the source location come from spdlog. The hub keeps its subscription list
 * copy-on-write, so a callback can subscribe, unsubscribe or log without deadlocking.
 *
 * @par Thread safety
 * All members are thread safe. Callbacks run with no manager lock held, so they may call back
 * into the manager. A LogObserver object is not thread safe itself.
 *
 * @par Implicit initialisation
 * If getLogger() runs while the manager is uninitialised (also after shutdown()), the manager
 * initialises itself with LogConfig::consoleOnly(). A later explicit init() replaces that
 * configuration. Logger handles obtained earlier keep their old sinks, so they continue to write
 * to the console.
 *
 * @par Initialisation sequence
 * The diagram shows what init() does with the lock, the sinks and the events.
 * @dot
 * digraph InitSequence {
 *   rankdir=TB;
 *   node [shape=box, fontsize=10];
 *   caller [label="caller: init(config)"];
 *   lock   [label="lock _mutex exclusively"];
 *   chk    [label="explicitly initialised\nalready?", shape=diamond];
 *   err    [label="report AlreadyInitialized\nto the caller"];
 *   mk     [label="makeSink() for each SinkConfig\n(spdlog sink, level, pattern)"];
 *   fail   [label="sink or config error\nnothing committed"];
 *   commit [label="commit: config, sinks, pool,\nflags; clear loggers"];
 *   unlock [label="unlock"];
 *   retire [label="destroy retired pool\n(drains queue, joins worker)"];
 *   ev     [label="dispatch SinkAdded..., Initialized\n(if notifications enabled)"];
 *   caller -> lock;
 *   lock -> chk;
 *   chk -> err [label="yes"];
 *   chk -> mk [label="no, or implicit"];
 *   mk -> fail [label="exception"];
 *   mk -> commit [label="all sinks built"];
 *   fail -> err [label="as LogError"];
 *   commit -> unlock;
 *   unlock -> retire;
 *   retire -> ev;
 * }
 * @enddot
 * @sa LogConfig, LogObserver, LL_INFO
 */
class LogManager {
public:
    /**
     * @brief Returns the process-wide instance.
     * @return A reference to the single instance.
 * @details A function-local static: constructed on first use, with the thread-safe initialisation
     *          of C++ magic statics. The first call creates no sink.
     * @warning Using LogManager or a logging macro after the instance has been destroyed, for example
     *          from a static destructor that runs later, is undefined behaviour.
     */
    static LogManager& instance();

    /**
     * @brief Initialises the logging system explicitly. Call it once, at start-up.
     * @param config Sinks, levels and options. Copied; the caller's object is not kept.
     * @throws std::runtime_error if init() already succeeded explicitly and no shutdown() followed,
     *         or if the configuration is invalid, or if a sink cannot be created. The message is the one of LogError.
     * @details Loggers created before this call keep their sinks. Loggers created afterwards use the
     *          new configuration. The manager is left unchanged when an exception is thrown.
     * @par Algorithm (init() and tryInit() share it)
     * -# Lock `_mutex` exclusively.
     * -# If the manager was initialised explicitly, fail with AlreadyInitialized. An implicit
     *    configuration is replaced.
     * -# For each SinkConfig in order, call makeSink(): create the spdlog sink, apply its level and
     *    pattern, and collect a SinkAdded event. Nothing is attached yet.
     * -# If LogConfig::asyncQueue is set, create a thread pool of `max(asyncQueueSize, 1)` slots with one worker.
     * -# Commit, which is the only mutation: store the configuration, replace the sink list, clear the
     *    logger map, move the new pool into place, set the flags, and collect an Initialized event.
     * -# Unlock. Destroy the retired pool, which drains its queue and joins its worker, then dispatch
     *    the collected events if notifications are enabled.
     * An exception in step 3 or 4 leaves the manager unchanged, because nothing has been committed.
     * @note In the current code paths the retired pool is always empty: an implicit initialisation
     *       never creates a pool, and an explicit init() cannot follow a live explicit one. The step
     *       is kept as a defensive measure.
     * @par Complexity
     * O(k) for k sinks, plus the cost of opening the files.
     * @sa tryInit, shutdown, LogConfig
     */
    void init(const LogConfig& config);

#if defined(__cpp_lib_expected)
    /**
     * @brief Non-throwing variant of init().
     * @param config Sinks, levels and options. Copied.
     * @return Nothing on success; a LogError otherwise. The manager is left unchanged on failure.
     * @details Same steps as init(); see its algorithm. Available when the standard library provides
     *          `std::expected` (`__cpp_lib_expected`).
     * @sa init, LogError
     */
    std::expected<void, LogError> tryInit(const LogConfig& config);
#endif

    /**
     * @brief Flushes and releases the loggers and sinks held by the manager.
     * @details Afterwards the manager is uninitialised; a later init() or getLogger() starts again.
     *          Observer subscriptions are kept, so they receive the records of the next initialisation.
     *
     *          The manager releases its references only. A caller that still holds a logger handle
     *          keeps that logger's sinks alive: a synchronous handle goes on writing to them, while an
     *          asynchronous handle drops its messages, and spdlog reports
     *          "async log: thread pool doesn't exist anymore" on stderr.
     * @par Algorithm
     * -# Lock `_mutex` exclusively. Return if not initialised.
     * -# Copy the logger handles. Take the pool out of the manager. Clear the logger map and the
     *    sink list. Set the flags to uninitialised.
     * -# Unlock. Flush each copied logger, which in asynchronous mode queues a flush request, and
     *    collect a LoggerDestroyed event per logger.
     * -# Release the copied handles.
     * -# Destroy the pool. This posts one terminate message per worker and joins the workers, so every
     *    record queued before the call reaches the sinks and the observers.
     * -# Dispatch the LoggerDestroyed events, then Shutdown, if notifications are enabled.
     * @par Complexity
     * O(L + q): L loggers are flushed, and q queued records are drained before the workers are joined.
     * @warning In asynchronous mode the call blocks until the queue is drained. Do not call it from an
     *          observer callback: those run on the worker thread, which the pool destructor tries to
     *          join. Derived from reading the code; not verified by a test.
     * @sa init, LogObserver
     */
    void shutdown();

    /**
     * @brief True after init() (explicit or implicit) and before shutdown().
     * @return true if the manager currently holds a configuration.
     */
    bool isInitialized() const;

    /**
     * @brief Returns the logger called @p name, creating it on first use.
     * @param name Logger name, reported by the `%n` pattern flag and by LogNotification::loggerName().
     * @return A shared handle, never null. Within one initialisation the same name yields the same object.
     * @details All loggers of an initialisation share its sinks. A logger is not registered in spdlog's
     *          global registry, so `spdlog::get()` does not find it: registering it would replace the
     *          per-sink patterns and let `spdlog::shutdown()` affect loggers this module does not own.
     *          A handle from an earlier initialisation is not updated by a later init().
     * @par Algorithm
     * -# Take the shared lock. If the manager is initialised and @p name is in the logger map, return
     *    the handle. This is the fast path.
     * -# Otherwise release the shared lock and take the exclusive lock.
     * -# If the manager is not initialised, run the implicit initialisation with consoleOnly().
     * -# Look the name up again, because another thread may have created it in the meantime. If it is
     *    still missing, create the logger: its sink list is the manager's sinks, plus the hub if
     *    notifications are enabled. It is a synchronous or an asynchronous logger, its threshold is
     *    globalLevel, and its flush level is flushLevel. Register it in the map.
     * -# Unlock, destroy any retired pool, then dispatch a LoggerCreated event.
     * @par Complexity
     * Average O(1) for an existing name. Creating a logger costs O(k) for k sinks.
     * @sa LL_GET_LOGGER, setLevel
     */
    std::shared_ptr<spdlog::logger> getLogger(std::string_view name);

    /**
     * @brief Changes the threshold of one logger.
     * @param loggerName Logger to change. It is created if missing, and the manager is initialised implicitly if needed.
     * @param level New threshold.
     * @details Only that logger's threshold changes; sinks are not affected. A later initialisation
     *          starts loggers at its own globalLevel again. A LevelChanged event with the logger name is
     *          dispatched when notifications are enabled.
     * @sa setGlobalLevel
     */
    void setLevel(std::string_view loggerName, Level level);

    /**
     * @brief Changes the threshold of every existing logger and of loggers created later.
     * @param level New threshold.
     * @details Stores @p level as globalLevel, sets it on every logger, and overrides any threshold set
     *          earlier by setLevel(). A LevelChanged event with the detail `*` is dispatched when
     *          notifications are enabled.
     * @par Algorithm
     * -# Lock `_mutex` exclusively. Store the level in the configuration.
     * -# Set the level on each logger of the map.
     * -# Unlock and dispatch the LevelChanged event.
     * @par Complexity
     * O(L) for L loggers.
     */
    void setGlobalLevel(Level level);

    /**
     * @brief Flushes every logger of the current initialisation.
     * @details Copies the handles under the shared lock, flushes each one outside the lock, then
     *          dispatches a FlushAll event. In asynchronous mode each flush is only queued to the
     *          worker: the call returns first, although records queued before it are written in order.
     * @par Complexity
     * O(L) for L loggers.
     */
    void flushAll();

    /**
     * @brief Creates a LogObserver bound to this manager.
     * @return An owning pointer. The observer removes its subscriptions when it is destroyed.
     * @details Equivalent to `std::make_unique<LogObserver>(*this)`.
     */
    std::unique_ptr<LogObserver> makeObserver();

    /**
     * @brief Registers a log callback. Prefer LogObserver, which removes subscriptions automatically.
     * @param handler      Callback to invoke for each accepted record.
     * @param minLevel     Records below this level are not delivered.
     * @param loggerFilter If not empty, only records of the logger with exactly this name are delivered.
     * @return Id to pass to unsubscribe(). Never 0.
     * @details The callback is copied into the hub and stays there until it is unsubscribed. The record
     *          it receives is valid only during the call. The subscription applies to records of loggers
     *          created with notifications enabled.
     * @warning Anything the callback captures by reference must outlive the subscription.
     * @sa LogObserver::onLog
     */
    SubscriptionId subscribeLog(LogHandler handler,
                                Level minLevel = Level::Trace,
                                std::string loggerFilter = {});

    /**
     * @brief Registers a callback for lifecycle events. Prefer LogObserver.
     * @param handler Callback to invoke for each LogSystemNotification.
     * @return Id to pass to unsubscribe(). Never 0.
     * @sa LogObserver::onSystem
     */
    SubscriptionId subscribeSystem(SystemHandler handler);

    /**
     * @brief Removes a callback.
     * @param id Id returned by subscribeLog() or subscribeSystem().
     * @return true if @p id was registered and is now removed; false otherwise.
     * @details Safe from any thread, including from inside a callback. A dispatch already in progress
     *          completes with its own snapshot; the change takes effect for later records.
     * @note Declared `noexcept`: an allocation failure while the subscription list is copied terminates the program.
     */
    bool unsubscribe(SubscriptionId id) noexcept;

    /**
     * @brief True if at least one callback, log or system, is registered.
     * @return The value of an atomic counter. No lock is taken, so the answer can change right after the call.
     */
    bool hasObservers() const noexcept;

    /**
     * @brief Delivers @p notification to the log callbacks, bypassing the loggers.
     * @param notification Record to deliver. The sinks are not written.
     * @details Does nothing when notifications are disabled in the configuration, or when called from inside a
     *          callback on the same thread. The level and name filters of each subscription still apply.
     */
    void notify(const LogNotification& notification);

private:
    /**
     * @brief Creates the observer hub. Creates no sink or logger.
     * @details The manager stays uninitialised until init() or getLogger(). Called once, by instance().
     */
    LogManager();
    /**
     * @brief Calls shutdown(), swallowing any exception.
     * @details Runs when the singleton is destroyed at program exit.
     */
    ~LogManager();
    /**
     * @brief Not copyable.
     */
    LogManager(const LogManager&) = delete;
    /**
     * @brief Not copy-assignable.
     */
    LogManager& operator=(const LogManager&) = delete;

    /**
     * @brief Transparent hash of string keys.
     * @details Makes `std::string_view` lookups possible in the logger map, so a name can be looked up without building a `std::string`.
     */
    struct NameHash {
        /**
         * @brief Marks the hash as transparent for heterogeneous lookup.
         */
        using is_transparent = void;
        /**
         * @brief Hashes a string view with `std::hash<std::string_view>`.
         * @param s Key to hash.
         * @return The hash value.
         */
        std::size_t operator()(std::string_view s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };
    /**
     * @brief Ordered list of lifecycle events.
     * @details Built while `_mutex` is held and dispatched after it is released, in the order in which the changes happened.
     */
    using Events = std::vector<LogSystemNotification>;
    /**
     * @brief Shared ownership of spdlog's thread pool.
     * @details Loggers hold only weak references, so the copy owned by the manager controls the pool's lifetime.
     */
    using PoolPtr = std::shared_ptr<spdlog::details::thread_pool>;

    /**
     * @brief Shared implementation of init() and tryInit().
     * @param config Configuration to install. Copied.
     * @param error  Output: the reason for a failure. Written only when the function returns false.
     * @return true on success, false on failure.
     * @details Takes the exclusive lock, rejects an explicit second initialisation, calls initLocked(),
     *          and then releases the lock before destroying the retired pool and dispatching the events.
     * @pre None.
     * @post On true, the manager holds @p config. On false, the manager is unchanged.
     */
    bool doInit(const LogConfig& config, LogError& error);
    /**
     * @brief Builds the sinks and installs a configuration.
     * @param config     Configuration to install.
     * @param implicit   True for the consoleOnly configuration created by getLogger().
     * @param events     Output: the SinkAdded and Initialized events, to be dispatched later.
     * @param retiredPool Output: the previous pool, to be destroyed after the lock is released.
     * @pre `_mutex` is held exclusively.
     * @post On return, the manager holds the new configuration, sinks and pool, and the logger map is empty.
     * @throws std::invalid_argument for an invalid sink configuration; spdlog exceptions when a sink
     *         cannot be created. In either case nothing has been committed.
     * @details See the algorithm of init().
     */
    void initLocked(const LogConfig& config, bool implicit, Events& events, PoolPtr& retiredPool);
    /**
     * @brief Creates a logger and registers it in the logger map.
     * @param name   Name of the new logger. It must not already be in the map.
     * @param events Output: receives a LoggerCreated event.
     * @return The new logger.
     * @pre `_mutex` is held exclusively, and @p name is not in `_loggers`.
     * @post The logger is in `_loggers` with the threshold globalLevel and the flush level flushLevel.
     * @details The logger's sink list is a copy of `_sinks`, followed by `_hub` when notifications are
     *          enabled. An asynchronous logger is used when a pool exists.
     */
    std::shared_ptr<spdlog::logger> createLoggerLocked(std::string_view name, Events& events);
    /**
     * @brief Dispatches collected lifecycle events to the observers, when enabled.
     * @param events  Events, in the order in which they happened.
     * @param enabled Notification flag captured under the lock.
     * @pre `_mutex` is not held, because the callbacks may call back into the manager.
     */
    void emit(const Events& events, bool enabled);
    /**
     * @brief Reads the notification flag under the shared lock.
     * @return true if notifications are enabled in the current configuration.
     * @pre `_mutex` is not held by the caller.
     */
    bool notifyEnabled() const;

    /**
     * @brief Copy of the configuration of the current initialisation.
     * @details Provides the global level, the flush level and the notification flag used when loggers are created. Guarded by `_mutex`.
     */
    LogConfig _config;
    /**
     * @brief Loggers of the current initialisation, keyed by name.
     * @details Uses the transparent NameHash, so `string_view` keys can look up entries. Guarded by `_mutex`.
     */
    std::unordered_map<std::string, std::shared_ptr<spdlog::logger>, NameHash, std::equal_to<>> _loggers;
    /**
     * @brief Sinks created by the last init(), shared by all loggers. Cleared by shutdown(). Guarded by `_mutex`.
     */
    std::vector<spdlog::sink_ptr> _sinks;
    /**
     * @brief Asynchronous thread pool, or null in synchronous mode. Owned here; loggers hold only weak references.
     */
    PoolPtr _pool;
    /**
     * @brief Observer hub: a spdlog sink that dispatches records and lifecycle events to subscribers.
     * @details Created once in the constructor and never replaced, so loggers created in any
     *          initialisation can refer to it. It has its own mutex.
     */
    std::shared_ptr<detail::NotificationSink> _hub;
    /**
     * @brief Protects every member above except `_hub`.
     * @details Taken exclusively for changes and shared for lookups.
     */
    mutable std::shared_mutex _mutex;
    /**
     * @brief True between a successful init() (explicit or implicit) and shutdown().
     */
    bool _initialized = false;
    /**
     * @brief True if the current configuration came from getLogger() rather than init(). Allows an explicit init() to replace it.
     */
    bool _implicit = false;
};

} // namespace TK4CPP::Logging
