/**
 * @file Listener.h
 * @brief Observer interface for scheduler events.
 */
#pragma once

#include <TK4CPP/Scheduler/Types.h>

#include <chrono>
#include <optional>
#include <string_view>

namespace TK4CPP::Scheduler {

/**
 * @brief Receives scheduler events.
 *
 * @details Override only the events you need; the defaults do nothing. For one execution the order is:
 * onJobStarted, the handler, onJobFinished. A missing handler produces onError instead.
 * Misfires and completions are raised by the dispatcher thread while it processes a due trigger; store errors
 * can come from any scheduler call.
 *
 * Callbacks never run while the scheduler's internal lock is held, so they may call back into the scheduler
 * (but must not call JobScheduler::shutdown; see that method). The threads that raise events are: the
 * dispatcher thread (misfire, trigger complete, errors while processing a trigger, refused submissions);
 * worker threads (job started and finished, missing handler, in-flight record errors); and the thread that
 * calls JobScheduler::start or JobScheduler::triggerJobNow (refusals and store errors of those calls).
 *
 * Exceptions thrown by a listener are swallowed by the scheduler.
 *
 * @par Thread-safety
 * Implementations must be thread-safe. Keep callbacks short: a slow callback delays the thread that raises it.
 * @sa JobScheduler::addListener
 */
class ISchedulerListener {
public:
    virtual ~ISchedulerListener() = default;

    /**
     * @brief A handler is about to run.
     * @param context Execution context, fully built before the call. Raised on the worker thread.
     * @note Not raised when no handler is registered for the job type; onError reports that case.
     */
    virtual void onJobStarted(const JobContext& context) { (void)context; }

    /**
     * @brief A handler returned or threw.
     * @param context Execution context of the run.
     * @param error   The exception's what() text for a std::exception, "unknown exception" for any other exception;
     *                empty when the handler returned normally.
     * @param elapsed Handler run time, measured with a steady clock.
     * @details Raised on the worker thread, after the handler and before the in-flight record is removed.
     */
    virtual void onJobFinished(const JobContext& context, const std::optional<std::string>& error,
                               std::chrono::microseconds elapsed) {
        (void)context; (void)error; (void)elapsed;
    }

    /**
     * @brief A trigger occurrence is later than the misfire threshold (before the policy is applied).
     * @param trigger   Copy of the trigger as it was before the policy was applied; its nextFire is the late occurrence.
     * @param scheduled The late occurrence instant.
     * @details Raised by the dispatcher thread. Under CatchUp it is raised again for every backlog occurrence that
     * is still more than the threshold late, because each occurrence is processed separately.
     */
    virtual void onMisfire(const Trigger& trigger, TimePoint scheduled) { (void)trigger; (void)scheduled; }

    /**
     * @brief A trigger has no further occurrences.
     * @param trigger Copy of the trigger with state Complete and no nextFire.
     * @details Raised by the dispatcher thread when processDue marks the trigger Complete: when its schedule has no
     * next occurrence, when its remaining count reaches 0, or when a SkipToNext misfire ends it. The trigger is removed
     * afterwards if JobScheduler::Options::removeCompletedTriggers is set.
     */
    virtual void onTriggerComplete(const Trigger& trigger) { (void)trigger; }

    /**
     * @brief Non-fatal problem: store failure, missing job or handler, executor refusal, or a lost execution.
     * @param message Human readable text. Its wording is not a stable interface; use it for logging.
     */
    virtual void onError(std::string_view message) { (void)message; }
};

} // namespace TK4CPP::Scheduler
