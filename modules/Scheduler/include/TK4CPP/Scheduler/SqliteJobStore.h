/**
 * @file SqliteJobStore.h
 * @brief Durable SQLite implementation of IJobStore.
 */
#pragma once

#include <TK4CPP/Scheduler/Export.h>

#include <TK4CPP/Scheduler/JobStore.h>

#include <filesystem>
#include <memory>
#include <mutex>

/// @brief Opaque SQLite database handle. The header does not include sqlite3.h; SqliteJobStore.cpp does.
struct sqlite3;

namespace TK4CPP::Scheduler {

/**
 * @brief SQLite-backed store: WAL journal, synchronous=FULL, foreign keys on.
 *
 * @details Tables, created on open when absent; `PRAGMA user_version` is set to 1:
 * - `jobs(id PK, type, recovery)`;
 * - `job_data(job_id FK to jobs ON DELETE CASCADE, k, v)`, primary key (job_id, k);
 * - `triggers(id PK, job_id FK to jobs ON DELETE CASCADE, kind, spec, misfire, state, next_fire,
 *   last_fire, remaining)`;
 * - `inflight(fire_id PK, trigger_id, job_id, scheduled)`, without foreign keys, so that the record of
 *   a removed job survives until the next start() drops it.
 *
 * Instants are stored as epoch milliseconds in INTEGER columns; the store does not record time zones.
 * Every fire is committed in one transaction before the job runs, so a process crash (including SIGKILL)
 * never leaves the trigger and the in-flight record inconsistent. One database file must be used by one
 * process at a time.
 *
 * @warning If the commit of beginFire fails, JobScheduler still runs the execution. The stored trigger then
 * keeps its old nextFire, so after a crash that occurrence can run again.
 *
 * @dot
 * digraph Persistence {
 *   node [shape=box, fontsize=10];
 *   jobs [label="jobs\nid PK, type, recovery"];
 *   job_data [label="job_data\njob_id FK, k, v"];
 *   triggers [label="triggers\nid PK, job_id FK, kind, spec,\nmisfire, state, next_fire, last_fire, remaining"];
 *   inflight [label="inflight\nfire_id PK, trigger_id, job_id,\nscheduled (no foreign key)"];
 *   tx [shape=ellipse, label="beginFire:\none BEGIN IMMEDIATE transaction"];
 *   jobs -> job_data [label="ON DELETE CASCADE"];
 *   jobs -> triggers [label="ON DELETE CASCADE"];
 *   tx -> triggers [label="upsert trigger", style=dashed];
 *   tx -> inflight [label="insert or replace record", style=dashed];
 * }
 * @enddot
 *
 * @par Thread-safety
 * Every method locks the same mutex, so one object can be used from several threads.
 * @par References
 * - [SQLite write-ahead logging](https://www.sqlite.org/wal.html)
 * - [SQLite PRAGMA statements](https://www.sqlite.org/pragma.html)
 * - [SQLite transactions](https://www.sqlite.org/lang_transaction.html)
 * @sa IJobStore, RamJobStore, encodeSpec
 */
class TK4CPP_SCHEDULER_EXPORT SqliteJobStore final : public IJobStore {
public:
    /**
     * @brief Opens (creating if needed) the database and its schema.
     * @param path Database file.
     * @return The store, or StoreFailure when the file cannot be opened or the schema cannot be created.
     * @details Algorithm:
     * -# sqlite3_open_v2 with READWRITE, CREATE and FULLMUTEX; on failure close the handle and return the error.
     * -# Wrap the handle in a store (it closes the handle when destroyed).
     * -# Set busy timeout to 5000 ms.
     * -# Execute PRAGMA journal_mode=WAL, PRAGMA synchronous=FULL and PRAGMA foreign_keys=ON.
     * -# Execute the four CREATE TABLE IF NOT EXISTS statements, then PRAGMA user_version=1.
     * -# On any failure of steps 4 to 5 return the error; the store is then destroyed and the handle closed.
     * @post On success the schema exists and each commit is durable.
     * @note The schema version is written unconditionally. An existing database with another user_version is not rejected.
     * @par Complexity
     * O(1) plus the cost of the schema statements.
     */
    [[nodiscard]] static Result<std::shared_ptr<SqliteJobStore>> open(const std::filesystem::path& path);

    /// @brief Closes the database handle. Statements are finalised by their own RAII holders before this runs.
    ~SqliteJobStore() override;
    /// @brief Not copyable: the object owns a database handle.
    SqliteJobStore(const SqliteJobStore&) = delete;
    /// @brief Not assignable: the object owns a database handle.
    SqliteJobStore& operator=(const SqliteJobStore&) = delete;

    /**
     * @brief Reads the whole database into a snapshot.
     * @return The snapshot, or StoreFailure when a statement fails or a stored trigger spec cannot be decoded.
     * @par Algorithm
     * -# Under the mutex, read jobs ordered by id and build an index from job id to position.
     * -# Read job_data and attach each (k, v) pair to its job; rows of unknown jobs are ignored.
     * -# Read triggers ordered by id, decoding each spec with decodeSpec. Remember the first decoding failure and keep reading.
     * -# If a failure was remembered, return it: the load fails as a whole.
     * -# Read inflight ordered by scheduled and return the snapshot.
     * @note No explicit transaction wraps the reads. Consistency relies on the mutex and on the one-process rule.
     * @par Complexity
     * O(rows) with one pass per table.
     */
    [[nodiscard]] Result<StoreSnapshot> load() override;
    /**
     * @brief Inserts or updates a job and replaces its parameters, in one transaction.
     * @param job Job to store.
     * @par Algorithm
     * -# BEGIN IMMEDIATE.
     * -# Upsert the jobs row (INSERT ... ON CONFLICT DO UPDATE). A plain INSERT OR REPLACE is not used: it
     *    would delete the row and cascade-delete the job's triggers.
     * -# DELETE the job_data rows of this job.
     * -# INSERT one job_data row per parameter.
     * -# COMMIT. Any failure returns the error and rolls back.
     * @par Complexity
     * O(p) statements for p parameters, plus one commit.
     */
    [[nodiscard]] Result<void> putJob(const JobDetail& job) override;
    /**
     * @brief Deletes a job row. Its triggers and parameters are removed by the foreign-key cascade.
     * @param jobId Id of the job.
     * @details A single autocommit statement. In-flight records of the job are not touched.
     */
    [[nodiscard]] Result<void> eraseJob(std::string_view jobId) override;
    /**
     * @brief Inserts or updates a trigger row (one autocommit statement).
     * @param trigger Trigger to store.
     * @details Fails with StoreFailure when the job row does not exist (foreign key).
     */
    [[nodiscard]] Result<void> putTrigger(const Trigger& trigger) override;
    /**
     * @brief Deletes a trigger row (one autocommit statement). Unknown ids are not an error.
     * @param triggerId Id of the trigger.
     */
    [[nodiscard]] Result<void> eraseTrigger(std::string_view triggerId) override;
    /**
     * @brief Commits the trigger advance and the in-flight record in one transaction.
     * @param trigger Trigger to write, or empty.
     * @param inflight In-flight record to write, or empty.
     * @par Algorithm
     * -# BEGIN IMMEDIATE.
     * -# If a trigger is given, upsert its row (nextFire, lastFire, remaining, state).
     * -# If an in-flight record is given, INSERT OR REPLACE it.
     * -# COMMIT. Any failure returns the error and rolls back, so neither part is written.
     * @note BEGIN IMMEDIATE takes the write lock at once, so the transaction does not fail later on upgrade.
     * @par Complexity
     * O(log n) per written row, one commit (fsync under synchronous=FULL).
     */
    [[nodiscard]] Result<void> beginFire(const std::optional<Trigger>& trigger,
                                         const std::optional<InflightFire>& inflight) override;
    /**
     * @brief Deletes the in-flight record (one autocommit statement). Unknown ids are not an error.
     * @param fireId Id of the record.
     */
    [[nodiscard]] Result<void> endFire(std::string_view fireId) override;

private:
    /// @brief Wraps an open database handle. Ownership passes to the object, which closes it in its destructor.
    /// @param db Open handle; must not be null in practice because open() checks the result first.
    explicit SqliteJobStore(sqlite3* db) : db_(db) {}
    /**
     * @brief Applies the pragmas and creates the tables (see open).
     * @return Success, or the first failing statement as StoreFailure.
     * @details Runs under the mutex. Statements run in autocommit mode, one by one.
     */
    [[nodiscard]] Result<void> initSchema();

    /// Serialises all calls on the database handle (the handle is also opened with FULLMUTEX).
    std::mutex mutex_;
    /// Open database handle. Closed by the destructor; never null after open() succeeds.
    sqlite3* db_;
};

} // namespace TK4CPP::Scheduler
