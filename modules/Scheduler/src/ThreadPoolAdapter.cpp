/**
 * @file ThreadPoolAdapter.cpp
 * @brief Implementation of ThreadPoolAdapter: task wrappers, bookkeeping of live tasks, and the shutdown wait.
 * @details The public contract and the submit and shutdown algorithms are documented in ThreadPoolAdapter.h.
 */
#include <TK4CPP/Scheduler/ThreadPoolAdapter.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace TK4CPP::Scheduler {

/**
 * @brief Bookkeeping shared between the adapter and its task wrappers.
 * @details Held by shared_ptr by the adapter and by every wrapper, so a wrapper that runs after the adapter is
 * destroyed still has valid state.
 */
struct ThreadPoolAdapter::State {
    /// Guards live and closed.
    std::mutex mutex;
    /// Notified when a wrapper ends, so that shutdown can recheck the live set.
    std::condition_variable cv;
    /**
     * Live tasks keyed by id. Weak references: the pool owns queued and running tasks, so there is no ownership cycle,
     * and a task that the pool destroys without running simply expires.
     */
    std::unordered_map<std::uint64_t, std::weak_ptr<TP::ITask>> live;
    /// Source of the ids used as keys of live.
    std::atomic<std::uint64_t> next{0};
    /// Set by shutdown or by the adapter's destructor. Later submissions are refused.
    bool closed{false};

    /**
     * @brief Drops the entries of tasks that will never run or have already ended.
     * @pre The caller holds mutex.
     * @details An entry is dropped when its task has expired or is Cancelled, Completed or Failed.
     * @par Complexity
     * O(n) for n entries.
     */
    void sweepLocked() {
        for (auto it = live.begin(); it != live.end();) {
            const auto task = it->second.lock();
            const bool gone = !task || task->status() == TP::TaskStatus::Cancelled ||
                              task->status() == TP::TaskStatus::Completed ||
                              task->status() == TP::TaskStatus::Failed;
            it = gone ? live.erase(it) : std::next(it);
        }
    }
};

ThreadPoolAdapter::ThreadPoolAdapter(std::shared_ptr<TP::ThreadPool> pool)
    : ThreadPoolAdapter(std::move(pool), Options{}) {}

ThreadPoolAdapter::ThreadPoolAdapter(std::shared_ptr<TP::ThreadPool> pool, Options options)
    : pool_(std::move(pool)), options_(std::move(options)), state_(std::make_shared<State>()) {
    if (!pool_) {
        throw std::invalid_argument("ThreadPoolAdapter: the pool must not be null");
    }
    if (options_.startPoolIfNeeded && !pool_->isRunning()) {
        pool_->start();
    }
}

std::shared_ptr<ThreadPoolAdapter> ThreadPoolAdapter::createOwning(TP::ThreadPoolConfig config) {
    Options options;
    options.startPoolIfNeeded = true;
    options.stopPoolOnShutdown = true;
    return std::make_shared<ThreadPoolAdapter>(std::make_shared<TP::ThreadPool>(std::move(config)),
                                               std::move(options));
}

ThreadPoolAdapter::~ThreadPoolAdapter() {
    // Task wrappers only reference the shared State, so they stay valid if the adapter dies first.
    std::lock_guard lock(state_->mutex);
    state_->closed = true;
}

bool ThreadPoolAdapter::submit(std::function<void()> task, std::string_view label) {
    const auto state = state_;
    const std::uint64_t id = state->next.fetch_add(1);

    /**
     * @brief Scope guard created inside a task wrapper.
     * @details When the wrapper ends, normally or by exception, the destructor removes the entry and wakes waiters.
     * A task that the pool discards without running never creates this guard; sweepLocked removes its entry instead.
     */
    struct Done {
        /// Shared state to update.
        State& s;
        /// Id of the entry to remove.
        std::uint64_t id;
        ~Done() {
            {
                std::lock_guard lock(s.mutex);
                s.live.erase(id);
            }
            s.cv.notify_all();
        }
    };
    /// Task body: creates the Done guard and runs the submitted function. The lambda owns the function and a reference to the state.
    auto wrapper = [state, id, fn = std::move(task)]() {
        const Done done{*state, id};
        fn();
    };
    auto tpTask = std::make_shared<TP::FunctionTask>(TP::FunctionTask::Func(std::move(wrapper)),
                                                     options_.labelPrefix + std::string(label),
                                                     options_.priority);
    {
        std::lock_guard lock(state->mutex);
        if (state->closed) {
            ++rejected_;
            return false;
        }
        state->live.emplace(id, tpTask);
    }

    if (const auto accepted = pool_->submit(tpTask); !accepted) {
        {
            std::lock_guard lock(state->mutex);
            state->live.erase(id);
        }
        ++rejected_;
        return false;
    }
    return true;
}

void ThreadPoolAdapter::shutdown(bool drainQueue) {
    std::vector<std::shared_ptr<TP::ITask>> toCancel;
    {
        std::lock_guard lock(state_->mutex);
        state_->closed = true;
        if (!drainQueue) {
            for (const auto& entry : state_->live) {
                if (auto t = entry.second.lock()) {
                    toCancel.push_back(std::move(t));
                }
            }
        }
    }
    // A task that has not started becomes Cancelled and never runs; a running one is left alone
    // (cancel() only signals its stop token, which scheduler jobs do not poll).
    for (const auto& t : toCancel) {
        (void)t->cancel();
    }
    toCancel.clear();

    if (options_.stopPoolOnShutdown) {
        try {
            pool_->shutdown(drainQueue);
        } catch (const std::logic_error&) {
            // Called from a pool worker: the pool cannot join itself. The wait below would never
            // end either; this is a documented misuse, so just do not make it worse.
        }
    }

    std::unique_lock lock(state_->mutex);
    for (;;) {
        state_->sweepLocked();
        if (state_->live.empty()) {
            return;
        }
        // Woken by finishing wrappers; the timeout covers tasks the pool discarded behind our back.
        state_->cv.wait_for(lock, std::chrono::milliseconds{20});
    }
}

std::size_t ThreadPoolAdapter::outstanding() const {
    std::lock_guard lock(state_->mutex);
    state_->sweepLocked();
    return state_->live.size();
}

} // namespace TK4CPP::Scheduler
