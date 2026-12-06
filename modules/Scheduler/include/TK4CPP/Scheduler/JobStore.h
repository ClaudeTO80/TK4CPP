/**
 * @file JobStore.h
 * @brief Persistence interface and the in-memory implementation.
 */
#pragma once

#include <TK4CPP/Scheduler/Export.h>

#include <TK4CPP/Scheduler/Error.h>
#include <TK4CPP/Scheduler/Types.h>

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace TK4CPP::Scheduler {

/**
 * @brief Everything a store holds; handed to the scheduler at start-up.
 * @details Produced by IJobStore::load and copied into the scheduler's working set by JobScheduler::start.
 * Element order is the store's own: RamJobStore returns jobs, triggers and in-flight records ordered by id;
 * SqliteJobStore returns jobs and triggers ordered by id and in-flight records ordered by scheduled instant.
 */
struct StoreSnapshot {
    /// All jobs in the store, each with its parameters.
    std::vector<JobDetail> jobs;
    /// All triggers in the store, with their persisted nextFire, state and remaining count.
    std::vector<Trigger> triggers;
    /// Executions that were started and not finished when the store was last written.
    std::vector<InflightFire> inflight;
};

/**
 * @brief Persistence backend of the scheduler.
 *
 * The scheduler keeps the working set in memory and writes every change through to the store.
 * JobScheduler issues most calls (start, addJob, addTrigger, pauseTrigger, the dispatch loop and
 * triggerJobNow) while its internal mutex is held, so a slow store delays every scheduler call.
 * The calls issued without that mutex are endFire, after an execution finishes (worker threads) and
 * after a refused triggerJobNow (caller thread).
 *
 * @par Thread-safety
 * Implementations must be safe to call from several threads at once. Each method is atomic on its own
 * or, for beginFire, as a whole.
 * @note IJobStore does not export its interface; its members are all inline or pure virtual, so no
 *       symbol needs the export macro.
 * @sa RamJobStore, SqliteJobStore
 */
class IJobStore {
public:
    /// @brief Destroys the store. Implementations release their resources here.
    virtual ~IJobStore() = default;

    /**
     * @brief Loads the whole persisted state.
     * @return A snapshot of jobs, triggers and in-flight records, or a StoreFailure error.
     * @post The store is unchanged.
     */
    [[nodiscard]] virtual Result<StoreSnapshot> load() = 0;

    /**
     * @brief Inserts or updates a job by id.
     * @param job Job to store. Its id is the key; its parameters replace the stored ones.
     * @return Success, or StoreFailure.
     * @post The job's triggers are not modified: updating a job must not cascade-delete them.
     */
    [[nodiscard]] virtual Result<void> putJob(const JobDetail& job) = 0;

    /**
     * @brief Removes a job together with all its triggers and its parameters.
     * @param jobId Id of the job; unknown ids are not an error.
     * @return Success, or StoreFailure.
     * @note In-flight records of the job are not removed by this call; the scheduler drops them at start().
     */
    [[nodiscard]] virtual Result<void> eraseJob(std::string_view jobId) = 0;

    /**
     * @brief Inserts or updates a trigger by id.
     * @param trigger Trigger to store. Its jobId must refer to a job already in the store.
     * @return Success, or StoreFailure.
     */
    [[nodiscard]] virtual Result<void> putTrigger(const Trigger& trigger) = 0;

    /**
     * @brief Removes a trigger.
     * @param triggerId Id of the trigger; unknown ids are not an error.
     * @return Success, or StoreFailure.
     */
    [[nodiscard]] virtual Result<void> eraseTrigger(std::string_view triggerId) = 0;

    /**
     * @brief Atomically persists "this fire is about to run".
     * @param trigger  Updated trigger (nextFire advanced, remaining decremented), if the fire came from a trigger.
     * @param inflight In-flight record, if the job requests crash recovery.
     * @return Success only if both parts were written, or StoreFailure with nothing written.
     * @post If the call succeeds, a crash after it leaves the trigger advanced and, when given, the in-flight record present.
     */
    [[nodiscard]] virtual Result<void> beginFire(const std::optional<Trigger>& trigger,
                                                 const std::optional<InflightFire>& inflight) = 0;

    /**
     * @brief Removes an in-flight record once its execution finished.
     * @param fireId Id of the execution; unknown ids are not an error.
     * @return Success, or StoreFailure.
     */
    [[nodiscard]] virtual Result<void> endFire(std::string_view fireId) = 0;
};

/**
 * @brief Volatile store: nothing survives the process.
 * @details Keeps jobs, triggers and in-flight records in three ordered maps guarded by one mutex.
 * Every operation is atomic. Useful for tests and for applications that do not need restarts.
 * @warning Two running schedulers that share one RamJobStore instance both load and dispatch the same
 *          triggers, so each occurrence can fire twice. The store does not coordinate schedulers.
 * @par Thread-safety
 * All methods lock the same mutex; they can be called from any thread.
 * @sa IJobStore, SqliteJobStore
 */
class TK4CPP_SCHEDULER_EXPORT RamJobStore final : public IJobStore {
public:
    /**
     * @brief Copies all three maps into a snapshot.
     * @return A snapshot with jobs and triggers in id order and in-flight records in id order.
     * @par Complexity
     * O(n) for n stored items (copies).
     */
    [[nodiscard]] Result<StoreSnapshot> load() override;
    /**
     * @brief Inserts or replaces the job with the same id (overwrites its parameters).
     * @param job Job to store; its id is the key.
     * @details Does not touch the triggers of the job.
     * @par Complexity
     * O(log n) for the map insertion, plus the copy of the job.
     */
    [[nodiscard]] Result<void> putJob(const JobDetail& job) override;
    /**
     * @brief Removes a job and every trigger that refers to it.
     * @param jobId Id of the job; unknown ids are ignored.
     * @details Unknown ids are ignored. In-flight records are not removed.
     * @par Complexity
     * O(T) where T is the number of triggers (full scan to find the triggers of the job).
     */
    [[nodiscard]] Result<void> eraseJob(std::string_view jobId) override;
    /**
     * @brief Inserts or replaces a trigger. Fails if its job is not stored.
     * @param trigger Trigger to store; its jobId must already be stored.
     * @return Success, or StoreFailure with the message "trigger references unknown job" when the job id is not present.
     * @par Complexity
     * O(log n).
     */
    [[nodiscard]] Result<void> putTrigger(const Trigger& trigger) override;
    /**
     * @brief Removes a trigger. Unknown ids are ignored.
     * @param triggerId Id of the trigger.
     * @par Complexity
     * O(log n).
     */
    [[nodiscard]] Result<void> eraseTrigger(std::string_view triggerId) override;
    /**
     * @brief Writes the trigger and the in-flight record under one lock.
     * @param trigger Trigger to write, or empty.
     * @param inflight In-flight record to write, or empty.
     * @details Both parts are optional. The lock makes the pair atomic with respect to other store calls.
     * @par Complexity
     * O(log n) per part.
     */
    [[nodiscard]] Result<void> beginFire(const std::optional<Trigger>& trigger,
                                         const std::optional<InflightFire>& inflight) override;
    /**
     * @brief Removes the in-flight record with the given id. Unknown ids are ignored.
     * @param fireId Id of the record.
     * @par Complexity
     * O(log n).
     */
    [[nodiscard]] Result<void> endFire(std::string_view fireId) override;

private:
    /// Guards the three maps below. Locked by every public method.
    std::mutex mutex_;
    /// Jobs keyed by JobDetail::id. Transparent comparator allows lookup by string_view.
    std::map<std::string, JobDetail, std::less<>> jobs_;
    /// Triggers keyed by Trigger::id.
    std::map<std::string, Trigger, std::less<>> triggers_;
    /// In-flight records keyed by InflightFire::fireId.
    std::map<std::string, InflightFire, std::less<>> inflight_;
};

} // namespace TK4CPP::Scheduler
