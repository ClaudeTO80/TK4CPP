/**
 * @file Process.cpp
 * @brief Platform independent part of TK4CPP::Process: state machine, output routing, run_sync().
 *
 * @details
 * Everything that does not touch an OS primitive is here: request validation, the lifecycle
 * state machine (Created, Running, Finished, Failed), the monitor thread body, the escalation in
 * terminate(), the stdin bookkeeping, output routing to the capture buffer, the file sinks and
 * the callback, and the public Process facade. OS work is delegated to the platform hooks
 * declared in ProcessImpl.hpp and implemented in ProcessPosix.cpp or ProcessWin32.cpp.
 *
 * @par Algorithm: monitor thread (all platforms)
 * 1. platform_wait_exit() blocks until the direct child has exited (zombie kept on POSIX).
 * 2. Under mu_: if the tree is owned and kill_tree_on_exit is set, platform_kill_locked() sweeps
 *    the descendants. platform_reap_locked() then collects the status and reaped_ is set.
 * 3. stdin is shut and the I/O side is woken, so no more bytes are written to the child.
 * 4. platform_drain(output_drain_timeout) waits for EOF on the pipes. On timeout the pipes are
 *    abandoned and a WaitFailed warning is recorded.
 * 5. Under mu_: output_incomplete_ is set, state_ becomes Finished and waiters are notified.
 * 6. on_exit(status_) runs if set. Exceptions are swallowed.
 * 7. monitor_done_ is set.
 *
 * @par Complexity
 * The monitor does O(1) work apart from the bounded waits and the tree sweep.
 */
#include "ProcessImpl.hpp"

#include <algorithm>
#include <utility>

namespace TK4CPP::Process {

/** @brief Definitions of the globals declared in the detail namespace of ProcessImpl.hpp. */
namespace detail {
/** @brief Marker of the Impl whose worker thread the current thread is; nullptr on ordinary threads. */
thread_local const void* tl_worker_owner = nullptr;
} // namespace detail

/** @brief Helpers private to this translation unit. */
namespace {

/** @brief Monotonic clock for durations and for the run_sync() timeout. */
using Clock = std::chrono::steady_clock;

/**
 * @brief Rejects requests that cannot be honoured identically on every platform.
 * @param exe  Executable path as given to the constructor.
 * @param args argv[1..].
 * @param o    Launch policy.
 * @return Empty when the request is acceptable.
 * @retval ErrorCode::InvalidArgument An empty executable; an embedded NUL in the executable, an argument,
 *         a path or an environment entry; an environment entry without '=', with an empty name or with '='
 *         as its first character; an unset name that is empty, contains '=' or contains a NUL.
 * @par Algorithm
 * 1. Reject an empty or NUL-containing executable.
 * 2. Reject NUL bytes in every argument, working_directory, stdout_filepath and stderr_filepath.
 * 3. Each environment entry must contain '=' that is not at position 0, and no NUL.
 * 4. Each unset name must be non-empty, NUL-free and free of '='.
 * @par Complexity
 * O(total number of bytes in all strings).
 */
Expected<void> validate(const std::string& exe, const std::vector<std::string>& args, const Options& o) {
    using detail::fail;
    using detail::has_nul;
    if (exe.empty()) return fail(ErrorCode::InvalidArgument, 0, "Executable path is empty");
    if (has_nul(exe)) return fail(ErrorCode::InvalidArgument, 0, "Executable contains an embedded NUL");
    for (const auto& a : args)
        if (has_nul(a)) return fail(ErrorCode::InvalidArgument, 0, "Argument contains an embedded NUL");
    if (has_nul(o.working_directory) || has_nul(o.stdout_filepath) || has_nul(o.stderr_filepath))
        return fail(ErrorCode::InvalidArgument, 0, "Path contains an embedded NUL");
    for (const auto& e : o.environment) {
        const auto eq = e.find('=');
        if (eq == std::string::npos || eq == 0 || has_nul(e))
            return fail(ErrorCode::InvalidArgument, 0, "Environment entries must use NAME=VALUE: '" + e + "'");
    }
    for (const auto& u : o.unset_environment)
        if (u.empty() || has_nul(u) || u.find('=') != std::string::npos)
            return fail(ErrorCode::InvalidArgument, 0, "Invalid name in unset_environment");
    // A cap that the host cannot apply is reported later (LimitsStatus); a meaningless value is a caller error.
    if (o.limits.memory_max_bytes && *o.limits.memory_max_bytes == 0)
        return fail(ErrorCode::InvalidArgument, 0, "limits.memory_max_bytes must be greater than zero");
    if (o.limits.cpu_cores && !(*o.limits.cpu_cores > 0.0))
        return fail(ErrorCode::InvalidArgument, 0, "limits.cpu_cores must be greater than zero");
    return {};
}

} // namespace

// ============================================================================================
// Impl: lifecycle
// ============================================================================================

/**
 * @brief Moves the request into the implementation object. No system call is made.
 * @param exe  Executable name or path.
 * @param args argv[1..].
 * @param opts Launch policy.
 */
Process::Impl::Impl(std::string exe, std::vector<std::string> args, Options opts)
    : executable_(std::move(exe)), arguments_(std::move(args)), options_(std::move(opts)) {
    // The requested flags are known now; enforced and reason are filled in by the launch.
    limits_.memory.requested = options_.limits.memory_max_bytes.has_value();
    limits_.cpu.requested = options_.limits.cpu_cores.has_value();
}

/**
 * @brief True when stdin is connected to a pipe.
 * @return stdin_mode == Pipe, or stdin_data is non-empty.
 */
bool Process::Impl::wants_stdin_pipe() const noexcept {
    return options_.stdin_mode == StdinMode::Pipe || !options_.stdin_data.empty();
}

/**
 * @brief Starts the child. Implements Process::start().
 * @return Empty on success, otherwise the typed error. The error is also stored for last_error().
 * @pre state_ is Created. Otherwise InvalidState ("Process can only be started once") is returned.
 * @post On success the state is Running. On failure it is Failed, both file sinks are closed,
 *       stdin is shut and waiters are notified.
 * @par Algorithm
 * 1. Lock mu_ and reject any state other than Created.
 * 2. start_locked() performs validation, file opening, platform_start(), the transition to Running,
 *    the stdin setup and the monitor thread creation.
 * 3. On failure: set Failed, close the sinks, shut stdin, notify and store the error.
 * @par Thread safety
 * Serialised by mu_. The spawn happens with mu_ held, so no other lifecycle call sees a half-started state.
 */
Expected<void> Process::Impl::start() {
    std::lock_guard<std::mutex> lk(mu_);
    if (state_ != State::Created)
        return detail::fail(ErrorCode::InvalidState, 0, "Process can only be started once");
    auto r = start_locked();
    if (!r) {
        state_ = State::Failed;
        out_file_.close();
        err_file_.close();
        stdin_queue.shut();
        cv_.notify_all();
        {
            std::lock_guard<std::mutex> d(diag_mu_);
            error_ = r.error();
        }
    }
    return r;
}

/**
 * @brief Performs the launch steps. Called by start() with mu_ held.
 * @return Empty on success.
 * @par Algorithm
 * 1. validate(). Failure is InvalidArgument.
 * 2. Open stdout_filepath. Then open stderr_filepath unless it is merged or equal to stdout; when equal,
 *    one shared sink is used (err_file_shared_). Each open truncates or appends per append_to_files.
 *    Failure is OutputFileFailed.
 * 3. platform_start(): working directory, environment, argv, pipes, spawn and the I/O worker.
 * 4. started_at_ = now. The state becomes Running.
 * 5. Pipe mode with stdin_data: queue the data with force, close the queue and wake the I/O side.
 *    Otherwise shut the queue so that later writes fail with StdinClosed.
 * 6. Create the monitor thread. It holds a shared reference to this object.
 * 7. If the thread cannot be created, the child is killed and reaped, stdin is shut, output is drained for
 *    at most 500 ms, OS resources are released, and SpawnFailed is returned.
 * @note Steps 1 and 2 happen before any child exists. Step 7 is the only place where this function kills a child.
 */
Expected<void> Process::Impl::start_locked() {
    if (auto v = validate(executable_, arguments_, options_); !v) return v;

    if (!options_.stdout_filepath.empty())
        if (auto r = out_file_.open(options_.stdout_filepath, options_.append_to_files); !r) return r;
    if (!options_.merge_stderr_to_stdout && !options_.stderr_filepath.empty()) {
        if (options_.stderr_filepath == options_.stdout_filepath) err_file_shared_ = true;
        else if (auto r = err_file_.open(options_.stderr_filepath, options_.append_to_files); !r) return r;
    }

    if (auto r = platform_start(); !r) return r;
    started_at_ = Clock::now();
    state_ = State::Running;

    if (wants_stdin_pipe()) {
        if (!options_.stdin_data.empty()) {
            (void)stdin_queue.push(options_.stdin_data, 0, /*force=*/true);
            stdin_queue.close();
            platform_wake_stdin();
        }
    } else {
        stdin_queue.shut();
    }

    try {
        monitor_ = std::thread([self = shared_from_this()] {
            detail::tl_worker_owner = self.get();
            self->monitor_main();
        });
    } catch (const std::exception& ex) {
        // Extremely rare (resource exhaustion): do not leave an unobserved child behind.
        platform_kill_locked();
        platform_reap_locked();
        reaped_ = true;
        stdin_queue.shut();
        platform_wake_stdin();
        platform_drain(std::chrono::milliseconds(500));
        platform_release();
        return detail::fail(ErrorCode::SpawnFailed, 0, std::string("Cannot create monitor thread: ") + ex.what());
    }
    return {};
}

/**
 * @brief Body of the monitor thread: wait for exit, reap, drain, finish, notify.
 * @details See the algorithm in the file documentation. The monitor sweeps the tree while the direct
 *          child is still an unreaped zombie, so its pid and process group cannot be recycled yet.
 *          That is the only race-free moment for the sweep.
 * @warning On POSIX with SIGCHLD ignored, the zombie does not exist (see platform_wait_exit()).
 */
void Process::Impl::monitor_main() {
    platform_wait_exit();
    {
        std::lock_guard<std::mutex> lk(mu_);
        // The direct child is still a zombie here, so its pid/pgid cannot be recycled yet:
        // this is the only moment where sweeping leftover descendants is race-free.
        if (tree_managed_ && options_.kill_tree_on_exit) {
            // The sweep is not a user request: it must not overwrite the signal that caused the exit.
            const int requested = request_signal_;
            platform_kill_locked();
            request_signal_ = requested;
        }
        status_ = platform_reap_locked();
        reaped_ = true;
        ended_at_ = Clock::now();
        cv_.notify_all();
    }
    stdin_queue.shut();
    platform_wake_stdin();
    const bool drained = platform_drain(options_.output_drain_timeout);
    platform_release();
    if (!drained)
        note_error({ErrorCode::WaitFailed, 0,
                    "Output pipes were still open after the child exited (detached descendant?); output abandoned"});
    {
        std::lock_guard<std::mutex> lk(mu_);
        output_incomplete_ = !drained;
        state_ = State::Finished;
        cv_.notify_all();
    }
    if (options_.on_exit) {
        try { options_.on_exit(status_); } catch (...) {}
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        monitor_done_ = true;
        cv_.notify_all();
    }
}

/**
 * @brief Implements Process::is_running().
 * @return true iff the state is Running.
 */
bool Process::Impl::is_running() const {
    std::lock_guard<std::mutex> lk(mu_);
    return state_ == State::Running;
}

/**
 * @brief Implements Process::wait().
 * @return The final status.
 * @retval ErrorCode::InvalidState The object was never started or the start failed.
 * @note Blocks on cv_ until the state is Finished. There is no timeout.
 */
Expected<ExitStatus> Process::Impl::wait() {
    std::unique_lock<std::mutex> lk(mu_);
    if (state_ == State::Created || state_ == State::Failed)
        return detail::fail(ErrorCode::InvalidState, 0, "Process has not been started");
    cv_.wait(lk, [&] { return state_ == State::Finished; });
    return status_;
}

/**
 * @brief Implements Process::wait_for().
 * @param timeout Maximum wait. Negative values are treated as zero. Values of at least one year wait
 *                without a deadline (this also avoids overflow of the time point).
 * @return true if the state reached Finished in time. false at once for Created and Failed.
 */
bool Process::Impl::wait_for(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lk(mu_);
    if (state_ == State::Created || state_ == State::Failed) return false;
    if (timeout < std::chrono::milliseconds::zero()) timeout = std::chrono::milliseconds::zero();
    if (timeout >= std::chrono::hours(24 * 365)) {   // effectively infinite; also avoids time_point overflow
        cv_.wait(lk, [&] { return state_ == State::Finished; });
        return true;
    }
    return cv_.wait_for(lk, timeout, [&] { return state_ == State::Finished; });
}

/**
 * @brief Implements Process::kill(). Signals the child when Running and not yet reaped.
 * @details Holds mu_ while signalling, so reaped_ cannot change during the signal.
 *          POSIX: SIGKILL to the group or the child. Windows: TerminateJobObject or TerminateProcess.
 */
void Process::Impl::kill() {
    std::lock_guard<std::mutex> lk(mu_);
    if (state_ == State::Running && !reaped_) platform_kill_locked();
}

/**
 * @brief Implements Process::terminate(): graceful stop, escalating to kill.
 * @return true if the child was already gone or exited within terminate_grace. false if it had to be killed,
 *         or if the state was not Running (then the result is true only when already Finished).
 * @par Algorithm
 * 1. If the state is not Running, return (state_ == Finished).
 * 2. If the child is not reaped: platform_terminate_locked() asks for a graceful stop.
 *    - If the request was possible, wait on cv_ for at most terminate_grace, until reaped_.
 *      graceful = reaped_ at that point.
 *    - If it was not possible (Windows without a top-level window), graceful = false and do not wait.
 * 3. If not graceful and not reaped: platform_kill_locked().
 * 4. Unless the caller is a worker of this object, wait until the state is Finished.
 * 5. Return graceful.
 * @par Complexity
 * \f[ t_{\text{terminate}} \le g + t_{\text{kill}} + T_d \f]  with g = terminate_grace and T_d = output_drain_timeout.
 * @note cv_.wait_for() releases mu_, so the monitor can reap the child during the grace period.
 */
bool Process::Impl::terminate() {
    std::unique_lock<std::mutex> lk(mu_);
    if (state_ != State::Running) return state_ == State::Finished;
    bool graceful = true;
    if (!reaped_) {
        if (platform_terminate_locked()) {
            const auto grace = std::max(options_.terminate_grace, std::chrono::milliseconds::zero());
            graceful = cv_.wait_for(lk, grace, [&] { return reaped_; });
        } else {
            graceful = false;
        }
        if (!graceful && !reaped_) platform_kill_locked();
    }
    // Contract: when terminate() returns the child is gone and its output drained, so that
    // exit_status() / read_stdout() are final. A worker thread cannot wait for itself.
    if (detail::tl_worker_owner != this)
        cv_.wait(lk, [&] { return state_ == State::Finished; });
    return graceful;
}

/**
 * @brief Destructor path: kills a running child, then joins the monitor thread.
 * @details When called from one of this object's own workers (a callback destroyed the Process),
 *          the monitor is detached instead of joined. The shared state then lives until the workers unwind.
 * @post When the caller is not a worker, the monitor has been joined and no further callback runs.
 */
void Process::Impl::shutdown() {
    const bool in_worker = detail::tl_worker_owner == this;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (state_ == State::Running && !reaped_) platform_kill_locked();
    }
    if (in_worker) {
        // Destroyed from one of our own callbacks: we cannot wait for ourselves. The shared
        // state stays alive until the worker threads unwind.
        if (monitor_.joinable() && monitor_.get_id() != std::this_thread::get_id()) monitor_.detach();
        return;
    }
    if (monitor_.joinable()) monitor_.join();
}

/**
 * @brief Joins or detaches the monitor thread, releases OS resources and frees the Native block.
 * @details If the destructor runs on the monitor thread itself, that thread is detached.
 */
Process::Impl::~Impl() {
    if (monitor_.joinable()) {
        if (monitor_.get_id() == std::this_thread::get_id()) monitor_.detach();
        else monitor_.join();
    }
    platform_release();
    platform_destroy_native();
}

// ============================================================================================
// Impl: stdin and accessors
// ============================================================================================

/**
 * @brief Implements Process::write_stdin().
 * @details Empty data succeeds at once. Otherwise: the mode must be Pipe (StdinClosed), and the state must be
 *          Running (InvalidState). Then StdinQueue::push() with max_stdin_queue_bytes, and the I/O side is woken.
 * @par Complexity
 * O(|data|) for the copy.
 */
Expected<void> Process::Impl::write_stdin(std::string_view data) {
    if (data.empty()) return {};
    if (!wants_stdin_pipe())
        return detail::fail(ErrorCode::StdinClosed, 0, "stdin is not in StdinMode::Pipe");
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (state_ != State::Running)
            return detail::fail(ErrorCode::InvalidState, 0, "Process is not running");
    }
    auto r = stdin_queue.push(data, options_.max_stdin_queue_bytes);
    if (r) platform_wake_stdin();
    return r;
}

/** @brief Implements Process::close_stdin(). Closes the queue (pending bytes are still delivered) and wakes the I/O side. */
void Process::Impl::close_stdin() {
    stdin_queue.close();
    platform_wake_stdin();
}

/** @brief Implements Process::pid(). @return The child pid, or -1. */
long long Process::Impl::pid() const { std::lock_guard<std::mutex> lk(mu_); return pid_; }

/** @brief Implements Process::exit_status(). @return The status once Finished, otherwise std::nullopt. */
std::optional<ExitStatus> Process::Impl::exit_status() const {
    std::lock_guard<std::mutex> lk(mu_);
    if (state_ != State::Finished) return std::nullopt;
    return status_;
}

/** @brief Implements Process::tree_managed(). @return Whether the tree is owned. */
bool Process::Impl::tree_managed() const { std::lock_guard<std::mutex> lk(mu_); return tree_managed_; }
/** @brief Implements Process::output_incomplete(). @return Whether the pipes were abandoned. */
bool Process::Impl::output_incomplete() const { std::lock_guard<std::mutex> lk(mu_); return output_incomplete_; }

/**
 * @brief Implements the duration of Result.
 * @return Milliseconds from start to reaping, or to now while the child is alive. Zero if never started or failed.
 */
std::chrono::milliseconds Process::Impl::duration() const {
    std::lock_guard<std::mutex> lk(mu_);
    if (state_ == State::Created || state_ == State::Failed) return {};
    const auto end = reaped_ ? ended_at_ : Clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(end - started_at_);
}

/** @brief Implements Process::child_exited(). @return true once the child has been reaped. */
bool Process::Impl::child_exited() const { std::lock_guard<std::mutex> lk(mu_); return reaped_; }

/**
 * @brief Implements Process::identity().
 * @return The identity captured at spawn, as long as the child is not reaped. After reaping the PID may be recycled,
 *         so no identity is returned.
 */
std::optional<ProcessIdentity> Process::Impl::identity() const {
    std::lock_guard<std::mutex> lk(mu_);
    if (reaped_) return std::nullopt;
    return identity_;
}

/** @brief Implements Process::resource_usage(). @return The usage once reaped, otherwise std::nullopt. */
std::optional<ResourceUsage> Process::Impl::resource_usage() const {
    std::lock_guard<std::mutex> lk(mu_);
    if (!reaped_) return std::nullopt;
    return resources_;
}

/** @brief Implements Process::limits_status(). @return A copy of the enforcement outcome, taken under mu_. */
LimitsStatus Process::Impl::limits_status() const { std::lock_guard<std::mutex> lk(mu_); return limits_; }

/** @brief Implements Process::read_stdout(). @return Copy of the capture buffer, taken under out_mu_. */
std::string Process::Impl::read_stdout() const { std::lock_guard<std::mutex> l(out_mu_); return out_buf_; }
/** @brief Implements Process::read_stderr(). @return Copy of the stderr capture buffer, taken under out_mu_. */
std::string Process::Impl::read_stderr() const { std::lock_guard<std::mutex> l(out_mu_); return err_buf_; }
/** @brief Implements Process::stdout_truncated(). @return out_trunc_. */
bool Process::Impl::stdout_truncated() const { std::lock_guard<std::mutex> l(out_mu_); return out_trunc_; }
/** @brief Implements Process::stderr_truncated(). @return err_trunc_. */
bool Process::Impl::stderr_truncated() const { std::lock_guard<std::mutex> l(out_mu_); return err_trunc_; }

/** @brief Implements Process::last_error(). @return Copy of error_, taken under diag_mu_. */
std::optional<Error> Process::Impl::last_error() const {
    std::lock_guard<std::mutex> l(diag_mu_);
    return error_;
}

/**
 * @brief Records @p e unless an error is already stored.
 * @param e Error to record. Later errors are discarded, so the root cause is kept.
 */
void Process::Impl::note_error(Error e) {
    std::lock_guard<std::mutex> l(diag_mu_);
    if (!error_) error_ = std::move(e);   // keep the first (root-cause) problem
}

/**
 * @brief Routes one chunk of output to the capture buffer, the file sink and the callback.
 * @param data   Bytes from a pipe. Valid only during the call.
 * @param is_err true for stderr. Forced to false when merge_stderr_to_stdout is set.
 * @par Algorithm
 * 1. Under out_mu_: copy as much as fits below max_capture_bytes into the stream's buffer (nothing when the
 *    cap is 0), and set the truncation flag if bytes were dropped.
 * 2. Under out_mu_: write the chunk to the stream's file. The stdout file also receives stderr when both
 *    name the same path. On a write error the sink is closed, which stops further writes but not the child,
 *    and OutputFileFailed is recorded.
 * 3. Outside out_mu_: call the stream's callback under cb_mu_, so callbacks never overlap across streams.
 *    Exceptions from the callback are swallowed.
 * @par Capture bound
 * \f[ n_{\text{take}} = \min\bigl(\mathit{max\_capture\_bytes} - |\mathit{buf}|,\; |\mathit{data}|\bigr) \f]
 * @par Complexity
 * O(|data|) per call. The capture copy is bounded by max_capture_bytes in total.
 */
void Process::Impl::consume(std::string_view data, bool is_err) {
    if (data.empty()) return;
    if (options_.merge_stderr_to_stdout) is_err = false;
    bool file_failed = false;
    {
        std::lock_guard<std::mutex> l(out_mu_);
        const std::size_t cap = options_.max_capture_bytes;
        if (cap != 0) {
            auto& buf = is_err ? err_buf_ : out_buf_;
            auto& trunc = is_err ? err_trunc_ : out_trunc_;
            const std::size_t room = buf.size() < cap ? cap - buf.size() : 0;
            const std::size_t take = std::min(room, data.size());
            buf.append(data.data(), take);
            if (take < data.size()) trunc = true;
        }
        detail::FileSink& f = (is_err && !err_file_shared_) ? err_file_ : out_file_;
        if (f.is_open() && !f.write(data)) {
            f.close();   // stop hammering a broken target; the child keeps running
            file_failed = true;
        }
    }
    if (file_failed)
        note_error({ErrorCode::OutputFileFailed, 0, "Writing the process output file failed; redirection stopped"});
    const auto& cb = is_err ? options_.on_stderr : options_.on_stdout;
    if (cb) {
        std::lock_guard<std::mutex> l(cb_mu_);
        try { cb(data); } catch (...) { /* a user callback must never kill the reader */ }
    }
}

// ============================================================================================
// Public facade
// ============================================================================================

/**
 * @brief Implements the constructor: creates the shared implementation object.
 * @throws std::bad_alloc if the shared state cannot be allocated.
 */
Process::Process(std::string executable, std::vector<std::string> arguments, Options options)
    : m_impl(std::make_shared<Impl>(std::move(executable), std::move(arguments), std::move(options))) {}

/** @brief Implements the destructor: shutdown() of the shared state when one is held. */
Process::~Process() { if (m_impl) m_impl->shutdown(); }
/** @brief Move constructor; the source is left without a shared state. */
Process::Process(Process&&) noexcept = default;

/**
 * @brief Move assignment: shuts down the currently held process (if any), then takes over @p other.
 * @param other Source, left without a shared state.
 * @return *this.
 */
Process& Process::operator=(Process&& other) noexcept {
    if (this != &other) {
        if (m_impl) m_impl->shutdown();
        m_impl = std::move(other.m_impl);
    }
    return *this;
}

namespace {
/** @brief Error returned by calls made on a moved-from Process. @return InvalidState. */
Expected<void> moved_from() { return detail::fail(ErrorCode::InvalidState, 0, "Invalid moved-from Process"); }
}

/** @brief Forwards to Impl::start(). @return InvalidState for a moved-from object. */
Expected<void> Process::start() { return m_impl ? m_impl->start() : moved_from(); }
/** @brief Forwards to Impl::is_running(). @return false for a moved-from object. */
bool Process::is_running() const { return m_impl && m_impl->is_running(); }
/** @brief Forwards to Impl::wait(). @return InvalidState for a moved-from object. */
Expected<ExitStatus> Process::wait() {
    if (!m_impl) return std::unexpected(moved_from().error());
    return m_impl->wait();
}
/** @brief Forwards to Impl::wait_for(). @return false for a moved-from object. */
bool Process::wait_for(std::chrono::milliseconds t) { return m_impl && m_impl->wait_for(t); }
/** @brief Forwards to Impl::terminate(). @return false for a moved-from object. */
bool Process::terminate() { return m_impl && m_impl->terminate(); }
/** @brief Forwards to Impl::kill(). Does nothing for a moved-from object. */
void Process::kill() { if (m_impl) m_impl->kill(); }
/** @brief Forwards to Impl::write_stdin(). @return InvalidState for a moved-from object. */
Expected<void> Process::write_stdin(std::string_view d) { return m_impl ? m_impl->write_stdin(d) : moved_from(); }
/** @brief Forwards to Impl::close_stdin(). Does nothing for a moved-from object. */
void Process::close_stdin() { if (m_impl) m_impl->close_stdin(); }
/** @brief Forwards to Impl::pid(). @return -1 for a moved-from object. */
long long Process::pid() const { return m_impl ? m_impl->pid() : -1; }
/** @brief Forwards to Impl::exit_status(). @return std::nullopt for a moved-from object. */
std::optional<ExitStatus> Process::exit_status() const { return m_impl ? m_impl->exit_status() : std::nullopt; }
/** @brief Forwards to Impl::tree_managed(). @return false for a moved-from object. */
bool Process::tree_managed() const { return m_impl && m_impl->tree_managed(); }
/** @brief Forwards to Impl::read_stdout(). @return Empty string for a moved-from object. */
std::string Process::read_stdout() const { return m_impl ? m_impl->read_stdout() : std::string{}; }
/** @brief Forwards to Impl::read_stderr(). @return Empty string for a moved-from object. */
std::string Process::read_stderr() const { return m_impl ? m_impl->read_stderr() : std::string{}; }
/** @brief Forwards to Impl::stdout_truncated(). @return false for a moved-from object. */
bool Process::stdout_truncated() const { return m_impl && m_impl->stdout_truncated(); }
/** @brief Forwards to Impl::stderr_truncated(). @return false for a moved-from object. */
bool Process::stderr_truncated() const { return m_impl && m_impl->stderr_truncated(); }
/** @brief Forwards to Impl::output_incomplete(). @return false for a moved-from object. */
bool Process::output_incomplete() const { return m_impl && m_impl->output_incomplete(); }
/** @brief Forwards to Impl::last_error(). @return std::nullopt for a moved-from object. */
std::optional<Error> Process::last_error() const { return m_impl ? m_impl->last_error() : std::nullopt; }
/** @brief Forwards to Impl::child_exited(). @return false for a moved-from object. */
bool Process::child_exited() const { return m_impl && m_impl->child_exited(); }
/** @brief Forwards to Impl::identity(). @return std::nullopt for a moved-from object. */
std::optional<ProcessIdentity> Process::identity() const { return m_impl ? m_impl->identity() : std::nullopt; }
/** @brief Forwards to Impl::resource_usage(). @return std::nullopt for a moved-from object. */
std::optional<ResourceUsage> Process::resource_usage() const { return m_impl ? m_impl->resource_usage() : std::nullopt; }
/** @brief Forwards to Impl::limits_status(). @return Neutral status for a moved-from object. */
LimitsStatus Process::limits_status() const { return m_impl ? m_impl->limits_status() : LimitsStatus{}; }

/**
 * @brief Read-only probe of an identity. Public entry point of ProcessAttach.hpp.
 * @param id Identity to check.
 * @return The state reported by the platform back-end.
 */
AttachState probe_identity(const ProcessIdentity& id) { return detail::platform_probe_identity(id); }

/**
 * @brief Implements Process::run_sync().
 * @details Copies the stop token before the options are moved into a local Process, then polls in slices
 *          of 20 ms until the child finishes, the token is stopped or the timeout elapses.
 * @par Algorithm
 * 1. Copy options.cancel. Construct and start the local Process. Return its error on failure.
 * 2. Loop: wait_for(20 ms). If it finished, leave the loop.
 * 3. If the stop token was requested, set cancelled and leave the loop.
 * 4. If the timeout elapsed (never for the unlimited value), set timed_out and leave the loop.
 * 5. If cancelled or timed out: terminate().
 * 6. wait() for the status, then copy stdout, stderr, the truncation flags, the pid, the duration
 *    (Impl::duration()) and last_error() into the Result.
 * @par Complexity
 * \f[ n_{\text{wake}} \approx \frac{t_{\text{run}}}{20\,\text{ms}} \f]  wake-ups while the child runs. Copying the output is O(captured bytes).
 */
Expected<Result> Process::run_sync(std::string executable, std::vector<std::string> arguments,
                                   std::chrono::milliseconds timeout, Options options) {
    const std::stop_token cancel = options.cancel;
    Process p(std::move(executable), std::move(arguments), std::move(options));
    if (auto s = p.start(); !s) return std::unexpected(s.error());

    Result r;
    const auto begin = Clock::now();
    const bool unlimited = timeout >= std::chrono::hours(24 * 365);
    constexpr auto kSlice = std::chrono::milliseconds(20);   // cancel/timeout polling granularity only
    for (;;) {
        if (p.wait_for(kSlice)) break;
        if (cancel.stop_requested()) { r.cancelled = true; break; }
        if (!unlimited && Clock::now() - begin >= timeout) { r.timed_out = true; break; }
    }
    if (r.cancelled || r.timed_out) (void)p.terminate();

    auto st = p.wait();
    r.status = st ? *st : ExitStatus{};
    r.standard_output = p.read_stdout();
    r.standard_error = p.read_stderr();
    r.stdout_truncated = p.stdout_truncated();
    r.stderr_truncated = p.stderr_truncated();
    r.output_incomplete = p.output_incomplete();
    r.pid = p.pid();
    r.duration = p.m_impl->duration();
    r.warning = p.last_error();
    r.resources = p.resource_usage();
    r.limits = p.limits_status();
    return r;
}

/** @brief Implements Process::start_detached(). Delegates to the platform back-end. */
Expected<ProcessIdentity> Process::start_detached(std::string executable, std::vector<std::string> arguments,
                                                  DetachOptions options) {
    return detail::platform_start_detached(executable, arguments, options);
}

} // namespace TK4CPP::Process
