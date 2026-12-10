/**
 * @file JobScheduler.h
 * @brief Quartz-style scheduler: jobs, triggers, misfire handling and crash recovery.
 */
#pragma once

#include <TK4CPP/Scheduler/Export.h>

#include <TK4CPP/Scheduler/Error.h>
#include <TK4CPP/Scheduler/Executor.h>
#include <TK4CPP/Scheduler/JobStore.h>
#include <TK4CPP/Scheduler/Listener.h>
#include <TK4CPP/Scheduler/Types.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace TK4CPP::Scheduler {

/**
 * @brief Schedules jobs on UTC triggers and executes them on an executor.
 *
 * @details Model (a reduced version of Quartz):
 *  - a *job* (JobDetail) names a registered handler and carries parameters;
 *  - a *trigger* (Trigger) says when a job runs; a job may have many triggers;
 *  - one dispatcher thread sleeps until the earliest trigger is due and hands executions to an IExecutor,
 *    so a slow job never delays other schedules;
 *  - the same job may run concurrently with itself (no serialisation is applied);
 *  - every change is written through to an IJobStore.
 *
 * Delivery semantics: a fire is persisted (trigger advanced) *before* the job runs, so while the store accepts
 * the write each occurrence runs at most once. If JobDetail::requestsRecovery is set, an in-flight record is written
 * in the same transaction and, after a crash, the interrupted execution is re-run once at the next start() with
 * JobContext::recovering == true (at least once for that job). If the store rejects the fire write, the execution
 * still runs; see processDue.
 *
 * Lifecycle: construct, registerJob(), addListener(), start(), use, shutdown(). An instance is single-use: after
 * shutdown() it cannot be restarted. registerJob() and addListener() may be called at any time. The mutating
 * operations (addJob, removeJob, addTrigger, removeTrigger, pauseTrigger, resumeTrigger, triggerJobNow) require a
 * started scheduler and otherwise return ErrorCode::InvalidState. The read-only accessors work at any time.
 *
 * Threads: one dispatcher thread per started scheduler; the executor's workers run the handlers; the caller's
 * threads run the public methods. The public methods are thread-safe. Working state is guarded by one mutex,
 * which is held during store calls. Listener callbacks and executor submissions run outside it.
 *
 * @dot
 * digraph Classes {
 *   rankdir=LR;
 *   node [shape=box, fontsize=10];
 *   JS [label="JobScheduler"];
 *   IJS [label="IJobStore\n(interface)"];
 *   RJS [label="RamJobStore"];
 *   SJS [label="SqliteJobStore"];
 *   IEX [label="IExecutor\n(interface)"];
 *   TPE [label="ThreadPoolExecutor"];
 *   TPA [label="ThreadPoolAdapter"];
 *   TP [label="TP::ThreadPool\n(Thread module)"];
 *   ISL [label="ISchedulerListener\n(interface)"];
 *   JS -> IJS [label="Options::store"];
 *   JS -> IEX [label="Options::executor"];
 *   JS -> ISL [label="addListener: notifies"];
 *   RJS -> IJS [label="implements", style=dashed, arrowhead=empty];
 *   SJS -> IJS [label="implements", style=dashed, arrowhead=empty];
 *   TPE -> IEX [label="implements", style=dashed, arrowhead=empty];
 *   TPA -> IEX [label="implements", style=dashed, arrowhead=empty];
 *   TPA -> TP [label="submits tasks to"];
 * }
 * @enddot
 *
 * @warning Do not call shutdown() from a handler or a listener: the call joins the dispatcher and the executor's
 *          workers, so it would wait for the thread it runs on.
 * @sa Options, IJobStore, IExecutor, ISchedulerListener, Trigger, JobDetail
 */
class TK4CPP_SCHEDULER_EXPORT JobScheduler {
public:
    /**
     * @brief Construction options. Every member has a default.
     * @details Pass the options to the constructor. The store and executor are shared: the application may keep
     * its own references to them (for example to share a ThreadPool).
     */
    struct Options {
        std::shared_ptr<IJobStore> store;       ///< Persistence; defaults to a private RamJobStore.
        std::shared_ptr<IExecutor> executor;    ///< Execution back-end; defaults to a thread pool.
        std::size_t workerThreads{4};           ///< Pool size when @ref executor is not given.
        /**
         * @brief Tolerated lateness of a trigger occurrence.
         * @details An occurrence is a misfire when \f$ now - scheduled > T \f$, where \f$ T \f$ is this threshold
         * (strictly greater). A misfire is handled by the trigger's MisfirePolicy. An occurrence within the threshold is
         * NOT a misfire: it fires normally, and so does every further occurrence that is already due, back to back, as in
         * Quartz. After a downtime \f$ D < T \f$ a trigger with period \f$ P \f$ therefore runs a burst of
         * \f$ \lfloor D / P \rfloor + 1 \f$ executions. For sub-second periods keep the threshold small (a few multiples
         * of the period) or use MisfirePolicy::SkipToNext.
         */
        Millis misfireThreshold{60'000};
        /// Delete triggers that have no further occurrence, from memory and from the store. When false, they stay as Complete.
        bool removeCompletedTriggers{true};     ///< Delete triggers that have no further occurrence.
    };

    /**
     * @brief Creates a scheduler with default options.
     * @details A private RamJobStore, and a ThreadPoolExecutor with 4 workers created by start(). No thread is started here.
     */
    JobScheduler();
    /**
     * @brief Creates a scheduler.
     * @param options Options. When options.store is null, a private RamJobStore is created.
     * @details Generates the random nonce that prefixes the execution ids. No thread is started and no store call is made.
     * When the module is built with TK4CPP::Crypto, the nonce comes from its random source.
     * @throws std::runtime_error If the Crypto random source fails (Crypto build only).
     * @par Complexity
     * O(1).
     */
    explicit JobScheduler(Options options);
    /**
     * @brief Calls shutdown(true) if the scheduler was started: queued and running executions finish first.
     */
    ~JobScheduler();
    /// @brief Not copyable: owns the dispatcher thread and the store.
    JobScheduler(const JobScheduler&) = delete;
    /// @brief Not assignable: owns the dispatcher thread and the store.
    JobScheduler& operator=(const JobScheduler&) = delete;

    /**
     * @brief Registers the handler for a job type.
     *
     * May be called at any time. Jobs loaded from the store need their handler registered before their first fire.
     * A later registration for the same type replaces the handler.
     *
     * @param type    Job type name; must not be empty.
     * @param handler Callable invoked for each execution; must not be empty.
     * @return Success, or InvalidArgument if type is empty or handler is empty.
     * @note Handlers are looked up when an execution runs, not when it is scheduled.
     */
    [[nodiscard]] Result<void> registerJob(std::string type, JobHandler handler);

    /**
     * @brief Adds an event listener. Null listeners are ignored. Listeners cannot be removed.
     * @param listener Shared listener; the scheduler keeps it alive until it is destroyed.
     * @par Thread-safety
     * Safe at any time, including while the scheduler dispatches.
     */
    void addListener(std::shared_ptr<ISchedulerListener> listener);

    /**
     * @brief Loads persisted state, re-runs recoverable in-flight executions and starts dispatching.
     *
     * Triggers whose next fire is in the past are handled by their misfire policy when they are dispatched.
     *
     * @return Success, or:
     *         - InvalidState if the scheduler is already started, or was shut down (it cannot be restarted);
     *         - the store's error if load() fails. Nothing is changed in that case, so start() may be retried.
     *         Problems met while cleaning up (removing completed triggers, pausing an unusable trigger, dropping an
     *         in-flight record) do not fail start(): they are reported to the listeners through onError.
     * @post On success the dispatcher thread runs, and the executor exists. If Options::executor was null it is created
     *       here with Options::workerThreads workers.
     * @par Algorithm
     * -# Under the mutex: reject if already started.
     * -# Load the snapshot from the store; on failure return its error.
     * -# If no executor was given, create a ThreadPoolExecutor with workerThreads workers.
     * -# Let now be the current time truncated to milliseconds.
     * -# Install all jobs.
     * -# For each stored trigger:
     *    a. If its state is Complete and removeCompletedTriggers is set, erase it from the store and skip it.
     *    b. If its state is Normal: a cron spec that does not parse makes the trigger invalid. A valid trigger with no
     *       stored nextFire gets nextFire := firstFire(spec, now); if that yields nothing, the trigger is invalid.
     *       An invalid trigger becomes Paused and is written to the store.
     *    c. Install the trigger.
     * -# For each in-flight record: if its job exists and requests recovery, queue it for a re-run (tracked, recovering).
     *    Otherwise report it through onError and end the record in the store.
     * -# Set started_, set dirty_ and start the dispatcher thread.
     * -# Release the mutex, deliver the queued messages, then submit the recovered executions. A refused submission
     *    keeps its record for the next start().
     * @par Complexity
     * O(J + T + F) for J jobs, T triggers and F in-flight records, plus the store calls.
     * @sa shutdown, IJobStore::load
     */
    [[nodiscard]] Result<void> start();

    /**
     * @brief Stops dispatching and the executor.
     * @param waitForQueuedJobs If true, queued executions still run. If false they are discarded, and recoverable ones
     *        are re-run at the next start(). Executions already running are never interrupted: this call waits for them
     *        in both cases.
     * @details Does nothing if the scheduler was never started or is already stopping. A concurrent second call returns
     * at once, before the first call has finished.
     * @post After return running() is false, the dispatcher thread is joined, the executor is shut down, and the
     *       scheduler cannot be restarted.
     * @warning Do not call from a handler, a listener or any other thread of this scheduler: the call joins those threads
     *          and would wait for itself.
     * @par Algorithm
     * -# Under the mutex: return if not started or already stopping; otherwise set stopping_.
     * -# Notify the dispatcher's condition variable.
     * -# Join the dispatcher thread. It finishes the iteration in progress and exits.
     * -# Shut the executor down with waitForQueuedJobs.
     * -# Under the mutex: set stopped_.
     * @par Complexity
     * Bounded by the current dispatch iteration plus the executor's wait for running executions.
     */
    void shutdown(bool waitForQueuedJobs = true);

    /**
     * @brief True between a successful start() and the beginning of shutdown().
     * @return true if started and not stopping.
     */
    [[nodiscard]] bool running() const;

    /**
     * @brief Adds a job. The type must be registered. With @p replace an existing job is updated.
     * @param job     Job to add. Its id and type must not be empty.
     * @param replace If true, an existing job with the same id is overwritten; its triggers are kept.
     * @return Success, or:
     *         - InvalidArgument if the id or the type is empty;
     *         - InvalidState if the scheduler is not running;
     *         - UnknownJobType if no handler is registered for job.type;
     *         - AlreadyExists if the id is in use and replace is false;
     *         - StoreFailure if the store rejects the write (nothing is changed).
     * @post On success the job is in the store and in the working set. Executions already started keep the
     *       parameters they copied.
     */
    [[nodiscard]] Result<void> addJob(JobDetail job, bool replace = false);

    /**
     * @brief Removes a job and all its triggers.
     * @param jobId Id of the job.
     * @return Success, or NotFound, InvalidState (not running), or StoreFailure (nothing changed).
     * @details The store deletes the triggers and parameters of the job; the working set is updated the same way.
     * In-flight records of the job are dropped at the next start(). Executions already started run to completion.
     * @post The job and its triggers are absent.
     * @par Complexity
     * O(T) for the in-memory scan of the triggers, plus the store cascade.
     */
    [[nodiscard]] Result<void> removeJob(std::string_view jobId);

    /**
     * @brief Adds a trigger for an existing job. Computes nextFire unless already set.
     * @param trigger Trigger to add (copied). Its id and jobId must not be empty.
     * @param replace If true, an existing trigger with the same id is replaced. Its state and nextFire come from the argument.
     * @return Success, or:
     *         - InvalidArgument if the id or jobId is empty, an interval is below 1 ms, or no first fire exists;
     *         - InvalidCron if a cron expression does not parse;
     *         - InvalidState if the scheduler is not running;
     *         - NotFound if the job does not exist;
     *         - AlreadyExists if the id is in use and replace is false;
     *         - StoreFailure if the store rejects the write.
     * @details A nextFire given by the caller is truncated to milliseconds and kept as it is, even when it is in the past:
     * the misfire policy then applies. Otherwise nextFire is firstFire(spec, now).
     * @post On success the trigger is in the store and in the working set, and the dispatcher is woken.
     * @par Algorithm
     * -# Check the ids (InvalidArgument). Parse a cron spec (InvalidCron) or check an interval period (InvalidArgument).
     *    A OnceSpec is not checked here.
     * -# Lock; require a running scheduler; require the job to exist.
     * -# Reject a duplicate id unless replace is set.
     * -# If nextFire is set, truncate it; otherwise nextFire := firstFire(spec, now), rejecting an empty result.
     * -# Write the trigger to the store; on failure return its error.
     * -# Install the trigger, set dirty_ and notify the dispatcher.
     */
    [[nodiscard]] Result<void> addTrigger(Trigger trigger, bool replace = false);

    /**
     * @brief Removes a trigger. A running execution it already started is not affected.
     * @param triggerId Id of the trigger.
     * @return Success, or NotFound, InvalidState (not running), or StoreFailure (nothing changed).
     * @post The trigger is absent from the store and the working set.
     */
    [[nodiscard]] Result<void> removeTrigger(std::string_view triggerId);

    /**
     * @brief Stops a trigger from firing without deleting it.
     * @param triggerId Id of the trigger.
     * @return Success, or NotFound, InvalidState (not running, or the trigger is Complete), or StoreFailure.
     * @details Pausing an already paused trigger succeeds and rewrites it. The nextFire value is kept.
     */
    [[nodiscard]] Result<void> pauseTrigger(std::string_view triggerId);

    /**
     * @brief Resumes a paused trigger.
     *
     * For cron and interval triggers, nextFire is recomputed as the first occurrence strictly after the current time.
     * Occurrences missed while paused are therefore skipped and no misfire is reported. For a one-shot trigger the
     * instant is kept, and if it is already past, the misfire policy applies when it is dispatched. Calling this on a
     * trigger that is already Normal also recomputes nextFire.
     *
     * @param triggerId Id of the trigger.
     * @return Success, or NotFound, InvalidState (not running; the trigger is Complete; or a cron or interval trigger has
     *         no future occurrence, in which case nothing is changed), or StoreFailure.
     * @par Algorithm
     * -# Lock; require a running scheduler; find the trigger (NotFound); reject a Complete trigger (InvalidState).
     * -# Copy it and set its state to Normal.
     * -# If the spec is not a OnceSpec: nextFire := nextFireAfter(spec, now); reject if empty (InvalidState).
     * -# Write the copy to the store; on failure return its error.
     * -# Replace the working copy, set dirty_ and notify the dispatcher.
     */
    [[nodiscard]] Result<void> resumeTrigger(std::string_view triggerId);

    /**
     * @brief Runs a job immediately, outside any trigger (triggerId is empty in the context).
     * @param jobId Id of an existing job.
     * @return Success once the execution has been handed to the executor, or:
     *         - NotFound if the job does not exist;
     *         - InvalidState if the scheduler is not running;
     *         - StoreFailure if the in-flight record of a recoverable job cannot be written (nothing runs);
     *         - ExecutorRejected if the executor refused it. The listeners were told by submit.
     * @details Only the job's existence is checked here. If its type has no handler, the execution is dropped when it
     * runs and onError reports it. The call returns before the handler starts.
     * @par Algorithm
     * -# Lock; require a running scheduler; find the job (NotFound).
     * -# Build a PendingFire with an empty trigger id, scheduled := now and a new fire id.
     * -# If the job requests recovery, write its in-flight record with beginFire(no trigger). A store error returns here.
     * -# Release the mutex and submit. If the executor refuses it and the fire was tracked, end the record so that the
     *    caller's error is not re-run at the next start(); return ExecutorRejected.
     */
    [[nodiscard]] Result<void> triggerJobNow(std::string_view jobId);

    /**
     * @brief Copy of a job, if present.
     * @param jobId Id of the job.
     * @return The job, or empty when it is not in the working set. Works at any time, including before start().
     * @par Complexity
     * O(log J) plus the copy.
     */
    [[nodiscard]] std::optional<JobDetail> getJob(std::string_view jobId) const;
    /**
     * @brief Copy of a trigger, if present.
     * @param triggerId Id of the trigger.
     * @return The trigger, or empty when it is not in the working set. Works at any time.
     * @par Complexity
     * O(log T) plus the copy.
     */
    [[nodiscard]] std::optional<Trigger> getTrigger(std::string_view triggerId) const;
    /**
     * @brief Copies of all jobs, ordered by id.
     * @par Complexity
     * O(J) copies.
     */
    [[nodiscard]] std::vector<JobDetail> jobs() const;
    /**
     * @brief Copies of all triggers, ordered by id.
     * @par Complexity
     * O(T) copies.
     */
    [[nodiscard]] std::vector<Trigger> triggers() const;

private:
    /**
     * @brief One execution waiting to run.
     * @details Built under the mutex by processDue or triggerJobNow, handed to the executor by submit, and consumed by runFire.
     */
    struct PendingFire {
        /// Trigger that produced the execution; empty for a manual fire.
        std::string triggerId;
        /// Job to run.
        std::string jobId;
        /// Unique id of the execution; also the primary key of its in-flight record.
        std::string fireId;
        /// Instant the execution was planned for: the trigger's nextFire before it was advanced, or the manual fire time.
        TimePoint scheduled{};
        /// True for an execution re-run after a crash (queued by start()).
        bool recovering{false};
        bool tracked{false}; ///< An in-flight record exists in the store.
    };
    /// A deferred listener call. It is queued under the mutex and run after the mutex is released.
    using Notification = std::function<void(ISchedulerListener&)>;

    /**
     * @brief Body of the dispatcher thread: fires due triggers until the scheduler stops.
     *
     * @details The mutex is held while the triggers are scanned and processed, which includes the store writes. It is
     * released to deliver listener notifications and to call the executor, so neither runs under the lock.
     *
     * Trigger firing sequence (for one due trigger, see processDue):
     * @dot
     * digraph Dispatch {
     *   node [shape=box, fontsize=10];
     *   scan [label="Find earliest nextFire\namong Normal triggers"];
     *   due [label="earliest <= now?", shape=diamond];
     *   sleep [label="Wait until min(earliest, now + 30 s),\nor stop, or dirty flag"];
     *   process [label="processDue for each due trigger\n(mutex held; store writes)"];
     *   unlock [label="Unlock: deliver notifications,\nsubmit each PendingFire"];
     *   submit [label="IExecutor::submit\n(refusal: onError)"];
     *   run [label="Worker: runFire\n(handler, listeners)"];
     *   clear [label="store.endFire when tracked"];
     *   scan -> due;
     *   due -> sleep [label="no"];
     *   sleep -> scan [label="timeout, notify or stop"];
     *   due -> process [label="yes"];
     *   process -> unlock [label="removals erased"];
     *   unlock -> submit [label="one per fire"];
     *   submit -> run [label="accepted"];
     *   run -> clear [label="handler returned or threw"];
     *   unlock -> scan [label="next iteration"];
     * }
     * @enddot
     *
     * @par Algorithm
     * -# Lock the mutex; loop while not stopping.
     * -# Let now be the current time truncated to milliseconds. Let earliest be the minimum nextFire among Normal triggers that have one.
     * -# If there is no earliest, or earliest > now: wait on the condition variable until min(earliest, now + 30 s), or
     *    until stopping or dirty. Clear dirty and go to 2.
     * -# Otherwise call processDue for each Normal trigger with nextFire <= now, collecting the PendingFire objects, the
     *    notifications and the triggers to remove. Erase the removed triggers.
     * -# Release the mutex; deliver the notifications; submit each PendingFire. Lock again and go to 2.
     *
     * @par Complexity
     * O(T) per wake-up for the scan of all triggers, plus the processDue cost of each due trigger. The 30 s cap makes the
     * loop re-read the wall clock regularly, so a clock jump is absorbed within 30 s.
     */
    void dispatchLoop();
    /**
     * @brief Applies the misfire policy to one due trigger and prepares its execution.
     * @param trigger Trigger in the working set. Its nextFire is the scheduled instant. Updated in place.
     * @param now     Dispatch instant, truncated to milliseconds.
     * @param fires   Receives the PendingFire, when an execution is due.
     * @param notes   Receives the listener notifications (misfire, complete, store errors).
     * @return true if the trigger must be removed from the working set: it is Complete and removeCompletedTriggers is set,
     *         or its job is missing.
     * @details Called with the mutex held. The store is written here, under the mutex.
     * @par Algorithm
     * -# Let s be trigger.nextFire. If the job does not exist: queue an error note, erase the trigger from the store and return true.
     * -# If now - s > misfireThreshold, the occurrence is a misfire: queue onMisfire(trigger, s), then apply the policy:
     *    - FireNow: fire := true; next := nextFireAfter(spec, now);
     *    - SkipToNext: fire := false; next := nextFireAfter(spec, now);
     *    - CatchUp: fire := true; next := nextFireAfter(spec, s).
     * -# Otherwise it is not a misfire: fire := true; next := nextFireAfter(spec, s).
     * -# If fire: lastFire := now. If remaining > 0, decrement it; if it becomes 0, next := empty.
     * -# If next exists: nextFire := truncate(next). Otherwise nextFire := empty, state := Complete, and queue onTriggerComplete.
     * -# If fire: build PendingFire(trigger id, job id, new fire id, s). If the job requests recovery, also build an
     *    InflightFire. Call beginFire(trigger, inflight), one transaction. On failure queue an error note and mark the
     *    PendingFire untracked; the fire still runs.
     *    If not fire: call putTrigger(trigger) and report a failure.
     * -# remove := (state is Complete and removeCompletedTriggers). If remove, erase the trigger from the store and report a failure.
     * -# If fire, append the PendingFire to fires. Return remove.
     * @par Complexity
     * O(log n) map work and one store call per trigger. For cron triggers, nextFireAfter parses the expression and searches.
     * @warning The trigger is advanced in the store before the execution is submitted. When beginFire fails, the advance
     *          exists in memory only and the occurrence can run again after a crash.
     * @note Under CatchUp each missed occurrence is processed in its own dispatch iteration, so every backlog occurrence that
     *       is still more than the threshold late is reported to onMisfire.
     */
    bool processDue(Trigger& trigger, TimePoint now, std::vector<PendingFire>& fires,
                    std::vector<Notification>& notes);
    /**
     * @brief Hands a PendingFire to the executor.
     * @param fire Execution to run. Moved into the task.
     * @return true if the executor accepted it; false if it was refused.
     * @details A refused execution is reported through onError. The occurrence was already persisted as fired: a tracked
     * (recoverable) execution keeps its in-flight record and runs at the next start(); an untracked one is lost.
     * @par Algorithm
     * -# Call the executor with a task that runs runFire(fire), labelled with the job id.
     * -# If accepted, return true.
     * -# Otherwise queue an error note naming the job and the fire, with its consequence, deliver it, and return false.
     */
    [[nodiscard]] bool submit(PendingFire fire);
    /**
     * @brief Runs one execution on a worker thread.
     * @param fire Execution to run (its copy is kept by the task).
     * @details The job and its handler are looked up under the mutex, and the parameters are copied. The handler runs
     * outside the mutex. Exceptions from the handler are caught and reported through onJobFinished. The in-flight record,
     * if any, is removed before the function returns, whatever the outcome.
     * @par Algorithm
     * -# Under the mutex: if the job is gone, set a message; else if no handler is registered for its type, set a message;
     *    else copy the handler and the parameters.
     * -# If there is no handler: deliver onError with the message, finish the tracked record and return.
     *    onJobStarted and onJobFinished are not called in this case.
     * -# Fill the context: job id, trigger id, fire id, scheduled instant, actual time (now, not truncated) and recovering.
     * -# Deliver onJobStarted.
     * -# Start a steady-clock timer. Call the handler. Catch std::exception (error := what()) and any other exception
     *    (error := "unknown exception").
     * -# Deliver onJobFinished with the error text (empty on success) and the elapsed time.
     * -# Finish the tracked record (finishTracked).
     * @par Complexity
     * O(1) plus the handler and listener calls.
     * @note The in-flight record survives when the process dies during the handler. That is what makes recovery possible.
     */
    void runFire(const PendingFire& fire);
    /**
     * @brief Removes the in-flight record of a tracked execution from the store.
     * @param fire Execution that has ended.
     * @details Does nothing for an untracked execution. A store failure is reported through onError; the record then
     * stays and is re-run at the next start().
     */
    void finishTracked(const PendingFire& fire);
    /**
     * @brief Applies a notification to every registered listener.
     * @param notification Callable applied to each listener.
     * @details Copies the listener list under listenersMtx_ and calls each listener outside every lock. Exceptions
     * thrown by a listener are swallowed.
     */
    void notify(const Notification& notification);
    /**
     * @brief Delivers queued notifications in order.
     * @param notifications Notifications collected under the mutex. Must be called without the mutex.
     */
    void notifyAll(const std::vector<Notification>& notifications);
    /**
     * @brief Builds a unique id for one execution.
     * @param triggerId Not used: the id does not depend on the trigger.
     * @param scheduled Not used: the id does not depend on the schedule.
     * @return "<nonce>-<counter>": the random nonce chosen at construction (16 hexadecimal digits) and an atomically
     *         incremented counter.
     * @note Ids are unique within one scheduler instance. The random nonce keeps them distinct across restarts.
     */
    [[nodiscard]] std::string makeFireId(const std::string& triggerId, TimePoint scheduled);
    /**
     * @brief Returns InvalidState unless the scheduler is started and not stopping.
     * @return Success, or InvalidState ("scheduler is not running").
     * @pre The caller holds mtx_.
     */
    [[nodiscard]] Result<void> requireRunning() const; // mtx_ must be held

    /// Options given at construction. The store and the executor are filled in by the constructor and by start().
    Options opts_;
    /// Guards the working state below and the store calls. Not held while notifying listeners or submitting to the executor.
    mutable std::mutex mtx_;
    /// Wakes the dispatcher on stop, on a changed schedule, or when the dirty flag is set.
    std::condition_variable cv_;
    /// Job handlers keyed by job type.
    std::map<std::string, JobHandler, std::less<>> handlers_;
    /// Working set of jobs keyed by id.
    std::map<std::string, JobDetail, std::less<>> jobs_;
    /// Working set of triggers keyed by id. Only Normal triggers with a nextFire are dispatched.
    std::map<std::string, Trigger, std::less<>> triggers_;
    /// True after a successful start().
    bool started_{false};
    /// True after shutdown() has finished. Prevents a restart.
    bool stopped_{false};
    /// True once shutdown() has begun. Makes requireRunning fail and ends the dispatch loop.
    bool stopping_{false};
    /// Set when the schedule changes. The dispatcher then re-scans instead of sleeping.
    bool dirty_{false};
    /// The dispatcher thread, started by start() and joined by shutdown().
    std::thread dispatcher_;

    /// Guards listeners_.
    std::mutex listenersMtx_;
    /// Registered listeners. Copied before each notification.
    std::vector<std::shared_ptr<ISchedulerListener>> listeners_;

    /// Source of the counter part of the execution ids.
    std::atomic<std::uint64_t> fireCounter_{0};
    /// Random prefix of the execution ids, chosen at construction.
    std::string nonce_;
};

} // namespace TK4CPP::Scheduler
