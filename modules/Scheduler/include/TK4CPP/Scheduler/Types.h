/**
 * @file Types.h
 * @brief Core value types: time aliases, job details, triggers and fire contexts.
 *
 * @details All instants are UTC (std::chrono::system_clock). Persisted instants have millisecond
 * resolution; the scheduler truncates every instant it stores to milliseconds.
 *
 * Contents:
 * - time aliases and epoch conversion (Clock, TimePoint, Millis, toEpochMillis, fromEpochMillis);
 * - the persistent job description (JobDetail) and its parameters (JobData);
 * - the trigger model: Trigger, its schedule specs (CronSpec, IntervalSpec, OnceSpec), the
 *   MisfirePolicy and TriggerState enumerations;
 * - the execution context handed to handlers (JobContext, JobHandler) and the crash-recovery
 *   record (InflightFire);
 * - schedule arithmetic (firstFire, nextFireAfter) and spec persistence (encodeSpec, decodeSpec).
 */
#pragma once

#include <TK4CPP/Scheduler/Export.h>

#include <TK4CPP/Scheduler/Error.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

/**
 * @namespace TK4CPP::Scheduler
 * @brief Quartz-style job scheduling: jobs, UTC triggers, misfire policies, persistence and executors.
 * @details The public API is JobScheduler (with its Options), the trigger model in Types.h, the
 * persistence interface IJobStore with RamJobStore and SqliteJobStore, the execution interface
 * IExecutor with ThreadPoolExecutor and ThreadPoolAdapter, the observer ISchedulerListener, cron
 * parsing in CronExpression, and the error model in Error.h.
 */
namespace TK4CPP::Scheduler {

/// @brief Clock used for every instant of the scheduler.
/// @details A wall clock, not a steady clock: it can jump when the system time changes. The
/// dispatcher never sleeps longer than 30 s, so it re-reads the clock regularly.
using Clock = std::chrono::system_clock; ///< Wall clock, interpreted as UTC.
/// @brief UTC instant of the scheduler.
/// @details Instants stored in a trigger or a store are truncated to whole milliseconds.
using TimePoint = Clock::time_point;     ///< UTC instant.
/// @brief Duration type used for periods and persisted instants (millisecond resolution).
using Millis = std::chrono::milliseconds;

/**
 * @brief Converts an instant to milliseconds since the Unix epoch.
 * @param tp Instant to convert.
 * @return Milliseconds since 1970-01-01T00:00:00Z, as a signed 64-bit count.
 * @note Implemented with std::chrono::duration_cast, which truncates toward zero. For instants
 *       before the epoch with a sub-millisecond part this differs from the floor used by
 *       the scheduler when it truncates instants.
 * @par Complexity
 * O(1).
 */
[[nodiscard]] inline std::int64_t toEpochMillis(TimePoint tp) noexcept {
    return std::chrono::duration_cast<Millis>(tp.time_since_epoch()).count();
}

/**
 * @brief Converts milliseconds since the Unix epoch to an instant.
 * @param ms Milliseconds since 1970-01-01T00:00:00Z.
 * @return The corresponding instant with millisecond precision.
 * @par Complexity
 * O(1).
 */
[[nodiscard]] inline TimePoint fromEpochMillis(std::int64_t ms) noexcept {
    return TimePoint{std::chrono::duration_cast<Clock::duration>(Millis{ms})};
}

/**
 * @brief Key/value parameters handed to a job on every execution.
 * @details Stored by value in JobDetail and copied into JobContext::data for each execution.
 * Persisted by SqliteJobStore in table job_data (one row per key).
 */
using JobData = std::map<std::string, std::string>;

/**
 * @brief Persistent description of *what* to run.
 *
 * @details The behaviour itself is a handler registered under the name in `type` through
 * JobScheduler::registerJob; only data is persisted. A job is identified by @ref id and may be the
 * target of any number of triggers.
 *
 * @invariant id and type are non-empty for jobs accepted by JobScheduler::addJob. The type may be
 *            unknown to a scheduler that loaded the job from a store until a handler is registered.
 * @sa JobScheduler::addJob, JobScheduler::removeJob, IJobStore::putJob
 */
struct JobDetail {
    /// @brief Unique job id (primary key in the store).
    std::string id;                ///< Unique job id.
    std::string type;              ///< Name of the registered handler.
    JobData data;                  ///< Parameters passed to the handler.
    bool requestsRecovery{false};  ///< Re-run once after a crash if the execution was in flight.
};

/**
 * @brief What to do when a trigger fires later than the misfire threshold allows.
 * @details The threshold is JobScheduler::Options::misfireThreshold. An occurrence is a misfire when
 * \f$ now - scheduled > T \f$, where \f$ T \f$ is the threshold. The policy is applied by
 * JobScheduler::processDue; see its algorithm for the exact next-occurrence rule of each value.
 * The stored integer values are part of the persistence format (SqliteJobStore column misfire).
 * Values outside the enumerators are not rejected when loaded (see SqliteJobStore::load).
 */
enum class MisfirePolicy : int {
    FireNow = 0,    ///< Fire once immediately, then continue from the current time.
    SkipToNext = 1, ///< Do not fire; continue with the next future occurrence.
    /// @brief Fires every missed occurrence, in schedule order, one execution per occurrence.
    /// @details Applied per occurrence: each due occurrence is processed by JobScheduler::processDue,
    /// reported to listeners as a misfire while it is still more than the threshold late, and handed to
    /// the executor. The next occurrence is computed from the scheduled instant of the one just processed,
    /// so the backlog is consumed in order. Executions are not serialised: occurrences of the same job
    /// may overlap.
    /// @warning A long downtime with a short period produces one execution per missed occurrence. A
    /// per-second trigger that was down for one day produces 86 400 executions.
    CatchUp = 2     ///< Fire every missed occurrence, one after the other, as fast as possible.
};

/**
 * @brief Life-cycle state of a trigger.
 * @details Only Normal triggers are considered by JobScheduler::dispatchLoop. The stored integer
 * values are part of the persistence format (SqliteJobStore column state).
 *
 * Transitions:
 * - Normal to Paused: JobScheduler::pauseTrigger, or JobScheduler::start for a stored cron expression
 *   that cannot be parsed or a trigger with no stored nextFire and no occurrence;
 * - Paused to Normal: JobScheduler::resumeTrigger, which recomputes nextFire for cron and interval triggers;
 * - Normal to Complete: JobScheduler::processDue when no next occurrence exists or remaining reaches 0;
 * - Complete to removed: when JobScheduler::Options::removeCompletedTriggers is set (default);
 * - Normal or Paused to removed: JobScheduler::removeTrigger or JobScheduler::removeJob.
 *
 * A Complete trigger is kept in memory and in the store only when removeCompletedTriggers is false;
 * pauseTrigger and resumeTrigger refuse it with ErrorCode::InvalidState.
 *
 * @dot
 * digraph TriggerLifecycle {
 *   rankdir=LR;
 *   node [fontsize=10];
 *   init [shape=point];
 *   Normal [shape=ellipse];
 *   Paused [shape=ellipse];
 *   Complete [shape=ellipse];
 *   Removed [shape=doublecircle, label="removed"];
 *   init -> Normal [label="addTrigger"];
 *   Normal -> Paused [label="pauseTrigger or start() on unusable schedule"];
 *   Paused -> Normal [label="resumeTrigger"];
 *   Normal -> Complete [label="processDue: no next occurrence or remaining = 0"];
 *   Complete -> Removed [label="removeCompletedTriggers"];
 *   Normal -> Removed [label="removeTrigger or removeJob"];
 *   Paused -> Removed [label="removeTrigger or removeJob"];
 * }
 * @enddot
 */
enum class TriggerState : int {
    Normal = 0,   ///< Eligible for firing.
    Paused = 1,   ///< Kept but never fired until resumed.
    Complete = 2  ///< No further occurrences.
};

/**
 * @brief Cron schedule (UTC). See CronExpression for the supported syntax.
 * @details The expression text is stored as given (not normalised) and is re-parsed whenever the
 * next occurrence is computed. An invalid expression is rejected by Trigger::cron and by
 * JobScheduler::addTrigger; a stored invalid expression is detected by JobScheduler::start.
 */
struct CronSpec {
    /// @brief Cron expression text: 5 fields, or 6 with leading seconds; evaluated in UTC.
    std::string expression;
};

/**
 * @brief Fixed-rate schedule anchored at `start`: occurrence k is start + k * every.
 * @details The anchor does not drift: every occurrence is computed from `start`, not from the time
 * of the previous execution. The occurrences are the instants start + k * every for k = 0, 1, 2, ...;
 * nextFireAfter returns the first one strictly after a given instant (see its algorithm).
 * @invariant every >= 1 ms when the spec is created by Trigger::interval or accepted by JobScheduler::addTrigger.
 * @warning encodeSpec and decodeSpec do not range-check the period. A persisted period below 1 ms is
 * not rejected when the store is loaded: if the trigger still has a stored nextFire it fires once and
 * then becomes Complete (nextFireAfter has no occurrence); only a trigger without a stored nextFire is
 * paused by JobScheduler::start.
 */
struct IntervalSpec {
    /// @brief Period between two consecutive occurrences; at least 1 ms.
    Millis every{1000};
    /// @brief Anchor instant (UTC, millisecond precision). Occurrence k is start + k * every.
    TimePoint start{};
};

/**
 * @brief Single execution at a given instant.
 * @details The instant may lie in the past when the trigger is created; the misfire policy then
 * decides what happens. After its (single) occurrence the trigger becomes Complete.
 */
struct OnceSpec {
    /// @brief Instant of the single execution (UTC, millisecond precision).
    TimePoint at{};
};

/**
 * @brief The "when" of a trigger: one of CronSpec, IntervalSpec or OnceSpec.
 * @details Dispatch is done with std::visit in nextFireAfter and firstFire; persistence uses
 * encodeSpec and decodeSpec.
 */
using TriggerSpec = std::variant<CronSpec, IntervalSpec, OnceSpec>;

/**
 * @brief Persistent description of *when* to run a job.
 *
 * @details Use the static factories (cron, interval, once) to build well-formed instances. The
 * factories check the id, job id and schedule arguments; Trigger::once performs no check.
 * If @ref nextFire is empty when the trigger is added to a scheduler (JobScheduler::addTrigger),
 * it is computed with firstFire; if it is set it is honoured as-is (used to restore state or to
 * test misfire handling). The scheduler stores its own copy: later changes to a Trigger object
 * do not affect the scheduler.
 *
 * @invariant remaining is -1 (unlimited) or a positive count of fires still allowed. See the
 *            warning on @ref remaining.
 * @sa JobScheduler::addTrigger, JobScheduler::pauseTrigger, JobScheduler::resumeTrigger
 */
struct TK4CPP_SCHEDULER_EXPORT Trigger {
    std::string id;                                   ///< Unique trigger id.
    std::string jobId;                                ///< Job to run.
    TriggerSpec spec{OnceSpec{}};                     ///< Schedule.
    MisfirePolicy misfire{MisfirePolicy::FireNow};    ///< Late-fire policy.
    TriggerState state{TriggerState::Normal};         ///< Life-cycle state.
    /// Instant of the next scheduled execution, truncated to milliseconds.
    /// @details Empty before the trigger is added (when not supplied), and after the trigger becomes
    /// Complete. A paused trigger keeps its value; resumeTrigger recomputes it for cron and interval
    /// triggers and keeps it for one-shot triggers.
    std::optional<TimePoint> nextFire;                ///< Next scheduled instant.
    std::optional<TimePoint> lastFire;                ///< Last time the trigger fired.
    /**
     * @brief Number of fires still allowed; -1 means unlimited.
     * @details Decremented by JobScheduler::processDue for every fire that is executed (a skipped
     * SkipToNext occurrence does not count). When it reaches 0 the trigger becomes Complete.
     * @warning processDue only decrements when the value is positive, so a stored value of 0 (or any
     *          negative value other than -1) is treated as unlimited, not as exhausted. Only -1 and
     *          positive counts are produced by the factories and by addTrigger.
     */
    std::int64_t remaining{-1};                       ///< Fires left; -1 means unlimited.

    /**
     * @brief Creates a cron trigger.
     * @param id         Trigger id; must not be empty.
     * @param jobId      Job to run; must not be empty. The job need not exist yet.
     * @param expression 5 fields (min hour dom month dow) or 6 fields with leading seconds, UTC.
     *                   Syntax: see CronExpression.
     * @param misfire    Late-fire policy.
     * @return The trigger (nextFire not set), or an error:
     *         - ErrorCode::InvalidArgument if id or jobId is empty;
     *         - ErrorCode::InvalidCron if the expression cannot be parsed.
     * @post On success, spec is a CronSpec holding the original expression text, state is Normal,
     *       remaining is -1 and nextFire and lastFire are empty.
     * @par Complexity
     * O(length of expression).
     */
    [[nodiscard]] static Result<Trigger> cron(std::string id, std::string jobId,
                                              std::string_view expression,
                                              MisfirePolicy misfire = MisfirePolicy::FireNow);

    /**
     * @brief Creates a fixed-rate trigger.
     * @param id          Trigger id; must not be empty.
     * @param jobId       Job to run; must not be empty.
     * @param every       Period; must be at least 1 ms.
     * @param start       First occurrence (anchor). If absent, the current time (Clock::now, truncated
     *                    to milliseconds) at the moment of this call is used.
     * @param repeatCount Total number of fires, or -1 for unlimited. 0 and values below -1 are rejected.
     * @param misfire     Late-fire policy.
     * @return The trigger (nextFire not set), or an error:
     *         - ErrorCode::InvalidArgument if id or jobId is empty, every is below 1 ms, or repeatCount
     *           is 0 or less than -1.
     * @post On success, spec is an IntervalSpec with start truncated to milliseconds and remaining
     *       equals repeatCount.
     * @warning The default start is captured when this factory is called, not when the trigger is added.
     *          JobScheduler::addTrigger computes the first fire with firstFire at the moment of the add call.
     *          If start is not before that moment, the first execution is at start. If the add call happens
     *          after start, the first execution is the first anchored slot strictly after the add call, at
     *          most one period later. Pass an explicit start to control the first occurrence.
     * @par Complexity
     * O(1).
     */
    [[nodiscard]] static Result<Trigger> interval(std::string id, std::string jobId, Millis every,
                                                  std::optional<TimePoint> start = std::nullopt,
                                                  std::int64_t repeatCount = -1,
                                                  MisfirePolicy misfire = MisfirePolicy::FireNow);

    /**
     * @brief Creates a one-shot trigger.
     * @param id      Trigger id. Not validated by this factory: an empty id is only rejected later by
     *                JobScheduler::addTrigger.
     * @param jobId   Job to run. Not validated here (see id).
     * @param at      Execution instant; may be in the past, in which case the misfire policy decides.
     * @param misfire Late-fire policy.
     * @post spec is a OnceSpec holding at truncated to milliseconds; remaining is -1; nextFire is empty.
     * @par Complexity
     * O(1).
     */
    [[nodiscard]] static Trigger once(std::string id, std::string jobId, TimePoint at,
                                      MisfirePolicy misfire = MisfirePolicy::FireNow);
};

/**
 * @brief Information handed to a job handler for one execution.
 * @details Built by JobScheduler::runFire on a worker thread. data is a copy of the job parameters
 * taken when the execution starts; later JobScheduler::addJob calls do not change it. A handler
 * receives a const reference and must not assume the context outlives the call.
 */
struct JobContext {
    /// @brief Id of the job being executed.
    std::string jobId;          ///< Executing job.
    /// @brief Id of the trigger that fired this execution; empty for manual fires (JobScheduler::triggerJobNow).
    std::string triggerId;      ///< Trigger that fired; empty for manual fires.
    /// @brief Unique id of this execution (nonce of the scheduler instance plus a counter).
    std::string fireId;         ///< Unique id of this execution.
    JobData data;               ///< Copy of the job parameters.
    /// @brief Instant the execution was planned for (the trigger's nextFire; the dispatch time for manual fires).
    TimePoint scheduledTime{};  ///< Instant the execution was planned for.
    /// @brief Instant JobScheduler::runFire entered the handler (Clock::now, not truncated).
    TimePoint actualTime{};     ///< Instant the handler was entered.
    /// @brief True when this execution is a re-run of an in-flight record found at start() (see JobDetail::requestsRecovery).
    bool recovering{false};     ///< True when re-run after a crash.
};

/**
 * @brief Job behaviour. Exceptions are caught and reported to listeners.
 * @details Called on an executor worker thread, possibly concurrently with other executions of the
 * same job (the scheduler never serialises a job with itself). The handler must be thread-safe.
 * An exception derived from std::exception is reported with its what() text; any other exception
 * is reported as "unknown exception". The scheduler continues normally in both cases.
 * @note Handlers should return quickly or handle their own timeouts: no timeout or cancellation
 *       is applied by the scheduler.
 */
using JobHandler = std::function<void(const JobContext&)>;

/**
 * @brief Durable record of an execution that started but did not finish (crash recovery).
 * @details Written in the same transaction as the trigger advance (or alone for manual fires) when
 * the job has requestsRecovery set, and deleted when the execution returns (JobScheduler::runFire).
 * A record found at start() is re-run once (JobScheduler::start); a record whose job is missing or
 * not recoverable is dropped.
 */
struct InflightFire {
    /// @brief Unique id of the execution; primary key of the in-flight record.
    std::string fireId;
    /// @brief Trigger that produced the execution; empty for a manual fire.
    std::string triggerId;
    /// @brief Job that is executing.
    std::string jobId;
    /// @brief Scheduled instant of the execution (the trigger's nextFire, or the manual fire time).
    TimePoint scheduled{};
};

/**
 * @brief First occurrence of a freshly created trigger.
 * @param spec Schedule to evaluate.
 * @param now  Reference instant (typically the current time, truncated to milliseconds).
 * @return
 *  - Cron: first match strictly after @p now (see CronExpression::next); empty if none exists.
 *  - Interval: @c start if start is not before @p now; otherwise the result of nextFireAfter(spec, now).
 *  - Once: the configured instant, even if it is before @p now (the misfire policy handles it later).
 * @par Algorithm
 * -# If spec is a CronSpec, return nextFireAfter(spec, now).
 * -# If spec is an IntervalSpec and start >= now, return start.
 * -# If spec is an IntervalSpec and start < now, return nextFireAfter(spec, now).
 * -# If spec is a OnceSpec, return at.
 * @par Complexity
 * Cron: as CronExpression::next plus one parse. Interval: O(1). Once: O(1).
 * @sa nextFireAfter
 */
[[nodiscard]] TK4CPP_SCHEDULER_EXPORT std::optional<TimePoint> firstFire(const TriggerSpec& spec, TimePoint now);

/**
 * @brief Next occurrence strictly after @p after.
 * @param spec  Schedule to evaluate.
 * @param after Reference instant.
 * @return The next occurrence, or empty for OnceSpec, for an exhausted cron expression, for an
 *         unparsable stored cron expression, and for an interval with a period below 1 ms.
 * @details Cron occurrences are computed by CronExpression::next; the expression is parsed again on
 * every call. Interval occurrences are anchored slots (see the algorithm).
 * @par Algorithm
 * -# Cron: parse the expression; if parsing fails return empty; otherwise return CronExpression::next(after).
 * -# Interval: if every < 1 ms return empty.
 * -# Interval: if after < start return start.
 * -# Interval: otherwise let k = floor((after - start) / every) + 1 and return start + k * every.
 * -# Once: return empty.
 * @par Formulas
 * For intervals, the returned instant t satisfies
 * \f[ t = start + k \cdot every, \qquad k = \left\lfloor \frac{after - start}{every} \right\rfloor + 1 \f]
 * so t > after and t - after <= every whenever after >= start.
 * @par Complexity
 * Interval: O(1). Cron: O(parse) + the cost of CronExpression::next.
 * @note Errors are not reported: a bad stored cron expression yields the same empty result as an
 *       exhausted one. JobScheduler::start detects bad cron expressions before this is called.
 */
[[nodiscard]] TK4CPP_SCHEDULER_EXPORT std::optional<TimePoint> nextFireAfter(const TriggerSpec& spec, TimePoint after);

/**
 * @brief Serialises a spec as (kind, text) for persistence.
 * @param spec Schedule to encode.
 * @return
 *  - ("cron", expression text);
 *  - ("interval", "<every in ms>|<start in epoch ms>");
 *  - ("once", "<instant in epoch ms>").
 * @note Kind and text are stored in the SqliteJobStore columns kind and spec. The format is part of
 *       the on-disk representation; changing it breaks existing databases.
 * @par Complexity
 * O(length of the output).
 * @sa decodeSpec
 */
[[nodiscard]] TK4CPP_SCHEDULER_EXPORT std::pair<std::string, std::string> encodeSpec(const TriggerSpec& spec);

/**
 * @brief Inverse of encodeSpec.
 * @param kind Kind tag: "cron", "interval" or "once".
 * @param text Encoded text as produced by encodeSpec.
 * @return The decoded spec, or an error with ErrorCode::StoreFailure when:
 *         - kind is unknown;
 *         - a once or interval text is not a signed 64-bit decimal integer (interval also needs the '|' separator).
 * @details A "cron" text is taken as is and is not validated; a bad expression is detected later by
 * JobScheduler::start. Interval values are not range-checked: a period below 1 ms decodes successfully
 * (see IntervalSpec for what happens to such a trigger).
 * @par Algorithm
 * -# If kind is "cron", return CronSpec{text}.
 * -# If kind is "once", parse text as a signed 64-bit integer (epoch ms) and return OnceSpec.
 * -# If kind is "interval", split text at the first '|', parse both parts as signed 64-bit integers,
 *    and return IntervalSpec{Millis{every}, fromEpochMillis(start)}.
 * -# Otherwise return StoreFailure.
 * @par Complexity
 * O(length of text).
 * @sa encodeSpec
 */
[[nodiscard]] TK4CPP_SCHEDULER_EXPORT Result<TriggerSpec> decodeSpec(std::string_view kind, std::string_view text);

} // namespace TK4CPP::Scheduler
