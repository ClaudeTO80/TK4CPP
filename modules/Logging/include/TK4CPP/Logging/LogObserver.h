#pragma once

/**
 * @file LogObserver.h
 * @brief RAII helper to subscribe callbacks to the log stream.
 * @details Declares LogObserver, the handler type aliases and the forwarding functions. An
 *          observer records the subscription ids it obtains from LogManager and removes them all
 *          when it is destroyed.
 */

#include <string>
#include <vector>

#include "TK4CPP/Logging/LogLevel.h"
#include "TK4CPP/Logging/LogNotification.h"

namespace TK4CPP::Logging {

/**
 * @brief Forward declaration of LogManager, to avoid including its header here.
 */
class LogManager;

/**
 * @brief Owns a set of subscriptions on a LogManager and removes them on destruction.
 * @details Observers are built on the hub sink of the manager (see src/NotificationSink.h). The hub
 *          is attached to every logger created while notifications are enabled. A log callback
 *          runs on the thread that emitted the record, or on the spdlog worker thread in
 *          asynchronous mode, after the logger threshold check.
 * @dot
 * digraph ObserverFlow {
 *   rankdir=LR;
 *   node [shape=box, fontsize=10];
 *   log    [label="LL_* macro or spdlog call"];
 *   gate   [label="logger threshold\n(should_log)", shape=diamond];
 *   hub    [label="NotificationSink (hub)\nsink level: trace"];
 *   snap   [label="subscription snapshot\n(copy-on-write)"];
 *   filt   [label="min level and\nlogger name filter", shape=diamond];
 *   cb     [label="log callback\n(exceptions swallowed)"];
 *   mgr    [label="LogManager::init, getLogger,\nsetLevel, shutdown, ..."];
 *   sys    [label="system callback"];
 *   notify [label="LogManager::notify(record)"];
 *   log -> gate [label="record"];
 *   gate -> hub [label="accepted"];
 *   hub -> snap [label="take snapshot"];
 *   snap -> filt [label="each log entry"];
 *   filt -> cb [label="matches"];
 *   notify -> snap [label="bypasses loggers"];
 *   mgr -> snap [label="lifecycle event"];
 *   snap -> sys [label="each system entry"];
 * }
 * @enddot
 * @par Delivery rules
 * A log callback with minimum level \f$ m \f$ and filter \f$ f \f$ receives a record \f$ r \f$ with
 * level \f$ l_r \f$ and logger name \f$ n_r \f$ when
 * \f[ l_r \ge m \;\land\; \bigl(f = \varnothing \;\lor\; f = n_r\bigr) \f]
 * Records below the logger threshold never reach the hub. The hub itself has no threshold of its
 * own: its sink level is spdlog's default, trace. Every system callback receives every lifecycle
 * event, in subscription order, with no filter.
 * @par Callback rules
 * - Callbacks must not throw. An exception is caught and discarded, so a faulty callback does not
 *   affect the others or the logging call.
 * - Within one thread's dispatch, records and events produced by callbacks on that thread are not
 *   delivered to callbacks again. This guard stops recursion in synchronous mode. In asynchronous
 *   mode it does not apply to the queued record: see the warning below.
 * - A callback may call unsubscribeAll() on its own observer, and may subscribe other callbacks.
 * @warning unsubscribeAll() and the destructor do not wait for a callback that is already running
 *          on another thread. A by-value capture is kept alive by the dispatch snapshot until that
 *          dispatch ends. A reference, a pointer, or an object outside the callback must outlive
 *          any invocation.
 * @warning In asynchronous mode the callbacks run on the single worker thread, which is also the
 *          only consumer of the queue. A callback that logs while the queue is full blocks forever,
 *          because the worker that would free a slot is the caller. A callback that logs
 *          unconditionally also feeds itself: each record it produces is delivered to it again on a
 *          later pass. Derived from reading src/NotificationSink.cpp and spdlog's async logger; not
 *          verified by a test.
 * @note Not thread safe: configure the observer from one thread.
 */
class LogObserver {
public:
    /**
     * @brief Alias of Logging::LogHandler, for convenience inside observers.
     */
    using LogHandler = Logging::LogHandler;
    /**
     * @brief Alias of Logging::SystemHandler, for convenience inside observers.
     */
    using SystemHandler = Logging::SystemHandler;

    /**
     * @brief Creates an observer bound to @p manager.
     * @param manager Manager whose hub holds the subscriptions. It must outlive this object.
     * @details Stores a reference only; no subscription is made until onLog() or onSystem() is called.
     */
    explicit LogObserver(LogManager& manager);

    /**
     * @brief Removes every subscription made through this object.
     * @details Equivalent to unsubscribeAll(). It does not wait for callbacks already running on other threads.
     */
    ~LogObserver();

    /**
     * @brief Not copyable: each object owns its subscription ids.
     */
    LogObserver(const LogObserver&) = delete;
    /**
     * @brief Not copy-assignable.
     */
    LogObserver& operator=(const LogObserver&) = delete;

    /**
     * @brief Subscribes @p handler to log records.
     * @param handler      Callback to invoke for each accepted record.
     * @param minLevel     Records below this level are not delivered.
     * @param loggerFilter If not empty, only records of the logger with exactly this name are delivered.
     * @return `*this`, for chaining.
     * @details The subscription is registered immediately. Records emitted concurrently by other
     *          threads while the call is in progress may or may not be delivered. The callback is
     *          copied into the hub.
     * @sa LogManager::subscribeLog, LogNotification
     */
    LogObserver& onLog(LogHandler handler,
                       Level minLevel = Level::Trace,
                       std::string loggerFilter = {});

    /**
     * @brief Subscribes @p handler to lifecycle events of the logging system.
     * @param handler Callback to invoke for each LogSystemNotification.
     * @return `*this`, for chaining.
     * @details Same timing rules as onLog().
     * @sa LogManager::subscribeSystem, LogSystemNotification
     */
    LogObserver& onSystem(SystemHandler handler);

    /**
     * @brief Removes every subscription made through this object.
     * @details Moves the id list out first, then unsubscribes each id from the manager. Safe to call from
     *          a callback of this observer, and safe to call repeatedly: the second call does nothing.
     */
    void unsubscribeAll() noexcept;

private:
    /**
     * @brief Manager whose hub holds the subscriptions. Not owned.
     */
    LogManager& _manager;
    /**
     * @brief Subscription ids returned by the manager, one per onLog() or onSystem() call. Cleared by unsubscribeAll().
     */
    std::vector<SubscriptionId> _ids;
};

} // namespace TK4CPP::Logging
