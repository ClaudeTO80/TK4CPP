/**
 * @file PoolLogger.h
 * @brief Observer that prints pool events to streams or to a user supplied sink.
 * @details
 * PoolLogger turns the events of one pool into text lines. Each line is either written to the output and error
 * streams, or handed to a user callback (Options::sink) for forwarding to another logging framework.
 *
 * The line formats, by event (the logger's categories decide which ones are subscribed):
 *
 * | Category | Event | Level | Line |
 * |---|---|---|---|
 * | Tasks | TaskSubmittedEvent | Debug | `[QUEUE] Task '{name}' queued` |
 * | Tasks | TaskStartedEvent | Debug | `[START] Worker-{id} executing '{name}'` |
 * | Tasks | TaskCompletedEvent | Info | `[DONE] Task '{name}' completed in {ms}ms` |
 * | Tasks | TaskFailedEvent | Error | `[ERROR] Task '{name}' failed: {message}` |
 * | Tasks | TaskCancelledEvent | Info | `[CANCEL] Task '{name}' cancelled` |
 * | Tasks | TaskRejectedEvent | Error | `[REJECT] Task '{name}' rejected: {reason}` |
 * | Workers | WorkerStartedEvent | Debug | `[WORKER] Worker-{id} started` |
 * | Workers | WorkerStoppedEvent | Debug | `[WORKER] Worker-{id} stopped ({n} tasks run)` |
 * | Pool | PoolStartedEvent | Info | `[POOL] Started with {n} workers` |
 * | Pool | PoolScaledUpEvent | Info | `[SCALE] Scaled up to {n} workers` |
 * | Pool | PoolScaledDownEvent | Info | `[SCALE] Scaled down ({n} worker(s) retired)` |
 * | Pool | PoolShutdownEvent | Info | `[SHUTDOWN] Graceful or Immediate shutdown (pending at call: {n})` |
 *
 * The task name is `?` when the event carries no task. The duration is printed with three decimals.
 */
#pragma once

#include "Export.h"
#include "ThreadPool.h"

#include <functional>
#include <iosfwd>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief Namespace of the ThreadPool module (see the module overview in ThreadPool.h).
 */
namespace TK4CPP::TP {

/**
 * @brief Severity passed to a PoolLogger sink.
 * @details
 * - Debug: queue, start and worker lines.
 * - Info: completion, cancellation, pool and scaling lines.
 * - Error: failure and rejection lines.
 *
 * With stream output, Error lines go to Options::err and all other lines go to Options::out. The level is not a
 * filter: every subscribed line is written, whatever its level.
 */
enum class LogLevel { Debug, Info, Error };

/**
 * @brief Event groups a PoolLogger can report (bit mask).
 * @details Combine them with operator|, and test them with hasCategory(). Default for Options::categories is
 *          Tasks | Pool.
 */
enum class LogCategory : unsigned {
    Tasks   = 1u << 0,  ///< queued / started / completed / failed / cancelled / rejected
    Workers = 1u << 1,  ///< worker started / stopped
    Pool    = 1u << 2,  ///< pool started / scaling / shutdown
    /// All event groups.
    All     = Tasks | Workers | Pool
};

/**
 * @brief Bitwise OR of two categories.
 * @param a First category.
 * @param b Second category.
 * @return The union of the two masks.
 */
[[nodiscard]] constexpr LogCategory operator|(LogCategory a, LogCategory b) noexcept {
    return static_cast<LogCategory>(static_cast<unsigned>(a) | static_cast<unsigned>(b));
}
/**
 * @brief Tells whether a mask contains a category.
 * @param mask The mask to test.
 * @param c The category to look for.
 * @return true if the bits of @p c are set in @p mask (at least one of them, when @p c is a combination).
 */
[[nodiscard]] constexpr bool hasCategory(LogCategory mask, LogCategory c) noexcept {
    return (static_cast<unsigned>(mask) & static_cast<unsigned>(c)) != 0;
}

/**
 * @brief Logs the events of one ThreadPool.
 * @details
 * Each line is written atomically to the stream: the formatted text is built first, then written under the
 * logger's mutex and flushed, so lines from different threads do not interleave. Output goes to Options::out
 * and Options::err, or to Options::sink when a sink is set. The line formats are listed in the file
 * documentation.
 *
 * The logger subscribes in its constructor and unsubscribes in its destructor. To forward to another logging
 * framework, set Options::sink.
 *
 * @warning When Options::sink is set, it is called without the logger's mutex, so from several threads at
 *          once. It must be thread-safe, or it serialises its own calls.
 * @warning Stream and file pointers in Options are not owned. They must outlive the logger.
 */
class TK4CPP_TP_API PoolLogger {
public:
    /**
     * @brief Callback that receives one formatted line, without a trailing newline and without a timestamp.
     * @details The string view is valid only for the duration of the call.
     */
    using Sink = std::function<void(LogLevel, std::string_view)>;

    /**
     * @brief Settings of a PoolLogger. All fields have usable defaults.
     * @details A default-constructed Options writes to std::cout and std::cerr, without timestamps, for the
     *          Tasks and Pool categories.
     */
    struct Options {
        std::ostream* out        = nullptr;  ///< Info lines; nullptr = std::cout.
        std::ostream* err        = nullptr;  ///< Error lines; nullptr = std::cerr.
        bool          timestamps = false;    ///< Prefix streamed lines with local time.
        LogCategory   categories = LogCategory::Tasks | LogCategory::Pool;
        Sink          sink;                  ///< When set, replaces the streams.
    };

    /**
     * @brief Subscribes to @p pool with the default Options.
     * @param pool Pool to watch. The logger does not keep a reference to it.
     * @post Subscriptions for the Tasks and Pool categories are connected.
     */
    explicit PoolLogger(ThreadPool& pool);
    /**
     * @brief Subscribes to @p pool with the given Options.
     * @details Null out and err are replaced by std::cout and std::cerr. The sink, if set, is used instead of both streams.
     * @param pool Pool to watch.
     * @param options Output and filter settings. Moved into the logger.
     * @post Subscriptions are connected for the categories in options.categories.
     */
    PoolLogger(ThreadPool& pool, Options options);
    /**
     * @brief Disconnects every subscription. Waits for handlers in flight on other threads.
     */
    ~PoolLogger();

    /**
     * @brief Copying is forbidden: the handlers capture `this`.
     */
    PoolLogger(const PoolLogger&) = delete;
    /**
     * @brief Copy assignment is forbidden, for the same reason.
     */
    PoolLogger& operator=(const PoolLogger&) = delete;

private:
    /**
     * @brief Connects the handlers for the categories in the options.
     * @details Each category adds its own handlers. The lambdas capture `this`, and the connections are stored in
     *          _connections, so the destructor can disconnect them.
     * @param pool Pool whose bus is used.
     */
    void subscribe(ThreadPool& pool);
    /**
     * @brief Writes one formatted line to the sink or to the output stream.
     * @details With a sink, the line is passed on unchanged and without a timestamp, and the logger's mutex is
     *          not taken. With streams, a local time prefix is added if timestamps are enabled, then a newline is
     *          appended. The write is done under the mutex and flushed. Error lines go to err, the others to out.
     * @param level Severity of the line.
     * @param line Text of the line, without a newline.
     */
    void write(LogLevel level, const std::string& line);

    /// Settings, with the null streams replaced by the standard streams.
    Options                 _opt;
    /// Serialises stream writes. Not used for the sink.
    std::mutex              _mutex;
    /// The subscriptions. Disconnected by the destructor.
    std::vector<Connection> _connections;
};

} // namespace TK4CPP::TP
