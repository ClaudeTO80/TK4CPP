/**
 * @file ThreadPoolAdapter.h
 * @brief IExecutor implementation that runs scheduler jobs on a TK4CPP::TP::ThreadPool.
 *
 * The scheduler core only knows @ref TK4CPP::Scheduler::IExecutor; this adapter is what ties it to the
 * TK4CPP Thread module (target `TK4CPP::Thread`, which the Scheduler module depends on).
 */
#pragma once

#include <TK4CPP/Scheduler/Export.h>

#include <TK4CPP/Scheduler/Executor.h>
#include <TK4CPP/ThreadPool/ThreadPool.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace TK4CPP::Scheduler {

/**
 * @brief Runs job executions as tasks of a TK4CPP::TP::ThreadPool.
 *
 * Typical use: one application-wide pool shared with the rest of the program.
 *
 * @code
 * auto pool = std::make_shared<TK4CPP::TP::ThreadPool>(TK4CPP::TP::ThreadPoolConfig::ioBound());
 * pool->start();
 *
 * JobScheduler::Options options;
 * options.executor = std::make_shared<ThreadPoolAdapter>(pool);
 * JobScheduler scheduler(std::move(options));
 * @endcode
 *
 * ### Ownership
 * - **Borrowed pool** (default): the adapter never starts or stops the pool. On IExecutor::shutdown() it waits
 *   only for the tasks it submitted, so other users of the pool are unaffected and the pool stays usable.
 * - **Owned pool** (@ref createOwning, or Options::stopPoolOnShutdown): the pool is shut down as well.
 *
 * ### Behaviour
 * - Each execution becomes one TP::FunctionTask named `labelPrefix + jobId` (visible in the pool's events and
 *   logs) with Options::priority.
 * - A refused submission (pool not running, bounded queue full, adapter closed) makes submit return false.
 *   The scheduler reports it to its listeners; rejected() counts the refusals.
 * - shutdown(true) waits for every task of this adapter, queued or running. shutdown(false) cancels the tasks
 *   that have not started and waits for the running ones. Running tasks are never interrupted.
 *
 * @note Use a pool with `OverflowPolicy::Reject` (the default) or an unbounded queue. With
 *       `OverflowPolicy::Block` a full queue blocks the scheduler's dispatcher thread inside submit and
 *       delays every trigger.
 * @note Do not call JobScheduler::shutdown() from a job running on the pool: it would wait for itself.
 * @warning The destructor does not wait for outstanding tasks. JobScheduler's destructor shuts the executor
 *          down first, so this matters only when the adapter is used without a scheduler.
 * @sa IExecutor, ThreadPoolExecutor, JobScheduler::Options
 */
class TK4CPP_SCHEDULER_EXPORT ThreadPoolAdapter final : public IExecutor {
public:
    /// @brief Tuning of the adapter. Each member has a default that suits a shared, borrowed pool.
    struct Options {
        TP::Priority priority{TP::Priority::Normal}; ///< Priority of every submitted task.
        std::string labelPrefix{"scheduler:"};       ///< Prefix of the task names.
        bool startPoolIfNeeded{false};               ///< Call ThreadPool::start() if it is not running.
        bool stopPoolOnShutdown{false};              ///< Also shut the pool down in shutdown().
    };

    /**
     * @brief Uses an existing pool without taking over its lifecycle.
     * @param pool Pool to run jobs on. Kept alive by the adapter. Must not be null.
     * @throws std::invalid_argument if pool is null.
     * @details With the default options the pool is not started here. It must already be running before the first
     * fire, otherwise every submission is refused. See Options::startPoolIfNeeded.
     */
    explicit ThreadPoolAdapter(std::shared_ptr<TP::ThreadPool> pool);

    /**
     * @brief Uses an existing pool with the given options.
     * @param pool    Pool to run jobs on. Kept alive by the adapter. Must not be null.
     * @param options Tuning, see Options.
     * @throws std::invalid_argument if pool is null.
     * @details If options.startPoolIfNeeded is set and the pool is not running, ThreadPool::start is called here.
     */
    ThreadPoolAdapter(std::shared_ptr<TP::ThreadPool> pool, Options options);

    /**
     * @brief Creates a private pool, starts it, and stops it when the scheduler shuts down.
     * @param config Pool configuration, for example TP::ThreadPoolConfig::ioBound().
     * @return A shared adapter whose pool is running. IExecutor::shutdown stops that pool.
     * @details Equivalent to a new pool with Options::startPoolIfNeeded and Options::stopPoolOnShutdown both set.
     * @throws Exceptions from the pool constructor are propagated unchanged.
     */
    [[nodiscard]] static std::shared_ptr<ThreadPoolAdapter> createOwning(
        TP::ThreadPoolConfig config = TP::ThreadPoolConfig::defaults());

    /**
     * @brief Marks the adapter closed. Does not wait for outstanding tasks (see the class warning).
     * @details Task wrappers hold the shared bookkeeping state, so a wrapper that runs later stays valid.
     */
    ~ThreadPoolAdapter() override;
    /// @brief Not copyable: the adapter owns bookkeeping shared with its tasks.
    ThreadPoolAdapter(const ThreadPoolAdapter&) = delete;
    /// @brief Not assignable: the adapter owns bookkeeping shared with its tasks.
    ThreadPoolAdapter& operator=(const ThreadPoolAdapter&) = delete;

    /**
     * @brief Submits one execution to the pool (see IExecutor::submit).
     * @param task  Work to run exactly once. It is wrapped so that its bookkeeping entry is removed when it ends.
     * @param label Job id. The pool task is named labelPrefix + label.
     * @return true if the pool accepted the task. false if the adapter is closed or the pool refused it; the refusal is
     *         counted in rejected().
     * @par Algorithm
     * -# Take the next id from an atomic counter. Build a wrapper that holds the shared state and the task, and a
     *    TP::FunctionTask with the name and priority.
     * -# Under the state mutex: if the adapter is closed, count a rejection and return false. Otherwise record a weak
     *    reference to the pool task under its id.
     * -# Submit the pool task. If the pool refuses it, remove the entry, count a rejection and return false.
     * -# Return true.
     * @par Complexity
     * O(1) plus the pool's submit cost. The bookkeeping insert and erase are O(1) on average.
     */
    [[nodiscard]] bool submit(std::function<void()> task, std::string_view label) override;

    /**
     * @brief Closes the adapter and waits for its tasks.
     * @param drainQueue true: wait for every queued and running task. false: cancel the tasks that have not started,
     *        then wait for the running ones.
     * @details Algorithm:
     * -# Under the state mutex: mark the adapter closed. If drainQueue is false, collect the weak references of all live tasks.
     * -# Cancel the collected tasks. A task that has not started becomes Cancelled and never runs. A running task only
     *    receives a stop request, which scheduler jobs do not poll.
     * -# If the adapter owns the pool, shut the pool down with the same drainQueue. A std::logic_error (raised when called
     *    from a pool worker) is swallowed.
     * -# Loop: sweep the entries of finished or discarded tasks; return when none is left; otherwise wait up to 20 ms
     *    on the condition variable (each finishing task wakes it) and repeat. The timeout covers tasks the pool discarded
     *    without running them.
     * @warning Must not be called from a task of this adapter's pool: the task's own entry is still live, so the wait never ends.
     * @par Complexity
     * O(n) per sweep for n live entries, repeated until the last task ends.
     */
    void shutdown(bool drainQueue) override;

    /**
     * @brief Tasks accepted by this adapter that have not finished (queued or running).
     * @return Number of live entries after a sweep that drops tasks already completed, cancelled or destroyed.
     * @par Complexity
     * O(n) for n live entries.
     */
    [[nodiscard]] std::size_t outstanding() const;

    /// @brief Submissions refused so far (pool not running, queue full, adapter shut down).
    [[nodiscard]] std::uint64_t rejected() const noexcept { return rejected_.load(); }

    /// @brief The underlying pool.
    [[nodiscard]] const std::shared_ptr<TP::ThreadPool>& pool() const noexcept { return pool_; }

private:
    /// Shared bookkeeping, defined in ThreadPoolAdapter.cpp. Kept alive by the adapter and by every task wrapper.
    struct State;

    /// Pool that runs the tasks. Shared with the application (borrowed) or owned when createOwning was used.
    std::shared_ptr<TP::ThreadPool> pool_;
    /// Options copied at construction.
    Options options_;
    /// Bookkeeping shared with the task wrappers. The adapter never releases it while wrappers may still run.
    std::shared_ptr<State> state_;
    /// Number of refused submissions. Read through rejected().
    std::atomic<std::uint64_t> rejected_{0};
};

} // namespace TK4CPP::Scheduler
