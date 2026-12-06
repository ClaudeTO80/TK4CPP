/**
 * @file Observers.cpp
 * @brief Implementation of MetricsCollector, RetryHandler and FileLogger.
 * @details Each observer's handlers run on the thread that emitted the event. Their state is protected by a
 *          mutex inside the observer. The algorithms are described in Observers.h.
 */
#include "TK4CPP/ThreadPool/Observers.h"

#include <algorithm>
#include <stdexcept>

/**
 * @brief Implementation of the TK4CPP::TP namespace for the observers.
 */
namespace TK4CPP::TP {

// ───────────────────────────── MetricsCollector ─────────────────────────────

/**
 * @brief Connects the seven handlers that update the counters.
 * @details The handlers are stored in _connections. The TaskSubmittedEvent handler runs before the push, so a
 *          rejection always follows its submission in the same collector, unless the collector was created in
 *          between (see the warning in MetricsCollector).
 */
MetricsCollector::MetricsCollector(ThreadPool& pool) {
    EventBus& bus = pool.events();

    // Attempted = every TaskSubmitted; rejected ones are subtracted by TaskRejected.
    _connections.push_back(bus.on<TaskSubmittedEvent>([this](const TaskSubmittedEvent&) {
        std::lock_guard lk(_mutex);
        ++_m.totalSubmitted;
    }));
    _connections.push_back(bus.on<TaskRejectedEvent>([this](const TaskRejectedEvent&) {
        std::lock_guard lk(_mutex);
        --_m.totalSubmitted;
        ++_m.totalRejected;
    }));
    _connections.push_back(bus.on<TaskCompletedEvent>([this](const TaskCompletedEvent& e) {
        std::lock_guard lk(_mutex);
        ++_m.totalCompleted;
        _m.totalExecutionTime += e.elapsed;
        _m.maxExecutionTime = std::max(_m.maxExecutionTime, e.elapsed);
        _m.avgExecutionTime = _m.totalExecutionTime / static_cast<long long>(_m.totalCompleted);
    }));
    _connections.push_back(bus.on<TaskFailedEvent>([this](const TaskFailedEvent&) {
        std::lock_guard lk(_mutex);
        ++_m.totalFailed;
    }));
    _connections.push_back(bus.on<TaskCancelledEvent>([this](const TaskCancelledEvent&) {
        std::lock_guard lk(_mutex);
        ++_m.totalCancelled;
    }));
    _connections.push_back(bus.on<WorkerStartedEvent>([this](const WorkerStartedEvent&) {
        std::lock_guard lk(_mutex);
        _m.peakWorkers = std::max(_m.peakWorkers, ++_aliveWorkers);
    }));
    _connections.push_back(bus.on<WorkerStoppedEvent>([this](const WorkerStoppedEvent&) {
        std::lock_guard lk(_mutex);
        if (_aliveWorkers > 0) --_aliveWorkers;
    }));
}

/**
 * @brief Copies the counters under the mutex.
 */
MetricsCollector::Metrics MetricsCollector::getMetrics() const {
    std::lock_guard lk(_mutex);
    return _m;
}

/**
 * @brief Assigns a fresh Metrics value and sets the peak to the current alive count, under the mutex.
 */
void MetricsCollector::reset() {
    std::lock_guard lk(_mutex);
    _m = Metrics{};
    _m.peakWorkers = _aliveWorkers;
}

// ───────────────────────────── RetryHandler ─────────────────────────────

/**
 * @brief Stores the pool and the retry limit, and connects the three handlers.
 */
RetryHandler::RetryHandler(ThreadPool& pool, std::size_t maxRetries)
    : _pool(pool), _maxRetries(maxRetries)
{
    EventBus& bus = pool.events();
    _connections.push_back(bus.on<TaskFailedEvent>([this](const TaskFailedEvent& e) { onFailed(e); }));
    _connections.push_back(bus.on<TaskCompletedEvent>([this](const TaskCompletedEvent& e) { onSettled(e); }));
    _connections.push_back(bus.on<TaskCancelledEvent>([this](const TaskCancelledEvent& e) { onSettled(e); }));
}

/**
 * @brief Implements the failure algorithm: budget check and attempt count under the mutex, then submit().
 * @details The mutex is released before submit(), because submit() emits events, and a handler for those events
 *          could take this observer's mutex again. The mutex is re-taken afterwards to record the result.
 */
void RetryHandler::onFailed(const TaskFailedEvent& e) {
    if (!e.task) return;
    {
        std::lock_guard lk(_mutex);
        std::size_t& attempts = _attempts[e.task.get()];
        if (attempts >= _maxRetries) {
            _attempts.erase(e.task.get());
            ++_exhausted;
            return;
        }
        ++attempts;
    }
    // Outside the lock: submit() emits events and may take other locks.
    if (_pool.submit(e.task)) {
        std::lock_guard lk(_mutex);
        ++_performed;
    } else {
        std::lock_guard lk(_mutex);
        _attempts.erase(e.task.get());
    }
}

/**
 * @brief Erases the attempt entry for the task, under the mutex.
 */
void RetryHandler::onSettled(const TaskEvent& e) {
    if (!e.task) return;
    std::lock_guard lk(_mutex);
    _attempts.erase(e.task.get());
}

/**
 * @brief Reads the performed counter under the mutex.
 */
std::size_t RetryHandler::retriesPerformed() const {
    std::lock_guard lk(_mutex);
    return _performed;
}

/**
 * @brief Reads the exhausted counter under the mutex.
 */
std::size_t RetryHandler::retriesExhausted() const {
    std::lock_guard lk(_mutex);
    return _exhausted;
}

// ───────────────────────────── FileLogger ─────────────────────────────

/**
 * Helpers private to this translation unit.
 */
namespace {

/**
 * @brief Opens @p filename in append mode, or throws.
 * @details Returns the stream by value. The stream is moved out, and a moved-to std::ofstream stays open.
 * @param filename Path to open.
 * @return The open stream.
 * @throws std::runtime_error if the file cannot be opened.
 */
std::ofstream openOrThrow(const std::string& filename) {
    std::ofstream f(filename, std::ios::out | std::ios::app);
    if (!f.is_open()) throw std::runtime_error("Cannot open log file: " + filename);
    return f;
}

/**
 * @brief Builds the PoolLogger options for file output: both streams are the file, timestamps are on.
 * @param f The output file. Must outlive the logger.
 * @param categories Event groups to record.
 * @return The options.
 */
PoolLogger::Options fileOptions(std::ofstream& f, LogCategory categories) {
    PoolLogger::Options o;
    o.out = &f;
    o.err = &f;
    o.timestamps = true;
    o.categories = categories;
    return o;
}

} // namespace

/**
 * @brief Opens the file (throwing on failure) and then constructs the PoolLogger that writes to it.
 * @details The member initialisation order (file before logger) is what lets fileOptions() take a reference
 *          to the already opened stream.
 */
FileLogger::FileLogger(ThreadPool& pool, const std::string& filename, LogCategory categories)
    : _file(openOrThrow(filename))
    , _logger(pool, fileOptions(_file, categories))
{}

/**
 * @brief Default destructor. The logger is destroyed before the file, because of the member order.
 */
FileLogger::~FileLogger() = default;

} // namespace TK4CPP::TP
