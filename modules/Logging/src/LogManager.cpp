/**
 * @file LogManager.cpp
 * @brief Implementation of LogManager: initialisation, logger registry, levels, shutdown and observer forwarding.
 * @details Lock discipline: `_mutex` is taken exclusively for changes and shared for lookups. Lifecycle
 *          events are collected under the lock and dispatched after it is released, so callbacks may
 *          call back into the manager. Objects whose destructors block (the thread pool) are destroyed
 *          outside the lock as well.
 */

#include "TK4CPP/Logging/LogManager.h"

#include <algorithm>
#include <stdexcept>

#include "spdlog/async.h"
#include "spdlog/sinks/basic_file_sink.h"
#include "spdlog/sinks/daily_file_sink.h"
#include "spdlog/sinks/rotating_file_sink.h"
#include "spdlog/sinks/stdout_color_sinks.h"
#if !defined(_WIN32)
    #include "spdlog/sinks/syslog_sink.h"
#endif

#include "NotificationSink.h"

namespace TK4CPP::Logging {

/**
 * @brief Internal helpers of the manager: sink construction and argument checks.
 */
namespace {

/**
 * @brief Shorthand for the lifecycle event kind.
 */
using Event = LogSystemNotification::Event;

/**
 * @brief Throws if a file based sink has no path.
 * @param sc Sink configuration to check.
 * @throws std::invalid_argument if `sc.filePath` is empty. The message names the sink.
 */
void requirePath(const SinkConfig& sc) {
    if (sc.filePath.empty())
        throw std::invalid_argument("sink '" + sc.name + "' requires a file path");
}

/**
 * @brief Creates the spdlog sink described by @p sc and applies its level and pattern.
 * @param sc  Sink configuration.
 * @param cfg Global configuration, which supplies the default pattern.
 * @return The new sink. It is not yet attached to any logger.
 * @throws std::invalid_argument for a file kind without a path, a Custom sink without an object, or Syslog on Windows.
 * @throws spdlog::spdlog_ex (a std::exception) if a file cannot be opened. doInit() maps it to SinkCreationFailed.
 * @par Algorithm
 * -# Switch on SinkConfig::type and build the spdlog sink. File kinds check the path first (requirePath()).
 *    Custom uses the shared object as it is, and fails if it is null.
 * -# Set the sink's threshold to toSpdLevel(sc.level). This also applies to a Custom object the caller owns.
 * -# Pattern: if `sc.pattern` is non-empty, set it. Otherwise, if the kind is not Custom and
 *    `cfg.globalPattern` is non-empty, set that. Otherwise keep the sink's own pattern.
 */
spdlog::sink_ptr makeSink(const SinkConfig& sc, const LogConfig& cfg) {
    spdlog::sink_ptr sink;

    switch (sc.type) {
    case SinkConfig::Type::Console:
        sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
        break;
    case SinkConfig::Type::File:
        requirePath(sc);
        sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(sc.filePath, false);
        break;
    case SinkConfig::Type::RotatingFile:
        requirePath(sc);
        sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
            sc.filePath, sc.maxFileSize, sc.maxFiles);
        break;
    case SinkConfig::Type::DailyFile:
        requirePath(sc);
        sink = std::make_shared<spdlog::sinks::daily_file_sink_mt>(
            sc.filePath, sc.rotationHour, sc.rotationMinute);
        break;
    case SinkConfig::Type::Syslog:
#if !defined(_WIN32)
        sink = std::make_shared<spdlog::sinks::syslog_sink_mt>(
            sc.name.empty() ? "tk4cpp" : sc.name, 0, LOG_USER, true);
        break;
#else
        throw std::invalid_argument("syslog sinks are not available on Windows");
#endif
    case SinkConfig::Type::Custom:
        if (!sc.customSink)
            throw std::invalid_argument("sink '" + sc.name + "' is Custom but has no customSink");
        sink = sc.customSink;
        break;
    }

    sink->set_level(detail::toSpdLevel(sc.level));
    if (!sc.pattern.empty())
        sink->set_pattern(sc.pattern);
    else if (sc.type != SinkConfig::Type::Custom && !cfg.globalPattern.empty())
        sink->set_pattern(cfg.globalPattern);
    return sink;
}

} // namespace

/**
 * @brief Creates the observer hub. Creates no sink or logger.
 * @details Called once, from instance().
 */
LogManager::LogManager() : _hub(std::make_shared<detail::NotificationSink>()) {}

/**
 * @brief Calls shutdown(), swallowing any exception.
 */
LogManager::~LogManager() {
    try {
        shutdown();
    } catch (...) {
    }
}

/**
 * @brief Returns the process-wide instance. See LogManager::instance() in LogManager.h.
 * @return A reference to the single instance.
 */
LogManager& LogManager::instance() {
    static LogManager inst;
    return inst;
}

// ── Initialisation ───────────────────────────────────────────────────────────

/**
 * @brief Builds the sinks and installs a configuration. See the algorithm of LogManager::init().
 * @pre `_mutex` is held exclusively.
 * @throws std::invalid_argument, or a spdlog exception, when a sink cannot be built. Nothing is committed in that case.
 * @par Complexity
 * O(k) for k sinks.
 */
void LogManager::initLocked(const LogConfig& config, bool implicit, Events& events, PoolPtr& retiredPool) {
    // Build everything first (this may throw) and commit only when it all worked.
    std::vector<spdlog::sink_ptr> sinks;
    sinks.reserve(config.sinks.size());
    for (const auto& sc : config.sinks) {
        sinks.push_back(makeSink(sc, config));
        events.emplace_back(Event::SinkAdded, sc.name);
    }

    PoolPtr pool;
    if (config.asyncQueue)
        pool = std::make_shared<spdlog::details::thread_pool>(std::max<std::size_t>(config.asyncQueueSize, 1), 1);

    _config = config;
    _sinks = std::move(sinks);
    _loggers.clear();
    retiredPool = std::move(_pool);
    _pool = std::move(pool);
    _initialized = true;
    _implicit = implicit;
    events.emplace_back(Event::Initialized, "LogManager");
}

/**
 * @brief Implements init() and tryInit().
 * @details Holds the exclusive lock across initLocked(). Destroys the retired pool and dispatches
 *          the events after the lock is released.
 * @return true on success.
 */
bool LogManager::doInit(const LogConfig& config, LogError& error) {
    Events events;
    PoolPtr retiredPool; // destroyed after the lock is released (its destructor joins a thread)
    {
        std::unique_lock lock(_mutex);
        if (_initialized && !_implicit) {
            error = {LogError::Code::AlreadyInitialized, "LogManager::init() called more than once"};
            return false;
        }
        try {
            initLocked(config, false, events, retiredPool);
        } catch (const std::invalid_argument& e) {
            error = {LogError::Code::InvalidConfig, e.what()};
            return false;
        } catch (const std::exception& e) {
            error = {LogError::Code::SinkCreationFailed, e.what()};
            return false;
        }
    }
    retiredPool.reset();
    emit(events, config.notifyEnabled);
    return true;
}

/**
 * @brief Throwing initialisation. See LogManager::init() in LogManager.h.
 * @throws std::runtime_error with the LogError message if doInit() fails.
 */
void LogManager::init(const LogConfig& config) {
    LogError error{};
    if (!doInit(config, error))
        throw std::runtime_error(error.message);
}

#if defined(__cpp_lib_expected)
/**
 * @brief Non-throwing initialisation. See LogManager::tryInit() in LogManager.h.
 * @return Nothing on success, or the LogError of the failure.
 */
std::expected<void, LogError> LogManager::tryInit(const LogConfig& config) {
    LogError error{};
    if (!doInit(config, error))
        return std::unexpected(std::move(error));
    return {};
}
#endif

/**
 * @brief See LogManager::isInitialized().
 * @return true if initialised, under the shared lock.
 */
bool LogManager::isInitialized() const {
    std::shared_lock lock(_mutex);
    return _initialized;
}

// ── Loggers ──────────────────────────────────────────────────────────────────

/**
 * @brief Creates a logger and registers it. See LogManager::createLoggerLocked() in LogManager.h.
 * @details Steps:
 * -# Copy `_sinks` into the logger's sink list.
 * -# If notifications are enabled, append `_hub`, so it comes last.
 * -# Build an async logger on `_pool` if a pool exists, else a synchronous logger. Both use the
 *    blocking overflow policy.
 * -# Set the logger threshold to globalLevel and the flush level to flushLevel.
 * -# Store the logger in `_loggers` and add a LoggerCreated event.
 * The logger is not added to spdlog's global registry: see getLogger().
 */
std::shared_ptr<spdlog::logger> LogManager::createLoggerLocked(std::string_view name, Events& events) {
    std::vector<spdlog::sink_ptr> sinks = _sinks;
    if (_config.notifyEnabled)
        sinks.push_back(_hub);

    std::shared_ptr<spdlog::logger> logger;
    if (_pool) {
        logger = std::make_shared<spdlog::async_logger>(
            std::string(name), sinks.begin(), sinks.end(), _pool, spdlog::async_overflow_policy::block);
    } else {
        logger = std::make_shared<spdlog::logger>(std::string(name), sinks.begin(), sinks.end());
    }
    logger->set_level(detail::toSpdLevel(_config.globalLevel));
    logger->flush_on(detail::toSpdLevel(_config.flushLevel));

    // Not registered in spdlog's global registry: registering would overwrite the
    // per-sink patterns and would make spdlog::shutdown() affect unrelated loggers.
    _loggers.emplace(std::string(name), logger);
    events.emplace_back(Event::LoggerCreated, std::string(name));
    return logger;
}

/**
 * @brief Returns the logger called @p name, creating it on first use.
 * @details See the algorithm in LogManager.h. The fast path takes the shared lock only; creation
 *          takes the exclusive lock, and events are dispatched after it is released.
 * @return The shared handle.
 * @par Complexity
 * Average O(1) for an existing name; O(k) for creation with k sinks.
 */
std::shared_ptr<spdlog::logger> LogManager::getLogger(std::string_view name) {
    {
        std::shared_lock lock(_mutex);
        if (_initialized) {
            if (const auto it = _loggers.find(name); it != _loggers.end())
                return it->second;
        }
    }

    Events events;
    PoolPtr retiredPool;
    std::shared_ptr<spdlog::logger> logger;
    bool notify = false;
    {
        std::unique_lock lock(_mutex);
        if (!_initialized)
            initLocked(LogConfig::consoleOnly(), true, events, retiredPool);
        if (const auto it = _loggers.find(name); it != _loggers.end())
            logger = it->second; // created by another thread in the meantime
        else
            logger = createLoggerLocked(name, events);
        notify = _config.notifyEnabled;
    }
    retiredPool.reset();
    emit(events, notify);
    return logger;
}

/**
 * @brief Reads the notification flag under the shared lock.
 * @return true if notifications are enabled.
 */
bool LogManager::notifyEnabled() const {
    std::shared_lock lock(_mutex);
    return _config.notifyEnabled;
}

/**
 * @brief Sets the threshold of one logger, creating the logger if needed.
 * @details Calls getLogger(), which may initialise the manager implicitly, then sets the level on that
 *          logger only. Dispatches a LevelChanged event with the logger name when notifications are enabled.
 */
void LogManager::setLevel(std::string_view loggerName, Level level) {
    getLogger(loggerName)->set_level(detail::toSpdLevel(level));
    if (notifyEnabled())
        _hub->dispatch(LogSystemNotification(Event::LevelChanged, std::string(loggerName)));
}

/**
 * @brief Stores the global level and applies it to every existing logger.
 * @details Under the exclusive lock: stores `_config.globalLevel`, then calls set_level() on each
 *          logger of the map. Dispatches a LevelChanged event with detail `*` after unlocking.
 * @par Complexity
 * O(L) for L loggers.
 */
void LogManager::setGlobalLevel(Level level) {
    bool notify = false;
    {
        std::unique_lock lock(_mutex);
        _config.globalLevel = level;
        for (auto& [name, logger] : _loggers)
            logger->set_level(detail::toSpdLevel(level));
        notify = _config.notifyEnabled;
    }
    emit({LogSystemNotification(Event::LevelChanged, "*")}, notify);
}

/**
 * @brief Flushes every logger of the current initialisation.
 * @details Copies the handles under the shared lock, flushes them outside the lock, then dispatches a
 *          FlushAll event. Asynchronous flushes are queued, not awaited.
 * @par Complexity
 * O(L) for L loggers.
 */
void LogManager::flushAll() {
    std::vector<std::shared_ptr<spdlog::logger>> loggers;
    bool notify = false;
    {
        std::shared_lock lock(_mutex);
        loggers.reserve(_loggers.size());
        for (const auto& [name, logger] : _loggers)
            loggers.push_back(logger);
        notify = _config.notifyEnabled;
    }
    for (const auto& logger : loggers)
        logger->flush();
    emit({LogSystemNotification(Event::FlushAll)}, notify);
}

/**
 * @brief Shuts the manager down. See the algorithm in LogManager::shutdown() in LogManager.h.
 * @details The pool is taken out of the manager under the lock, and destroyed after the copied
 *          logger handles are released. Destroying the pool joins its workers, so the queue is fully drained first.
 * @par Complexity
 * O(L + q): L loggers flushed, q queued records drained.
 */
void LogManager::shutdown() {
    std::vector<std::shared_ptr<spdlog::logger>> loggers;
    PoolPtr pool;
    bool notify = false;
    {
        std::unique_lock lock(_mutex);
        if (!_initialized)
            return;
        loggers.reserve(_loggers.size());
        for (const auto& [name, logger] : _loggers)
            loggers.push_back(logger);
        pool = std::move(_pool);
        notify = _config.notifyEnabled;
        _loggers.clear();
        _sinks.clear();
        _initialized = false;
        _implicit = false;
    }

    Events events;
    for (const auto& logger : loggers) {
        logger->flush();
        events.emplace_back(Event::LoggerDestroyed, logger->name());
    }
    loggers.clear();
    // Destroying the pool drains the queue, so every record has reached the sinks
    // (and the observers) before the Shutdown event is emitted.
    pool.reset();
    events.emplace_back(Event::Shutdown, "LogManager");
    emit(events, notify);
}

// ── Observers ────────────────────────────────────────────────────────────────

/**
 * @brief Creates a LogObserver bound to this manager.
 * @return An owning pointer.
 */
std::unique_ptr<LogObserver> LogManager::makeObserver() {
    return std::make_unique<LogObserver>(*this);
}

/**
 * @brief Forwards to the hub. See LogManager::subscribeLog() in LogManager.h.
 * @return The subscription id.
 */
SubscriptionId LogManager::subscribeLog(LogHandler handler, Level minLevel, std::string loggerFilter) {
    return _hub->addLog(std::move(handler), minLevel, std::move(loggerFilter));
}

/**
 * @brief Forwards to the hub. See LogManager::subscribeSystem() in LogManager.h.
 * @return The subscription id.
 */
SubscriptionId LogManager::subscribeSystem(SystemHandler handler) {
    return _hub->addSystem(std::move(handler));
}

/**
 * @brief Forwards to the hub. See LogManager::unsubscribe() in LogManager.h.
 * @return true if the id existed.
 */
bool LogManager::unsubscribe(SubscriptionId id) noexcept {
    return _hub->remove(id);
}

/**
 * @brief Forwards to the hub. See LogManager::hasObservers() in LogManager.h.
 * @return true if at least one callback is registered.
 */
bool LogManager::hasObservers() const noexcept {
    return _hub->hasSubscribers();
}

/**
 * @brief Delivers a notification to the log callbacks, bypassing the loggers. See LogManager::notify() in LogManager.h.
 * @details Does nothing when notifications are disabled in the configuration.
 */
void LogManager::notify(const LogNotification& notification) {
    if (notifyEnabled())
        _hub->dispatch(notification);
}

/**
 * @brief Dispatches lifecycle events to the hub, in order, when enabled.
 * @pre `_mutex` is not held.
 */
void LogManager::emit(const Events& events, bool enabled) {
    if (!enabled)
        return;
    for (const auto& e : events)
        _hub->dispatch(e);
}

} // namespace TK4CPP::Logging
