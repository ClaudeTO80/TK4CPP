/**
 * @file Process.hpp
 * @brief Cross-platform child process execution for the TK4CPP framework.
 *
 * Launches a child program, optionally connects its standard streams to the caller, waits
 * for it, and stops it. The module has no third-party dependencies and never goes through a
 * shell: the executable and its arguments are passed as an argv vector, so no quoting or
 * word splitting takes place on POSIX.
 *
 * Back-ends (selected at build time, see `src/ProcessPosix.cpp` and `src/ProcessWin32.cpp`):
 *  - POSIX (Linux, macOS, BSD): @c posix_spawnp, or @c fork / @c execve where @c posix_spawn
 *    cannot express the request. The child is placed in its own process group, which is the
 *    unit of tree ownership and signalling.
 *  - Windows: @c CreateProcessW with an explicit handle inheritance list, the child created
 *    suspended and assigned to a Job Object before it runs. The Job Object is the unit of
 *    tree ownership and termination.
 *
 * @par Error handling
 * Operations that can fail return @c std::expected<T, Error>. A child that runs and exits
 * non-zero is *not* an error: it is reported through @ref ExitStatus. Failures that happen
 * after a successful launch (I/O, reaping, file output) are not returned by any call; they
 * are recorded and can be inspected with Process::last_error().
 *
 * @par Threading
 * Every public member of @ref Process is thread-safe. Callbacks run on internal worker
 * threads; see @ref Options::on_stdout.
 *
 * @par References
 * - [posix_spawn(3)](https://man7.org/linux/man-pages/man3/posix_spawn.3.html)
 * - [CreateProcessW](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessw)
 * - [Job objects](https://learn.microsoft.com/en-us/windows/win32/procthread/job-objects)
 * - [fork(2)](https://man7.org/linux/man-pages/man2/fork.2.html)
 * - [exec(3), execvp](https://man7.org/linux/man-pages/man3/exec.3.html)
 * - [pipe(2)](https://man7.org/linux/man-pages/man2/pipe.2.html)
 * - [waitpid(2)](https://man7.org/linux/man-pages/man2/waitpid.2.html)
 * - [waitid(2)](https://man7.org/linux/man-pages/man2/waitid.2.html)
 * - [kill(2)](https://man7.org/linux/man-pages/man2/kill.2.html)
 * - [WaitForSingleObject](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitforsingleobject)
 * - [TerminateProcess](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-terminateprocess)
 * - [TerminateJobObject](https://learn.microsoft.com/en-us/windows/win32/api/jobapi2/nf-jobapi2-terminatejobobject)
 */
#ifndef TK4CPP_PROCESS_HPP
/** @def TK4CPP_PROCESS_HPP @brief Include guard of this header. */
#define TK4CPP_PROCESS_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

/**
 * @def TK4CPP_PROCESS_API
 * @brief Export or visibility attribute for public symbols of the module.
 * @details On Windows with TK4CPP_PROCESS_SHARED: dllexport while TK4CPP_PROCESS_BUILDING is defined, dllimport otherwise.
 *          On GCC and Clang: default visibility. Elsewhere it expands to nothing.
 */
#if defined(_WIN32) && defined(TK4CPP_PROCESS_SHARED)
#  ifdef TK4CPP_PROCESS_BUILDING
#    define TK4CPP_PROCESS_API __declspec(dllexport)
#  else
#    define TK4CPP_PROCESS_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define TK4CPP_PROCESS_API __attribute__((visibility("default")))
#else
#  define TK4CPP_PROCESS_API
#endif

#if defined(_MSC_VER)
#  pragma warning(push)
#  pragma warning(disable : 4251)
#endif

/**
 * @brief Public API of the process module: launch, I/O, lifecycle and run_sync().
 * @details Types: Process, Options, Result, ExitStatus, Error, ErrorCode, StdinMode, TreePolicy.
 */
namespace TK4CPP::Process {

/**
 * @brief Machine-readable failure category.
 *
 * Every value is returned inside an @ref Error. The mapping from OS error codes is
 * platform specific and documented in the back-end files.
 */
enum class ErrorCode {
    InvalidArgument,        ///< Empty executable, embedded NUL, malformed environment entry, invalid UTF-8, ...
    InvalidState,           ///< Operation not allowed in the current lifecycle state (e.g. start() twice).
    ExecutableNotFound,     ///< Executable could not be located.
    PermissionDenied,       ///< Executable exists but cannot be executed.
    WorkingDirectoryFailed, ///< Working directory does not exist or is not accessible.
    SpawnFailed,            ///< The operating system refused to create the process.
    PipeFailed,             ///< Creating or configuring an I/O pipe failed.
    OutputFileFailed,       ///< Opening or writing a redirection file failed.
    ProcessTreeFailed,      ///< Process-tree ownership was required (TreePolicy::Required) but unavailable.
    WaitFailed,             ///< The exit status could not be retrieved (e.g. child reaped by someone else).
    StdinClosed,            ///< Writing to a closed or broken stdin pipe.
    QueueFull,              ///< Pending stdin data would exceed Options::max_stdin_queue_bytes.
    Unsupported             ///< Request not expressible on this platform.
};

/**
 * @brief Structured error carrying the OS error code when available.
 *
 * Instances are produced by the launch path and by the public calls that return
 * @ref Expected. They are also stored by the background machinery and returned by
 * Process::last_error() and Result::warning.
 */
struct Error {
    /// Failure category; selects how the caller should react.
    ErrorCode code = ErrorCode::SpawnFailed;
    int native_error = 0;   ///< @c errno on POSIX, @c GetLastError() on Windows; 0 when not applicable.
    std::string message;    ///< Human readable, UTF-8.
};

/**
 * @brief Alias for @c std::expected specialised with @ref Error.
 * @tparam T Success value type; @c void for calls that only report success or failure.
 */
template <class T>
using Expected = std::expected<T, Error>;

/**
 * @brief How the child's standard input is connected.
 *
 * The mode is fixed at construction through Options::stdin_mode. Options::stdin_data being
 * non-empty overrides the mode to @ref Pipe.
 */
enum class StdinMode {
    Null,    ///< Connected to the null device (default). The child sees immediate EOF.
    Inherit, ///< Shares the parent's stdin.
    Pipe     ///< A pipe fed through Process::write_stdin() / Options::stdin_data.
};

/**
 * @brief Process-tree ownership policy.
 *
 * "Tree" means the direct child plus every descendant that stays in the same process group
 * (POSIX) or Job Object (Windows). It controls whether signals and termination reach the
 * descendants, and whether descendants are swept when the direct child exits.
 *
 * @par POSIX
 * The child is started as the leader of a new process group. @ref None skips the group.
 * With @ref BestEffort or @ref Required the group is always created, so
 * @ref ErrorCode::ProcessTreeFailed is never produced on POSIX.
 *
 * @par Tree boundary decision (P2.2)
 * The tree boundary is the process group. A descendant that calls setsid() leaves the group and is not
 * reached by kill() or by the group sweep. This is a documented limitation. When ResourceLimits are
 * enforced on Linux, the child's cgroup is the boundary for cleanup: its members are killed with
 * cgroup.kill when kill_tree_on_exit is set, so such descendants are also removed.
 *
 * @par Windows
 * A Job Object is created and the child is assigned to it before it is resumed. If the job
 * cannot be created or assigned, @ref BestEffort continues with direct-child control only,
 * while @ref Required fails the launch.
 */
enum class TreePolicy {
    None,       ///< Only the direct child is controlled.
    BestEffort, ///< Own the whole tree when possible; silently degrade to the direct child otherwise (default).
    Required    ///< Own the whole tree or fail Process::start() with ErrorCode::ProcessTreeFailed.
};

/**
 * @brief How a process ended.
 *
 * The three kinds are mutually exclusive:
 *  - @c Kind::Exited: the child returned from @c main / @c ExitProcess; @ref code holds the value.
 *  - @c Kind::Signaled: POSIX only; the child was terminated by @ref signal.
 *  - @c Kind::Unknown: the status could not be obtained; see Process::last_error().
 *
 * On Windows a child killed by Process::kill() or Process::terminate() reports
 * @c Kind::Exited with code 1 (the value passed to @c TerminateProcess / @c TerminateJobObject),
 * never @c Kind::Signaled.
 */
struct ExitStatus {
    /**
     * @brief Termination kind.
     *
     * - @c Exited: normal termination; read @ref ExitStatus::code.
     * - @c Signaled: terminated by a signal (POSIX); read @ref ExitStatus::signal.
     * - @c Unknown: status not available; both numeric fields hold their defaults.
     */
    enum class Kind { Exited, Signaled, Unknown };
    /// How the process ended. Defaults to @c Unknown.
    Kind kind = Kind::Unknown;
    int code = -1;   ///< Exit code when kind == Exited.
    int signal = 0;  ///< Terminating signal number (POSIX) when kind == Signaled.
    /**
     * @brief True when Process::kill() or Process::terminate() caused the termination.
     *
     * Set only when the request actually reached a live child and the status confirms it:
     *  - POSIX: kind == Signaled and @ref signal is the signal the request sent (SIGTERM or SIGKILL).
     *  - Windows: a forced kill (TerminateProcess / TerminateJobObject) reached a live child, and the
     *    code is the forced-kill value 1. A graceful stop (WM_CLOSE) does not set it: the child's own
     *    exit code is reported.
     *
     * A child that exits by itself, with any code, reports false, even if a request was issued after it had
     * already exited.
     * @note Windows residual ambiguity: a child that exits with code 1 by itself in the window between
     *       the liveness check and the forced kill is reported as killed. The window is a few microseconds.
     */
    bool killed_by_request = false;
    /**
     * @brief True when the kernel killed the child for exceeding the memory cap of its own cgroup.
     * @details Linux only. Set when the child died from SIGKILL and the @c memory.events file of its cgroup
     *          counts at least one @c oom_kill. A cgroup exists only when a memory cap is requested or
     *          Options::measure_tree_memory is set. Without one this stays false, which does not mean that
     *          no OOM kill happened.
     */
    bool oom_killed = false;

    /**
     * @brief True when the process exited normally with code 0.
     * @return @c true iff @c kind is @c Exited and @c code is 0.
     */
    [[nodiscard]] bool success() const noexcept { return kind == Kind::Exited && code == 0; }
    /**
     * @brief Legacy single-integer view of the status.
     *
     * @return The exit code, or the negated signal number, or -1 if unknown.
     * @warning The encoding is lossy: a signal number 1 (SIGHUP) yields -1, the same value as
     *          @c Kind::Unknown, and a Windows exit code of -1 is indistinguishable from unknown.
     *          Prefer @ref kind, @ref code and @ref signal in new code.
     *
     * \f[
     *   \mathrm{legacy}(s) =
     *   \begin{cases}
     *     c   & s.\mathrm{kind} = \mathrm{Exited} \\
     *     -\sigma & s.\mathrm{kind} = \mathrm{Signaled} \\
     *     -1  & \text{otherwise}
     *   \end{cases}
     * \f]
     */
    [[nodiscard]] int legacy_code() const noexcept {
        return kind == Kind::Exited ? code : (kind == Kind::Signaled ? -signal : -1);
    }
};

/**
 * @brief Identity of a process: the PID plus a start time that changes when the PID is reused.
 *
 * A PID alone is not an identity, because the kernel recycles PIDs. The pair is unique for the
 * lifetime of the boot. Captured by Process::identity() right after the spawn.
 *
 * @par Linux
 * @c start_time is field 22 of @c /proc/<pid>/stat, in clock ticks since boot.
 * @par Windows
 * @c start_time is the creation time from @c GetProcessTimes, in 100 ns units since 1601.
 * @par Other POSIX
 * Not available: Process::identity() returns @c std::nullopt.
 *
 * @note Member names follow the rest of the module (snake_case), not the TODO plan's camelCase.
 */
struct ProcessIdentity {
    long long pid = -1;            ///< OS process id.
    std::uint64_t start_time = 0;  ///< Platform start time (see above).
    /** @brief True when both the PID and the start time are equal. */
    friend bool operator==(const ProcessIdentity&, const ProcessIdentity&) = default;
};

/**
 * @brief Resource consumption of a child, available once it has been reaped.
 *
 * @par Two memory peaks (Windows)
 * - @c peak_working_set_bytes is the peak of the resident (working) set: @c PeakWorkingSetSize.
 * - @c peak_committed_bytes is the peak of committed memory: @c PeakPagefileUsage. It counts pages
 *   that were reserved and committed but never touched in RAM, so it is the closer of the two to
 *   what a memory estimate must cover.
 * POSIX has no committed-memory counter: @c peak_committed_bytes is @c std::nullopt there, and
 * @c peak_working_set_bytes is @c ru_maxrss normalised to bytes.
 *
 * @note On POSIX, @c ru_maxrss and the CPU times come from @c wait4(2) and describe the direct child;
 *       the CPU times include descendants that the child itself waited for, but no peak is taken over
 *       the whole tree.
 */
struct ResourceUsage {
    std::chrono::microseconds user_cpu{0};             ///< User-mode CPU time.
    std::chrono::microseconds system_cpu{0};           ///< Kernel-mode CPU time.
    std::uint64_t peak_working_set_bytes = 0;          ///< Peak resident set, bytes.
    std::optional<std::uint64_t> peak_committed_bytes; ///< Windows only: peak committed memory, bytes.
    /**
     * @brief Peak memory of the whole process tree, bytes; @c std::nullopt when not measured.
     * @details Only when Options::measure_tree_memory was set and the tree is owned: on Linux the child must be
     *          in its own cgroup v2, and the value is its @c memory.peak, which covers every descendant (it needs
     *          Linux 5.19 or later). On Windows the value is the @c PeakJobMemoryUsed of the Job Object: the largest
     *          committed memory of all processes in the job at one time. It is not the working set, and it is
     *          not a sum of per-process peaks. Elsewhere, or without an owned tree, it is @c std::nullopt, and the
     *          direct child's peak_working_set_bytes is the only figure.
     */
    std::optional<std::uint64_t> tree_peak_memory_bytes;
};

/**
 * @brief Caps on the resources of the whole process tree of a child.
 *
 * Each cap is optional. A cap that the platform or the permissions cannot apply is not an error:
 * the launch still succeeds and Process::limits_status() reports the cap as not enforced, with the reason.
 *
 * @par Back-ends
 * - Linux: cgroup v2 (@c memory.max and @c cpu.max) under a cgroup created for each child. Requires the
 *   unified hierarchy and write access to a delegated cgroup. A cgroup v1 host reports both as not enforced.
 * - Windows: Job Object limits (@c JOB_OBJECT_LIMIT_JOB_MEMORY and @c JOB_OBJECT_CPU_RATE_CONTROL).
 *   Requires a managed tree (TreePolicy::BestEffort or Required, with the Job Object actually assigned).
 * - Other POSIX: not enforced, with ErrorCode::Unsupported.
 *
 * @par CPU semantics (decision for P1.4)
 * Rate limit, identical on every platform: the tree may run on any core, but its total CPU time per
 * wall-clock second is capped at @ref cpu_cores core equivalents. CPU affinity is deliberately not offered,
 * so the same option name never means two different things.
 */
struct ResourceLimits {
    /// Cap on the memory of the tree, bytes. Exceeding it means an OOM kill on Linux and an allocation failure on Windows.
    std::optional<std::uint64_t> memory_max_bytes;
    /// Cap on CPU time of the tree per second, in core equivalents (for example 1.5).
    std::optional<double> cpu_cores;
};

/** @brief Enforcement outcome of one cap, reported after launch. */
struct LimitResult {
    bool requested = false;       ///< The caller set this cap in Options::limits.
    bool enforced = false;        ///< The platform applied the cap to the whole tree.
    std::optional<Error> reason;  ///< Why the cap is not enforced. Set when requested and not enforced.
};

/** @brief Enforcement outcome of ResourceLimits, one entry per cap. */
struct LimitsStatus {
    LimitResult memory;  ///< Outcome of ResourceLimits::memory_max_bytes.
    LimitResult cpu;     ///< Outcome of ResourceLimits::cpu_cores.
};

/**
 * @brief Outcome of Process::run_sync() for a child that was actually launched.
 *
 * A timeout or cancellation is reported through @ref timed_out / @ref cancelled, not through
 * @ref Expected. Output fields are final when run_sync() returns.
 */
struct Result {
    ExitStatus status;                       ///< How the child ended (also set after timeout/cancel kills).
    std::string standard_output;             ///< Captured stdout (bounded by Options::max_capture_bytes).
    std::string standard_error;              ///< Captured stderr (empty when merged into stdout).
    bool stdout_truncated = false;           ///< Capture limit reached; later bytes were dropped from RAM only.
    bool stderr_truncated = false;           ///< Same for stderr.
    bool timed_out = false;                  ///< The timeout elapsed and the child was terminated.
    bool cancelled = false;                  ///< Options::cancel was triggered and the child was terminated.
    bool output_incomplete = false;          ///< Output pipes were still held open by a detached descendant.
    long long pid = -1;                      ///< OS process id of the child.
    std::chrono::milliseconds duration{0};   ///< Wall-clock time between launch and exit.
    std::optional<Error> warning;            ///< Non-fatal problem (e.g. output file write failure).
    std::optional<ResourceUsage> resources;  ///< Peak memory and CPU time; std::nullopt when the platform cannot report them.
    LimitsStatus limits;                     ///< Enforcement outcome of Options::limits.

    /**
     * @brief True only for a clean exit code 0 that was neither timed out nor cancelled.
     * @return @c true iff @ref status is a successful exit and neither @ref timed_out nor @ref cancelled is set.
     */
    [[nodiscard]] bool success() const noexcept { return status.success() && !timed_out && !cancelled; }
};

/**
 * @brief Receives raw output chunks (not line-aligned).
 *
 * The view is valid only during the call; copy the bytes to keep them. Invoked on an internal
 * I/O thread, serialised across stdout and stderr (see Options::on_stdout).
 */
using OutputCallback = std::function<void(std::string_view)>;
/**
 * @brief Invoked once when the child has exited and its output is fully drained (or abandoned).
 *
 * Invoked on the internal monitor thread after the lifecycle has reached the finished state, so
 * Process::wait() and Process::exit_status() already return the final values inside the callback.
 */
using ExitCallback = std::function<void(const ExitStatus&)>;

/**
 * @brief Launch, I/O and lifecycle policy.
 *
 * Aggregate: designated initialisers work. All members have defaults, so
 * @c Options{} describes a child with null stdin, captured output, a process group on POSIX
 * and a Job Object on Windows.
 *
 * @par Member semantics not visible in the trailing comments
 * - stdout_filepath / stderr_filepath are opened (truncated, or appended when append_to_files is set)
 *   by start(). When both name the same path, one shared file receives both streams.
 * - Precedence of stdin: stdin_data non-empty means Pipe, whatever stdin_mode says.
 * - Environment: unset_environment is applied first, then environment entries override or add.
 *   An entry in environment therefore survives an unset of the same name.
 * - terminate_grace and output_drain_timeout values below zero are treated as zero.
 * - kill_tree_on_exit has no effect when the tree is not owned (TreePolicy::None, or a degraded tree).
 * - Options::cancel is read only by run_sync(); it is copied when run_sync() is called.
 *
 * @par Output routing
 * stdout and stderr are always drained concurrently, so a child that writes heavily to both
 * streams cannot deadlock on a full pipe. Each enabled sink receives every byte: the in-memory
 * capture (max_capture_bytes), the file(s), and the callback(s).
 *
 * @par Example
 * @code
 * Options o;
 * o.working_directory = "/srv/build";
 * o.environment = {"CI=1"};
 * o.on_stdout = [](std::string_view chunk) { ... };
 * @endcode
 */
struct Options {
    /** @name Output routing
     *  stdout/stderr are always drained concurrently. Every enabled sink receives every byte
     *  (callback, file and in-memory capture are independent, not mutually exclusive).
     *  @{ */
    std::string stdout_filepath;          ///< UTF-8 path; stdout is also written here when non-empty.
    std::string stderr_filepath;          ///< UTF-8 path; ignored when merge_stderr_to_stdout is set.
    bool append_to_files = false;         ///< Append instead of truncating the files at start().
    OutputCallback on_stdout;             ///< Runs on an internal thread; calls are serialised across streams.
    OutputCallback on_stderr;             ///< Runs on an internal thread. Exceptions are swallowed.
    bool merge_stderr_to_stdout = false;  ///< Route stderr into the stdout pipe (ordering preserved).
    std::size_t max_capture_bytes = 16u * 1024u * 1024u; ///< Per-stream RAM cap; 0 disables capture.
    /** @} */

    /** @name Input
     *  @{ */
    /// Requested stdin connection; see @ref StdinMode. Overridden to Pipe when stdin_data is non-empty.
    StdinMode stdin_mode = StdinMode::Null;
    std::string stdin_data;               ///< If non-empty, implies StdinMode::Pipe: written then closed at start().
    std::size_t max_stdin_queue_bytes = 64u * 1024u * 1024u; ///< Backpressure limit for write_stdin().
    /** @} */

    /** @name Environment and location
     *  @{ */
    std::string working_directory;        ///< UTF-8; empty inherits the parent's directory.
    bool inherit_environment = true;      ///< When false the child starts with only @ref environment.
    std::vector<std::string> environment; ///< "NAME=VALUE" entries overriding/adding to the base environment.
    std::vector<std::string> unset_environment; ///< Variable names removed from the base environment.
    /** @} */

    /** @name Lifecycle
     *  @{ */
    TreePolicy tree_policy = TreePolicy::BestEffort; ///< Process group (POSIX) / Job Object (Windows).
    std::chrono::milliseconds terminate_grace{1500}; ///< Graceful-stop window before Process::terminate() kills.
    std::chrono::milliseconds output_drain_timeout{2000}; ///< Max wait for pipes to reach EOF after the child exits.
    bool kill_tree_on_exit = true;        ///< Kill descendants still alive when the direct child exits (needs an owned tree).
    bool close_inherited_handles = true;  ///< Do not leak unrelated parent descriptors/handles to the child.
    bool create_no_window = true;         ///< Windows only: hide the console window of console programs.
    ExitCallback on_exit;                 ///< Optional completion notification (internal thread).
    std::stop_token cancel;               ///< run_sync(): requesting stop terminates the child.
    ResourceLimits limits;                ///< Caps on the whole tree; see ResourceLimits. Outcome: Process::limits_status().
    /**
     * @brief Measure the peak memory of the whole tree, without any cap.
     * @details Linux (cgroup v2): creates the child's cgroup even when no cap is requested. On hosts without
     *          cgroup v2 nothing is created. Windows: has an effect only together with an owned Job Object
     *          (TreePolicy::BestEffort or Required, and the job was created). Other POSIX systems: no effect.
     *          In every case the result is in ResourceUsage::tree_peak_memory_bytes, or @c std::nullopt.
     */
    bool measure_tree_memory = false;
    /** @} */
};

/**
 * @brief Options for Process::start_detached().
 * @details A detached child has no pipes. Its output goes to the files named here, or to /dev/null.
 */
struct DetachOptions {
    std::string working_directory;              ///< UTF-8; empty inherits the caller's directory.
    bool inherit_environment = true;            ///< When false the child starts with only @ref environment.
    std::vector<std::string> environment;       ///< "NAME=VALUE" entries overriding/adding to the base environment.
    std::vector<std::string> unset_environment; ///< Variable names removed from the base environment.
    std::string stdout_file;                    ///< File that receives stdout (appended). Empty: /dev/null.
    std::string stderr_file;                    ///< File that receives stderr (appended). Empty: /dev/null.
};

/**
 * @brief Owner of one child process.
 *
 * Lifecycle: construct -> start() -> (write_stdin / wait / terminate / kill) -> destroy.
 * A Process can be started only once. Destroying a running Process kills it (and its tree
 * when owned) and waits until its internal threads stop; after the destructor returns no
 * callback will be invoked. Do not destroy a Process from inside one of its own callbacks.
 *
 * The object is a thin handle around a shared @c Process::Impl. Copying is deleted; moving
 * transfers the handle and leaves the source empty (its calls then fail with
 * @ref ErrorCode::InvalidState or return neutral values).
 *
 * @par State machine
 * @dot
 * digraph Lifecycle {
 *   rankdir=LR;
 *   node [shape=box, style=rounded, fontname="Helvetica"];
 *   Created  [label="Created\n(constructed)"];
 *   Running  [label="Running\n(child may have exited;\nreaped_ and output pending)"];
 *   Finished [label="Finished\n(status final,\noutput drained)"];
 *   Failed   [label="Failed\n(start() rejected)"];
 *   Destroyed [label="Destroyed\n(shutdown: kill, join)"];
 *   Created -> Running  [label="start() ok"];
 *   Created -> Failed   [label="start() error"];
 *   Running -> Running  [label="terminate() / kill()\nsend signal"];
 *   Running -> Finished [label="monitor: reaped,\nstdin shut, drain done"];
 *   Running -> Destroyed [label="~Process()"];
 *   Finished -> Destroyed [label="~Process()"];
 *   Failed -> Destroyed [label="~Process()"];
 * }
 * @enddot
 *
 * @par Algorithm (completion ordering)
 * 1. The monitor waits for the direct child to exit (without reaping it on POSIX).
 * 2. Under the lifecycle lock it sweeps descendants if owned and kill_tree_on_exit is set,
 *    then reaps the status and sets the reaped flag.
 * 3. stdin is shut and the I/O workers are asked to finish; output is drained for at most
 *    Options::output_drain_timeout.
 * 4. The state becomes Finished, wait() and wait_for() return, then on_exit is invoked.
 *
 * @par Complexity
 * O(1) per call apart from wait operations, which block. Output routing is O(n) in the number
 * of bytes produced.
 *
 * @invariant A Process is started at most once. The exit status, once Finished, never changes.
 * @warning Calling wait() from an output callback deadlocks: the callback runs on the I/O
 *          thread that the monitor must join before it can report Finished.
 * @sa Process::run_sync for a single blocking call that handles timeout and cancellation.
 */
class TK4CPP_PROCESS_API Process {
public:
    /**
     * @brief Prepares (but does not launch) a process.
     *
     * Only copies the arguments into a shared implementation object. No system call is made,
     * no file is opened and no descriptor is created.
     * @param executable Program name (searched in PATH) or path. UTF-8.
     * @param arguments  argv[1..]; passed verbatim, never interpreted by a shell. UTF-8.
     * @param options    Launch/I-O policy.
     * @post The object is in the Created state; pid() returns -1.
     * @throws std::bad_alloc if the shared state cannot be allocated.
     */
    explicit Process(std::string executable, std::vector<std::string> arguments = {}, Options options = {});
    /**
     * @brief Kills a running child (with its owned tree) and waits for the internal threads.
     *
     * A running child is killed without the graceful stage, so destruction does not honour
     * terminate_grace. The internal monitor thread is joined before the destructor returns.
     * @post No callback is invoked after the destructor returns. Destroying the object from one of
     *       its own callbacks is not supported (see the class note).
     */
    ~Process();
    /// Copying is not supported: a Process owns one OS child.
    Process(const Process&) = delete;
    /// Copying is not supported: a Process owns one OS child.
    Process& operator=(const Process&) = delete;
    /**
     * @brief Transfers ownership of the process handle.
     * @param other Source object; left without a shared state afterwards.
     * @post @p other is in a moved-from state; this object holds the former state of @p other.
     */
    Process(Process&& other) noexcept;
    /**
     * @brief Move assignment; the previously held process (if any) is shut down first.
     *
     * Shutting down means killing a running child and waiting for its threads, as in the
     * destructor.
     * @param other Source object; left without a shared state afterwards.
     * @return @c *this.
     */
    Process& operator=(Process&& other) noexcept;

    /**
     * @brief Launches the child.
     *
     * Fails with a typed @ref Error and leaves no resource behind: every file, pipe and
     * process created so far is released before the error is returned, and the object
     * moves to Failed. A second call on any object returns ErrorCode::InvalidState.
     *
     * @return Empty on success. On failure, an @ref Error whose code is one of
     *         InvalidArgument, InvalidState, ExecutableNotFound, PermissionDenied,
     *         WorkingDirectoryFailed, SpawnFailed, PipeFailed, OutputFileFailed, ProcessTreeFailed.
     * @pre  The object is in the Created state.
     * @post On success: is_running() is true until the child has exited and drained, and pid() is the child id.
     *       On failure: the state is Failed and is_running() is false.
     *
     * Full sequence, per platform: see `Process::Impl::start` and `Process::Impl::platform_start`
     * in `src/ProcessImpl.hpp` and the back-end sources.
     *
     * @par Algorithm
     * 1. Validate the request: non-empty executable, no embedded NUL in any string, environment
     *    entries of the form NAME=VALUE with a non-empty name, unset names without '='.
     * 2. Open stdout_filepath (and stderr_filepath unless merged or equal to stdout) with truncation or append.
     * 3. Call platform_start(): working directory check, environment and argv construction,
     *    pipes, spawn, I/O workers (see the platform back-end).
     * 4. Record the start time and enter Running. Push stdin_data (if any) and close stdin; otherwise shut stdin.
     * 5. Create the monitor thread, which holds a shared reference to this state.
     *
     * @par POSIX
     * Errors from the child's own pre-exec steps are reported synchronously: the fork path reads
     * a two-word report from a close-on-exec pipe, the posix_spawn path returns the errno.
     *
     * @par Windows
     * Every conversion and validation runs before any handle is created, so an early failure has
     * nothing to undo except the output files.
     *
     * @par Complexity
     * O(A + E) for argument and environment copying (A arguments, E environment entries), plus the
     * system call cost of spawning.
     *
     * @par Thread safety
     * Serialised with the other lifecycle calls by the internal lock.
     */
    Expected<void> start();

    /**
     * @brief True from a successful start() until the child has exited and its output is drained.
     * @return @c true while the state is Running; @c false before start(), after a failed start(), and once Finished.
     */
    [[nodiscard]] bool is_running() const;

    /**
     * @brief Blocks until the child exited and output is drained. Safe from several threads.
     *
     * @return The final exit status. Also returns when the output was abandoned (see output_incomplete()).
     * @retval ErrorCode::InvalidState when called before start() or after a failed start().
     * @pre  The object was started successfully, or wait() returns InvalidState immediately.
     * @post The returned status equals exit_status().
     *
     * @warning Must not be called from an output callback (deadlock, see the class note). Calling from
     *          on_exit is safe because the state is already Finished at that point.
     * @par Complexity
     * Blocks for the lifetime of the child plus at most output_drain_timeout.
     */
    Expected<ExitStatus> wait();

    /**
     * @brief Waits at most @p timeout.
     *
     * A timeout of at least one year, including @c std::chrono::milliseconds::max(), waits without
     * a deadline. A negative timeout behaves as zero.
     * @param timeout Maximum time to wait.
     * @return true if the process finished within the time.
     * @return false if the timeout expired first, or if the object was never started or failed to start.
     */
    bool wait_for(std::chrono::milliseconds timeout);

    /**
     * @brief Asks the child (and its tree) to stop, escalating to kill() after Options::terminate_grace.
     *
     * POSIX: SIGTERM to the process group (or to the child when the group is not owned), then SIGKILL.
     * Windows: WM_CLOSE to the top-level windows owned by the tree; console programs without windows are
     * killed immediately (there is no portable console-independent graceful signal).
     *
     * Blocks until the child is gone and its output drained, unless called from one of this
     * object's own worker threads, in which case it returns without waiting for Finished.
     *
     * @return true when the child exited within the grace period, false if it had to be killed.
     *         If the state is not Running when called, returns true only when it is already Finished;
     *         a never-started or failed object returns false.
     *
     * @par Algorithm
     * 1. If the child is not yet reaped: send the graceful request (SIGTERM, or WM_CLOSE to windows).
     *    If none could be sent (Windows, no windows), skip the grace period.
     * 2. Wait on the lifecycle condition for up to terminate_grace for the reaped flag.
     * 3. If the child is still not reaped, kill() it (SIGKILL / TerminateJobObject).
     * 4. Wait for the Finished state (not from worker threads).
     *
     * @par Complexity
     * Time to return is at most terminate_grace plus the time for the kill to take effect and the
     * output to drain (bounded by output_drain_timeout).
     *
     * @par POSIX
     * A graceful request is always considered possible, so the grace period is always used.
     * @par Windows
     * The graceful stage is possible only if the tree owns at least one top-level window.
     */
    bool terminate();

    /**
     * @brief Forcefully kills the child and, when owned, its whole tree. Non-blocking.
     *
     * Has no effect when the child is not running or has already been reaped. Does not wait for
     * the child to disappear: use wait() or wait_for() afterwards.
     *
     * @par POSIX
     * SIGKILL to the process group when owned, otherwise to the child pid. Sent only while the
     * zombie is still unreaped, so the pid/pgid cannot be recycled.
     * @par Windows
     * TerminateJobObject when the tree is owned, otherwise TerminateProcess. Exit code 1.
     */
    void kill();

    /**
     * @brief Queues data for the child's stdin (StdinMode::Pipe). Never blocks.
     *
     * Data is written by the I/O machinery as fast as the child accepts it. Writes after
     * close_stdin() are rejected. Empty data returns success immediately, regardless of mode or state.
     *
     * @param data Bytes to queue; copied before the call returns.
     * @return Empty on success.
     * @retval ErrorCode::StdinClosed when stdin is not in Pipe mode, was closed, or the pipe is broken.
     * @retval ErrorCode::InvalidState when the process is not running.
     * @retval ErrorCode::QueueFull when the bytes not yet accepted by the pipe plus @p data exceed
     *         Options::max_stdin_queue_bytes.
     *
     * \f[ \text{accepted} \iff \mathit{unsent} + |data| \le \mathit{max\_stdin\_queue\_bytes} \f]
     */
    Expected<void> write_stdin(std::string_view data);

    /**
     * @brief Closes stdin after already queued data has been delivered (child sees EOF).
     *
     * Idempotent. Data queued before the call is still delivered. On a child that is not in
     * Pipe mode it has no visible effect.
     */
    void close_stdin();

    /**
     * @brief OS process id, or -1 before start().
     * @return The pid of the direct child, or -1 when the child was never launched. Remains
     *         available after exit, which means the id may refer to a recycled process. Use
     *         exit_status() to test whether the child has finished.
     */
    [[nodiscard]] long long pid() const;
    /**
     * @brief Exit status once finished.
     * @return The final status once the state is Finished; @c std::nullopt while running or never started.
     */
    [[nodiscard]] std::optional<ExitStatus> exit_status() const;
    /**
     * @brief True if the whole process tree is owned.
     *
     * False when degraded (TreePolicy::BestEffort could not assign a Job Object on Windows) or when
     * TreePolicy::None was requested.
     * @return Whether signals and termination reach descendants.
     */
    [[nodiscard]] bool tree_managed() const;

    /**
     * @brief True once the direct child has been reaped, that is, its status has been collected.
     *
     * Unlike is_running(), this does not wait for the output pipes. It turns true before is_running()
     * does when a detached descendant keeps stdout or stderr open.
     * @return true from the reap onward; false before start() and while the child is alive.
     */
    [[nodiscard]] bool child_exited() const;
    /**
     * @brief Identity of the child, valid until it has been reaped.
     *
     * Captured right after the spawn, before the monitor exists, so the child cannot be reaped
     * before the capture. Pass it to probe_identity() (ProcessAttach.hpp) to check later whether the
     * same process is still alive.
     * @return The identity; std::nullopt before start(), after reaping, or on a platform without identity support.
     */
    [[nodiscard]] std::optional<ProcessIdentity> identity() const;

    /**
     * @brief Starts a child that outlives the caller. The caller never waits for it and never signals it.
     * @param executable Program to run, searched on PATH as in Options.
     * @param arguments Arguments after the program name.
     * @param options Working directory, environment and output files.
     * @return The identity of the started process, or an Error. On error no process is left running.
     * @details POSIX: the caller forks an intermediate process, which starts a new session, forks the child and
     *          exits. The child is reparented to init, so the caller never owns a zombie or an exit status. The
     *          child waits for a go byte after the caller has read its identity, so the identity always names the
     *          program that runs. An exec failure is returned as an error.
     * @note Only Linux returns an identity; other POSIX systems return ErrorCode::Unsupported, because the
     *       identity is read from /proc. Windows is not implemented and returns ErrorCode::Unsupported.
     */
    static Expected<ProcessIdentity> start_detached(std::string executable, std::vector<std::string> arguments,
                                                    DetachOptions options = {});
    /**
     * @brief Resource usage of the child, available once it has been reaped.
     * @return The usage, or std::nullopt before reaping or when the platform cannot report it.
     */
    [[nodiscard]] std::optional<ResourceUsage> resource_usage() const;
    /**
     * @brief Enforcement outcome of Options::limits.
     *
     * The @c requested flags are known from the options at construction. The @c enforced flags and the
     * reasons are final after start() returns.
     * @return One entry per cap; a cap that could not be applied is reported with its reason, never silently.
     */
    [[nodiscard]] LimitsStatus limits_status() const;

    /**
     * @brief Bytes captured so far from stdout.
     * @return A copy of the in-memory capture, at most Options::max_capture_bytes bytes: \f$ |\mathit{stdout}| \le \mathit{max\_capture\_bytes} \f$.
     *         Empty when capture is disabled or the object is moved-from.
     */
    [[nodiscard]] std::string read_stdout() const;
    /**
     * @brief Bytes captured so far from stderr.
     * @return A copy of the in-memory capture; empty when stderr is merged into stdout.
     */
    [[nodiscard]] std::string read_stderr() const;
    /**
     * @brief True when the stdout capture limit was reached.
     * @return @c true if at least one byte of stdout was dropped from RAM.
     */
    [[nodiscard]] bool stdout_truncated() const;
    /**
     * @brief True when the stderr capture limit was reached.
     * @return @c true if at least one byte of stderr was dropped from RAM.
     */
    [[nodiscard]] bool stderr_truncated() const;
    /**
     * @brief True if pipes had to be abandoned because a detached descendant kept them open.
     *
     * Set when output was not at EOF after Options::output_drain_timeout. The bytes already read are kept.
     * @return Whether the output is known to be incomplete.
     */
    [[nodiscard]] bool output_incomplete() const;
    /**
     * @brief Most recent error or warning recorded by the background machinery, if any.
     *
     * The first recorded problem is kept (it is usually the root cause); later ones are discarded.
     * A failed start() also stores its error here.
     * @return The stored error, or @c std::nullopt.
     */
    [[nodiscard]] std::optional<Error> last_error() const;

    /**
     * @brief Convenience: start, wait with timeout, collect output.
     *
     * Returns an @ref Error only when the process could not be launched. A timeout or
     * cancellation terminates the child and is reported through Result::timed_out /
     * Result::cancelled.
     *
     * Implementation: the caller's thread polls the lifecycle in slices of 20 ms, which is the
     * granularity of the cancellation check (a std::stop_token cannot notify the condition variable).
     *
     * @param executable Program name or path, as for the constructor.
     * @param arguments  argv[1..].
     * @param timeout    Use @c std::chrono::milliseconds::max() for no limit.
     * @param options    Launch/I-O policy. The @ref Options::cancel token is honoured.
     * @return A Result for a launched child (also after timeout or cancellation), or an @ref Error if
     *         the start() failed.
     *
     * @par Algorithm
     * 1. Construct a local Process and start it; return the error if start() failed.
     * 2. Loop: wait_for(20 ms). Exit the loop when the child finished.
     * 3. If stop was requested on the cancel token, mark cancelled and leave the loop.
     * 4. If the elapsed time reached the timeout, mark timed_out and leave the loop. Infinite timeouts skip this step.
     * 5. If cancelled or timed out, terminate() the child (grace period, then kill).
     * 6. wait() for the final status, then copy the captured output, flags, pid, duration and last_error().
     *
     * @par Complexity
     * Polling overhead is one wake-up every 20 ms while the child runs. Copying the output is O(n)
     * in the captured bytes (at most 2 * max_capture_bytes).
     *
     * @note Option callbacks passed in @p options are still invoked during the run.
     */
    static Expected<Result> run_sync(std::string executable,
                                     std::vector<std::string> arguments = {},
                                     std::chrono::milliseconds timeout = std::chrono::milliseconds::max(),
                                     Options options = {});

    /**
     * @brief Implementation detail (opaque to users).
     *
     * Declared here so that the shared state can be named by the library. The definition lives in
     * `src/ProcessImpl.hpp` and is not part of the installed interface.
     */
    class Impl;
private:
    /// Shared state; owned jointly with the monitor thread so it outlives a detached owner.
    std::shared_ptr<Impl> m_impl;
};

} // namespace TK4CPP::Process

#if defined(_MSC_VER)
#  pragma warning(pop)
#endif
#endif // TK4CPP_PROCESS_HPP
