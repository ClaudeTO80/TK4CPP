/**
 * @file ProcessImpl.hpp
 * @brief Internal implementation details shared by the platform back-ends. Not installed.
 *
 * @details
 * Holds the shared state (@c Process::Impl), the platform-neutral helpers in @c detail
 * (typed failure constructor, NUL check, counting latch, stdin queue, file sink) and the
 * platform hooks that @c ProcessPosix.cpp and @c ProcessWin32.cpp implement.
 *
 * @par Class relations
 * @dot
 * digraph Classes {
 *   rankdir=TB;
 *   node [shape=box, style=rounded, fontname="Helvetica"];
 *   Process [label="Process\n(public handle)"];
 *   Impl [label="Process::Impl\n(shared state)"];
 *   Native [label="Impl::Native\n(platform state)"];
 *   Queue [label="detail::StdinQueue"];
 *   Sink [label="detail::FileSink x2\n(stdout, stderr)"];
 *   Latch [label="detail::Latch\n(I/O completion)"];
 *   Monitor [label="monitor_ thread\n(monitor_main)"];
 *   IO [label="I/O workers\n(io_main or reader/writer)"];
 *   Process -> Impl [label="std::shared_ptr"];
 *   Impl -> Native [label="native_ (owned raw pointer)"];
 *   Impl -> Queue [label="stdin_queue (value)"];
 *   Impl -> Sink [label="out_file_, err_file_"];
 *   Impl -> Monitor [label="joined or detached"];
 *   Native -> Latch [label="io_done"];
 *   Native -> IO [label="thread objects"];
 *   Monitor -> IO [label="platform_drain() joins"];
 * }
 * @enddot
 */
#ifndef TK4CPP_PROCESS_IMPL_HPP
#define TK4CPP_PROCESS_IMPL_HPP

#include "TK4CPP/Process.hpp"
#include "TK4CPP/ProcessAttach.hpp"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace TK4CPP::Process {
/**
 * @brief Helpers used by the platform-neutral and the platform-specific code.
 * @details Nothing in this namespace is part of the public interface.
 */
namespace detail {

/**
 * @brief Builds a failed Expected with a fully populated Error.
 * @param code    Failure category.
 * @param native  OS error code (errno or GetLastError()), or 0 when not applicable.
 * @param message Human-readable UTF-8 text; moved into the result.
 * @return An @c std::unexpected<Error> that converts to any @ref Expected.
 * @note Does not read errno or GetLastError() itself: the caller passes the value.
 */
inline std::unexpected<Error> fail(ErrorCode code, int native, std::string message) {
    return std::unexpected<Error>(Error{code, native, std::move(message)});
}

/**
 * @brief True if @p s contains an embedded NUL byte, which would silently truncate a C string.
 * @param s Text to test; not modified.
 * @return true iff @p s contains at least one NUL byte.
 * @note Linear in the length of @p s; noexcept.
 */
inline bool has_nul(std::string_view s) noexcept { return s.find('\0') != std::string_view::npos; }

/**
 * @brief Counting latch with a timed wait (std::latch has no timed wait).
 *
 * @details The count starts at zero. add() raises it, count_down() lowers it and wakes all
 * waiters once it reaches zero or below. wait_for() blocks until the count is at most zero or
 * the timeout expires. It is used for "every I/O worker has finished" with a bounded wait.
 *
 * @invariant count_ is only read or written under m_.
 * @par Thread safety
 * All members may be called concurrently.
 */
class Latch {
public:
    /**
     * @brief Raises the count by @p n.
     * @param n Amount to add; default 1.
     */
    void add(int n = 1) { std::lock_guard<std::mutex> l(m_); count_ += n; }
    /**
     * @brief Lowers the count by one and wakes all waiters when it reaches zero or below.
     * @note Callers pair each add() unit with one count_down(). A count below zero is not an error
     *       and satisfies waiters exactly like zero.
     */
    void count_down() {
        std::lock_guard<std::mutex> l(m_);
        if (--count_ <= 0) cv_.notify_all();
    }
    /**
     * @brief Waits until the count is at most zero or the timeout expires.
     * @param t Maximum time to wait.
     * @return true if the counter reached zero before the timeout, false otherwise.
     */
    bool wait_for(std::chrono::milliseconds t) {
        std::unique_lock<std::mutex> l(m_);
        return cv_.wait_for(l, t, [&] { return count_ <= 0; });
    }
private:
    std::mutex m_;
    std::condition_variable cv_;
    int count_ = 0;
};

/**
 * @brief Thread-safe producer/consumer buffer behind Process::write_stdin().
 *
 * Producers never block. The consumer is the platform I/O machinery, which drains the queue as
 * fast as the child accepts data.
 *
 * @details Two counters are kept. pending_ holds bytes not yet taken by the consumer. unsent_
 * counts bytes accepted by push() and not yet acknowledged by note_sent(); the backpressure limit
 * is compared with unsent_. take() moves bytes out of pending_ but leaves unsent_ unchanged.
 *
 * @invariant unsent_ never underflows (note_sent() clamps at zero). After shut(), pending_ is empty
 *            and unsent_ is zero.
 * @par Thread safety
 * Every member locks m_. wait_take() is the only blocking call.
 */
class StdinQueue {
public:
    /**
     * @brief Appends @p data to the pending bytes unless the queue is closed or over the limit.
     * @param data  Bytes to queue; copied.
     * @param limit Maximum number of accepted-but-unsent bytes; ignored when @p force is set.
     * @param force Bypasses the limit. Used for Options::stdin_data, which is accepted in full at start().
     * @return Empty on success.
     * @retval ErrorCode::StdinClosed The queue was closed or shut.
     * @retval ErrorCode::QueueFull unsent_ + data.size() would exceed @p limit.
     * @post On success, unsent_ grows by data.size() and waiting consumers are notified.
     */
    Expected<void> push(std::string_view data, std::size_t limit, bool force = false) {
        std::lock_guard<std::mutex> l(m_);
        if (shut_ || closing_) return fail(ErrorCode::StdinClosed, 0, "stdin is closed");
        if (!force && unsent_ + data.size() > limit)
            return fail(ErrorCode::QueueFull, 0, "stdin queue limit exceeded");
        pending_.append(data);
        unsent_ += data.size();
        cv_.notify_all();
        return {};
    }
    /**
     * @brief Marks the end of the stream.
     * @details No further data is accepted. The consumer closes the pipe once the pending bytes are delivered.
     *          Wakes waiting consumers.
     */
    void close() { std::lock_guard<std::mutex> l(m_); closing_ = true; cv_.notify_all(); }
    /**
     * @brief Abandons the queue: discards pending bytes, zeroes the counter and rejects new writes.
     * @details Called when the child is gone or its pipe is broken. Afterwards take() returns false and
     *          wait_take() returns false without blocking.
     * @post is_shut() is true; finished() is true.
     */
    void shut() { std::lock_guard<std::mutex> l(m_); shut_ = true; closing_ = true; pending_.clear(); unsent_ = 0; cv_.notify_all(); }
    /**
     * @brief Non-blocking: swaps all pending bytes into @p dst.
     * @param dst Destination. Should be empty on entry: its previous contents are swapped back into the queue.
     * @return true if bytes were transferred, false if nothing was pending.
     */
    bool take(std::string& dst) {
        std::lock_guard<std::mutex> l(m_);
        if (pending_.empty()) return false;
        dst.swap(pending_);
        return true;
    }
    /**
     * @brief Records bytes actually delivered to the pipe (backpressure accounting).
     * @param n Number of bytes the pipe accepted.
     * @post unsent_ = max(0, unsent_ - n).
     */
    void note_sent(std::size_t n) { std::lock_guard<std::mutex> l(m_); unsent_ = n > unsent_ ? 0 : unsent_ - n; }
    /**
     * @brief True once close() was requested and nothing is pending in the queue.
     * @return closing_ && pending_.empty().
     * @note Bytes already taken by the consumer but not yet written are not counted; the consumer
     *       must check its own buffer as well.
     */
    bool finished() const { std::lock_guard<std::mutex> l(m_); return closing_ && pending_.empty(); }
    /**
     * @brief True once shut() was called.
     * @return shut_.
     */
    bool is_shut() const { std::lock_guard<std::mutex> l(m_); return shut_; }
    /**
     * @brief Blocking consumer API: waits for data or for the end of the stream.
     * @param dst Receives the pending bytes (swapped in, see take()).
     * @return true with bytes in @p dst; false when the stream ended with nothing pending.
     * @note Waits on the condition variable without a timeout. The consumer relies on close() or shut()
     *       to wake it up.
     */
    bool wait_take(std::string& dst) {
        std::unique_lock<std::mutex> l(m_);
        cv_.wait(l, [&] { return !pending_.empty() || closing_; });
        if (pending_.empty()) return false;
        dst.swap(pending_);
        return true;
    }
private:
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::string pending_;
    std::size_t unsent_ = 0;
    bool closing_ = false, shut_ = false;
};

/**
 * @brief Minimal native-file output sink (UTF-8 paths on every platform, no iostream).
 *
 * @details POSIX: a file descriptor opened with O_WRONLY | O_CREAT | O_CLOEXEC, truncated or appended.
 * Windows: a HANDLE opened with CreateFileW, sharing read, write and delete.
 * The sink is move-free and copy-free; the destructor closes the file.
 */
class FileSink {
public:
    /** @brief Creates a closed sink. */
    FileSink() = default;
    FileSink(const FileSink&) = delete;
    FileSink& operator=(const FileSink&) = delete;
    /** @brief Closes the file if it is open. */
    ~FileSink() { close(); }
    /**
     * @brief Opens the file, closing any previously opened file first.
     * @param utf8_path Destination path, UTF-8.
     * @param append    true: append to existing content. false: truncate.
     * @return Empty on success.
     * @retval ErrorCode::OutputFileFailed The OS refused the open; native_error holds errno or GetLastError().
     * @post is_open() is true on success and false on failure.
     * @par POSIX
     * O_TRUNC or O_APPEND, mode 0666 before umask. Retried on EINTR.
     * @par Windows
     * CREATE_ALWAYS, or OPEN_ALWAYS followed by a seek to the end when appending. The path is converted to UTF-16.
     */
    Expected<void> open(const std::string& utf8_path, bool append);
    /**
     * @brief True when a file is currently open.
     * @return Whether the sink holds an open file.
     */
    [[nodiscard]] bool is_open() const noexcept;
    /**
     * @brief Writes all of @p data, continuing after partial writes.
     * @param data Bytes to write.
     * @return true when everything was written, false on the first unrecoverable error.
     * @note On failure the caller decides whether to close the sink (Impl::consume() does).
     */
    bool write(std::string_view data) noexcept;
    /**
     * @brief Closes the file if open. Idempotent.
     * @post is_open() is false.
     */
    void close() noexcept;
private:
#ifdef _WIN32
    void* handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};

/**
 * @brief Identifies the Impl whose worker thread the calling thread is.
 * @details Set to the owning Impl pointer on every monitor and I/O thread, and nullptr on all other
 *          threads. Lets terminate() and shutdown() avoid waiting for or joining themselves.
 */
extern thread_local const void* tl_worker_owner;

/**
 * @brief Platform half of probe_identity(). Defined in the back-end translation unit.
 * @param id Identity to check.
 * @return The state. Unknown on platforms without identity support.
 */
AttachState platform_probe_identity(const ProcessIdentity& id);

/**
 * @brief Platform back-end of Process::start_detached().
 * @param executable Program as given by the caller.
 * @param arguments Arguments after the program name.
 * @param options Working directory, environment and output files.
 * @return The identity of the started process, or an Error. Implemented in ProcessPosix.cpp and ProcessWin32.cpp.
 */
Expected<ProcessIdentity> platform_start_detached(const std::string& executable,
                                                  const std::vector<std::string>& arguments,
                                                  const DetachOptions& options);

/**
 * @brief Test seam: called by the Linux start_detached() back-end after the child's identity is read and
 *        before the go byte is written. The child is blocked on the gate at that point.
 * @details Null in production. Tests set it to stop the caller at exactly that point, for example to make it
 *          die or to kill the child before the go byte.
 * @param child_pid Pid of the job child.
 */
extern void (*g_detach_before_go_hook)(long long child_pid);

} // namespace detail

/**
 * @brief Shared implementation object. Lives as long as the Process or any worker thread.
 *
 * @details Owns the child bookkeeping: lifecycle state (Created, Running, Finished, Failed), exit
 * status, captured output, the stdin queue, the platform Native block and the monitor thread.
 * Public calls on Process forward here. The platform hooks are implemented in the back-end files.
 *
 * @par Threads
 * - Monitor thread (one per started child): waits for exit, sweeps the tree, reaps, drains output,
 *   sets Finished and runs on_exit.
 * - I/O workers: POSIX, one poll(2) loop; Windows, one reader per pipe and one stdin writer.
 * - Caller threads: any thread using the public API.
 * Every worker sets detail::tl_worker_owner to this object.
 *
 * @invariant state_ only moves forward: Created to Running to Finished, or Created to Failed.
 * @invariant reaped_ is set under mu_ exactly once. No signal is sent to the child after that.
 * @note pid_ and tree_managed_ are written only by platform_start(). The accessors read them under mu_.
 */
class Process::Impl : public std::enable_shared_from_this<Impl> {
public:
    /**
     * @brief Forward declaration of the platform state, defined in the back-end translation unit.
     * @details Impl owns the object through the raw pointer native_.
     */
    struct Native;   ///< Platform specific state, defined in the back-end translation unit.

    /**
     * @brief Stores the request. No system call is made.
     * @param exe  Executable name or path, as given.
     * @param args argv[1..].
     * @param opts Launch policy, moved in.
     * @post state_ is Created.
     */
    Impl(std::string exe, std::vector<std::string> args, Options opts);
    /**
     * @brief Joins or detaches the monitor thread, releases OS handles and frees the Native block.
     * @details Runs when the last shared reference is dropped. That may be on the monitor thread itself,
     *          in which case the thread is detached.
     * @pre No I/O worker is running (the monitor has joined them).
     * @warning The destructor does not kill a running child. Process::~Process() calls shutdown() first.
     */
    ~Impl();
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    // ---- public API forwarding targets -------------------------------------------------
    /**
     * @brief Starts the child under the lifecycle lock. Implements Process::start().
     * @return Empty on success, otherwise the typed error (also stored in the last-error slot).
     * @see Process::start for the contract, and the algorithm in Process.cpp.
     */
    Expected<void> start();
    /** @brief Implements Process::is_running(). @return true while the state is Running. */
    bool is_running() const;
    /** @brief Implements Process::wait(). @return The final status once the state is Finished. */
    Expected<ExitStatus> wait();
    /** @brief Implements Process::wait_for(). @param timeout Maximum wait. @return true if Finished in time. */
    bool wait_for(std::chrono::milliseconds timeout);
    /** @brief Implements Process::terminate(): graceful request, then kill after the grace period. @return true if the child exited within the grace period. */
    bool terminate();
    /** @brief Implements Process::kill(): signals the child and its owned tree when not yet reaped. */
    void kill();
    /**
     * @brief Kills a running child and waits for the monitor thread (destructor path).
     * @details From a worker thread the monitor is detached instead of joined.
     */
    void shutdown();                        ///< Destructor path: kill, wait, join.
    /** @brief Implements Process::write_stdin(): queues bytes for the child's stdin. @param data Bytes to queue. @return Empty or a typed error. */
    Expected<void> write_stdin(std::string_view data);
    /** @brief Implements Process::close_stdin(): closes the queue (pending bytes still delivered) and wakes the I/O side. */
    void close_stdin();
    /** @brief Implements Process::pid(). @return The child pid, or -1 before a successful start(). */
    long long pid() const;
    /** @brief Implements Process::exit_status(). @return The final status once Finished, otherwise std::nullopt. */
    std::optional<ExitStatus> exit_status() const;
    /** @brief Implements Process::tree_managed(). @return Whether the process tree is owned. */
    bool tree_managed() const;
    /** @brief Implements Process::read_stdout(). @return Copy of the captured stdout. */
    std::string read_stdout() const;
    /** @brief Implements Process::read_stderr(). @return Copy of the captured stderr. */
    std::string read_stderr() const;
    /** @brief Implements Process::stdout_truncated(). @return Whether the stdout capture limit was hit. */
    bool stdout_truncated() const;
    /** @brief Implements Process::stderr_truncated(). @return Whether the stderr capture limit was hit. */
    bool stderr_truncated() const;
    /** @brief Implements Process::output_incomplete(). @return Whether the pipes were abandoned after the drain timeout. */
    bool output_incomplete() const;
    /** @brief Implements Process::last_error(). @return The first stored error or warning, if any. */
    std::optional<Error> last_error() const;
    /** @brief Implements Process::child_exited(). @return true once the child has been reaped. */
    bool child_exited() const;
    /** @brief Implements Process::identity(). @return The captured identity while unreaped, otherwise std::nullopt. */
    std::optional<ProcessIdentity> identity() const;
    /** @brief Implements Process::resource_usage(). @return The usage once reaped, otherwise std::nullopt. */
    std::optional<ResourceUsage> resource_usage() const;
    /** @brief Implements Process::limits_status(). @return A copy of the enforcement outcome. */
    LimitsStatus limits_status() const;
    /**
     * @brief Time from launch to reaping, or to now while the child is alive.
     * @return Zero before a successful start() and after a failed one.
     */
    std::chrono::milliseconds duration() const;

    // ---- used by the platform back-ends ------------------------------------------------
    /**
     * @brief Delivers one output chunk to the capture buffer, the file sink and the callback.
     * @param data   Bytes read from a pipe. Valid only during the call.
     * @param is_err true for the stderr pipe. Ignored (treated as stdout) when merge_stderr_to_stdout is set.
     * @details Called from I/O threads. See the definition in Process.cpp for the order of operations.
     */
    void consume(std::string_view data, bool is_err);
    /**
     * @brief Records an error unless one is already stored.
     * @param e Error to record. Only the first one is kept, as it is usually the root cause.
     */
    void note_error(Error e);
    /** @brief Read-only access to the launch policy. @return The Options given at construction. */
    [[nodiscard]] const Options& options() const noexcept { return options_; }
    /** @brief Executable as given to the constructor. @return The stored string. */
    [[nodiscard]] const std::string& executable() const noexcept { return executable_; }
    /** @brief argv[1..] as given to the constructor. @return The stored vector. */
    [[nodiscard]] const std::vector<std::string>& arguments() const noexcept { return arguments_; }
    /**
     * @brief True when stdin is connected to a pipe.
     * @return true if stdin_mode is Pipe or stdin_data is non-empty.
     * @note Decides whether start() creates a stdin pipe and whether write_stdin() is accepted.
     */
    [[nodiscard]] bool wants_stdin_pipe() const noexcept;

    /** @brief Bytes waiting for the child's stdin. Producers are the caller threads, the consumer is the I/O side. */
    detail::StdinQueue stdin_queue;
    long long pid_ = -1;                    ///< Written by platform_start() only.
    bool tree_managed_ = false;             ///< Written by platform_start() only.
    /** @brief Identity captured right after the spawn. Written by platform_start() under mu_. */
    std::optional<ProcessIdentity> identity_;
    /** @brief Usage collected by platform_reap_locked(). Written under mu_. */
    std::optional<ResourceUsage> resources_;
    /** @brief Enforcement outcome of Options::limits. Written under mu_ by the launch. */
    LimitsStatus limits_;
    /**
     * @brief POSIX: the signal that kill() or terminate() last delivered to a live child; zero if none.
     * @details Written under mu_ by platform_kill_locked() and platform_terminate_locked(). It decides
     *          ExitStatus::killed_by_request when the child is reaped.
     */
    int request_signal_ = 0;
    /**
     * @brief Windows: a forced kill reached a live child. Written under mu_ by platform_kill_locked().
     * @details Decides ExitStatus::killed_by_request together with the forced exit code.
     */
    bool forced_kill_ = false;

    // ---- platform hooks (ProcessPosix.cpp / ProcessWin32.cpp) -----------------------------
    /**
     * @brief Spawns the child and starts its I/O worker. Back-end specific.
     * @pre mu_ is held; state_ is Created; output files are open.
     * @post On success pid_, tree_managed_ and native_ are set. On failure everything created so far is released.
     * @see Process::start for the sequence per platform.
     */
    Expected<void> platform_start();        ///< Spawn the child and start I/O workers. mu_ is held.
    /**
     * @brief Blocks until the direct child has exited, without reaping it.
     * @details POSIX: waitid(P_PID, WEXITED | WNOWAIT), which keeps the zombie, so its pid and process group
     * stay reserved while signals may still be sent. Windows: WaitForSingleObject on the process handle.
     * @warning On POSIX, if SIGCHLD is set to ignored, the kernel reaps the child on exit. waitid() then
     *          fails with ECHILD and the zombie that reserved the pid is gone before the tree sweep in
     *          monitor_main() runs. A recycled process group could then receive the SIGKILL.
     * @todo Confirm the SIG_IGN behaviour on Linux and macOS, and skip the sweep when wait_errno is set.
     */
    void platform_wait_exit();              ///< Block until the child has exited (without reaping on POSIX).
    /**
     * @brief Sends the graceful stop request.
     * @return true if a request was sent. POSIX always returns true. Windows returns false when the tree has no top-level window.
     * @pre mu_ is held; the child is not yet reaped.
     */
    bool platform_terminate_locked();       ///< Graceful request. @return false if none is possible. mu_ held.
    /**
     * @brief Forcefully kills the child and, when owned, its tree.
     * @pre mu_ is held; the child is not yet reaped, so its pid or process group cannot be recycled.
     */
    void platform_kill_locked();            ///< Hard kill of child (+tree). mu_ held, child not yet reaped.
    /**
     * @brief Collects the exit status of the child.
     * @return The status. Kind::Unknown, plus a WaitFailed warning, when it cannot be obtained.
     * @pre mu_ is held; the child has exited.
     */
    ExitStatus platform_reap_locked();      ///< Collect the status. mu_ held.
    /**
     * @brief Waits up to @p timeout for the I/O workers to reach EOF, otherwise stops and joins them.
     * @param timeout Time allowed for EOF on all pipes.
     * @return true if the workers finished on their own within the timeout, so the output is complete.
     *         false if they had to be stopped, so the output is incomplete.
     * @note The caller must record output_incomplete_ from the result.
     */
    bool platform_drain(std::chrono::milliseconds timeout); ///< Wait for EOF on pipes; abandon after timeout.
    /**
     * @brief Wakes the I/O side after a change to stdin_queue.
     * @details POSIX writes one byte to the wake-up pipe. Windows does nothing, because the writer blocks on the queue.
     */
    void platform_wake_stdin();             ///< stdin_queue changed.
    /**
     * @brief Closes every OS handle or descriptor. Idempotent.
     * @details Returns without action while an I/O worker is still joinable. The monitor calls it again after joining.
     */
    void platform_release();                ///< Close every OS handle/descriptor (idempotent).
    /**
     * @brief Deletes the Native block and sets native_ to nullptr.
     * @pre No worker thread is running.
     */
    void platform_destroy_native();         ///< Free the Native block (no workers may be running).

private:
    /**
     * @brief Lifecycle states of an Impl.
     *
     * - Created: constructed, not started.
     * - Running: start() succeeded; the child has been launched and may have exited but output is still draining.
     * - Finished: the status is final and output is drained or abandoned.
     * - Failed: start() was rejected. Terminal.
     */
    enum class State { Created, Running, Finished, Failed };
    /**
     * @brief Body of the monitor thread. See Process.cpp for the algorithm.
     * @details Waits for the child, reaps it, drains the output, sets Finished and runs on_exit.
     */
    void monitor_main();
    /**
     * @brief Performs the launch steps. Called by start() with mu_ held.
     * @return Empty on success. See Process.cpp for the algorithm.
     */
    Expected<void> start_locked();

    /** @brief Executable name or path as given. Immutable after construction. */
    const std::string executable_;
    /** @brief argv[1..] as given. Immutable after construction. */
    const std::vector<std::string> arguments_;
    /** @brief Launch and I/O policy. Immutable after construction. */
    const Options options_;

    /** @brief Lifecycle lock. Protects state_, reaped_, monitor_done_, output_incomplete_, status_, the time points and pid_/tree_managed_ for readers. */
    mutable std::mutex mu_;
    /** @brief Signalled on every lifecycle change (reaped, finished, state change). Paired with mu_. */
    mutable std::condition_variable cv_;
    /** @brief Current lifecycle state; guarded by mu_. */
    State state_ = State::Created;
    /** @brief True once the child's status has been collected; no signal is sent afterwards. Guarded by mu_. */
    bool reaped_ = false;
    /** @brief True when the monitor thread has finished, including on_exit. Guarded by mu_. */
    bool monitor_done_ = false;
    /** @brief True if the output pipes were abandoned after the drain timeout. Guarded by mu_. */
    bool output_incomplete_ = false;
    /** @brief Exit status, written once by the monitor when reaping. Guarded by mu_. */
    ExitStatus status_;
    /** @brief Monotonic timestamps: start (after the spawn) and reaping. Guarded by mu_. */
    std::chrono::steady_clock::time_point started_at_{}, ended_at_{};
    /** @brief The monitor thread. Joined by shutdown() or the destructor, or detached when that is done from a worker. */
    std::thread monitor_;

    /** @brief Guards error_. Separate from mu_ so that diagnostics never wait for lifecycle changes. */
    mutable std::mutex diag_mu_;
    /** @brief First error or warning recorded by any thread. Guarded by diag_mu_. */
    std::optional<Error> error_;

    /** @brief Guards the capture buffers, truncation flags and the file sinks. */
    mutable std::mutex out_mu_;
    /** @brief In-memory capture of stdout and stderr, each bounded by max_capture_bytes. Guarded by out_mu_. */
    std::string out_buf_, err_buf_;
    /** @brief Set when the capture of the stream dropped bytes because of the cap. Guarded by out_mu_. */
    bool out_trunc_ = false, err_trunc_ = false;
    /** @brief Redirection sinks for stdout and stderr. Opened by start(), written by consume(). Guarded by out_mu_. */
    detail::FileSink out_file_, err_file_;
    bool err_file_shared_ = false;          ///< stderr_filepath == stdout_filepath: share one sink.
    /** @brief Serialises the user callbacks across stdout and stderr. */
    std::mutex cb_mu_;

public:
    Native* native_ = nullptr;              ///< Owned; created by platform_start(), freed by platform_destroy_native().
};

} // namespace TK4CPP::Process
#endif
