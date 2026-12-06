/**
 * @file PoolLogger.cpp
 * @brief Implementation of PoolLogger: the line formats, the timestamp, and the stream or sink output.
 * @details The line formats are listed in the file documentation of PoolLogger.h.
 */
#include "TK4CPP/ThreadPool/PoolLogger.h"

#include <chrono>
#include <ctime>
#include <format>
#include <iomanip>
#include <iostream>
#include <sstream>

/**
 * @brief Implementation of the TK4CPP::TP namespace for the logger.
 */
namespace TK4CPP::TP {

/**
 * Helpers private to this translation unit.
 */
namespace {

/**
 * @brief Returns the local time as "YYYY-MM-DD HH:MM:SS.mmm".
 * @details Uses localtime_r on POSIX and localtime_s on Windows, both thread-safe. The millisecond field comes from
 *          the system clock's time since the epoch, modulo one second.
 */
std::string timestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%d %H:%M:%S") << '.' << std::setw(3) << std::setfill('0') << ms;
    return os.str();
}

/**
 * @brief Formats a duration in microseconds as milliseconds with three decimals, with the suffix "ms".
 */
std::string millis(std::chrono::microseconds us) {
    return std::format("{:.3f}ms", static_cast<double>(us.count()) / 1000.0);
}

/**
 * @brief Returns the task's name, or "?" for a null task.
 * @details Returns a reference to either the task's own name or a static string, so the result is valid while the
 *          task is alive, or forever for the static string.
 */
const std::string& nameOf(const std::shared_ptr<ITask>& t) {
    static const std::string unknown = "?";
    return t ? t->name() : unknown;
}

} // namespace

/**
 * @brief Delegates to the two-argument constructor with default options.
 */
PoolLogger::PoolLogger(ThreadPool& pool) : PoolLogger(pool, Options{}) {}

/**
 * @brief Replaces null streams by the standard streams, then subscribes.
 */
PoolLogger::PoolLogger(ThreadPool& pool, Options options) : _opt(std::move(options)) {
    if (!_opt.out) _opt.out = &std::cout;
    if (!_opt.err) _opt.err = &std::cerr;
    subscribe(pool);
}

/**
 * @brief Disconnects every subscription. The Connection destructors would do the same; the explicit loop makes it visible.
 */
PoolLogger::~PoolLogger() {
    for (auto& c : _connections) c.disconnect();
}

/**
 * @brief Forwards to the sink, or formats and writes the line to the stream under the mutex.
 * @details The timestamp is computed before the lock is taken. The newline and the flush are part of the locked
 *          write, so each line appears whole.
 */
void PoolLogger::write(LogLevel level, const std::string& line) {
    if (_opt.sink) {
        _opt.sink(level, line);
        return;
    }
    std::string full = _opt.timestamps ? timestamp() + ' ' + line : line;
    full += '\n';
    std::lock_guard lk(_mutex);
    (level == LogLevel::Error ? *_opt.err : *_opt.out) << full << std::flush;
}

/**
 * @brief Connects the handlers for the categories set in the options.
 * @details Each category block checks its flag with hasCategory() and adds the handlers for its events. Each
 *          handler formats the line and calls write() at the level listed in the file documentation.
 */
void PoolLogger::subscribe(ThreadPool& pool) {
    EventBus& bus = pool.events();

    if (hasCategory(_opt.categories, LogCategory::Tasks)) {
        _connections.push_back(bus.on<TaskSubmittedEvent>([this](const TaskSubmittedEvent& e) {
            write(LogLevel::Debug, std::format("[QUEUE] Task '{}' queued", nameOf(e.task)));
        }));
        _connections.push_back(bus.on<TaskStartedEvent>([this](const TaskStartedEvent& e) {
            write(LogLevel::Debug, std::format("[START] Worker-{} executing '{}'", e.workerId, nameOf(e.task)));
        }));
        _connections.push_back(bus.on<TaskCompletedEvent>([this](const TaskCompletedEvent& e) {
            write(LogLevel::Info, std::format("[DONE] Task '{}' completed in {}", nameOf(e.task), millis(e.elapsed)));
        }));
        _connections.push_back(bus.on<TaskFailedEvent>([this](const TaskFailedEvent& e) {
            write(LogLevel::Error, std::format("[ERROR] Task '{}' failed: {}", nameOf(e.task), e.errorMessage));
        }));
        _connections.push_back(bus.on<TaskCancelledEvent>([this](const TaskCancelledEvent& e) {
            write(LogLevel::Info, std::format("[CANCEL] Task '{}' cancelled", nameOf(e.task)));
        }));
        _connections.push_back(bus.on<TaskRejectedEvent>([this](const TaskRejectedEvent& e) {
            write(LogLevel::Error, std::format("[REJECT] Task '{}' rejected: {}", nameOf(e.task), toString(e.reason)));
        }));
    }

    if (hasCategory(_opt.categories, LogCategory::Workers)) {
        _connections.push_back(bus.on<WorkerStartedEvent>([this](const WorkerStartedEvent& e) {
            write(LogLevel::Debug, std::format("[WORKER] Worker-{} started", e.workerId));
        }));
        _connections.push_back(bus.on<WorkerStoppedEvent>([this](const WorkerStoppedEvent& e) {
            write(LogLevel::Debug, std::format("[WORKER] Worker-{} stopped ({} tasks run)", e.workerId, e.tasksCompleted));
        }));
    }

    if (hasCategory(_opt.categories, LogCategory::Pool)) {
        _connections.push_back(bus.on<PoolStartedEvent>([this](const PoolStartedEvent& e) {
            write(LogLevel::Info, std::format("[POOL] Started with {} workers", e.idleWorkers + e.activeWorkers));
        }));
        _connections.push_back(bus.on<PoolScaledUpEvent>([this](const PoolScaledUpEvent& e) {
            write(LogLevel::Info, std::format("[SCALE] Scaled up to {} workers", e.newWorkerCount));
        }));
        _connections.push_back(bus.on<PoolScaledDownEvent>([this](const PoolScaledDownEvent& e) {
            write(LogLevel::Info, std::format("[SCALE] Scaled down ({} worker(s) retired)", e.removedWorkers));
        }));
        _connections.push_back(bus.on<PoolShutdownEvent>([this](const PoolShutdownEvent& e) {
            write(LogLevel::Info, std::format("[SHUTDOWN] {} shutdown (pending at call: {})",
                                              e.graceful ? "Graceful" : "Immediate", e.pendingTasks));
        }));
    }
}

} // namespace TK4CPP::TP
