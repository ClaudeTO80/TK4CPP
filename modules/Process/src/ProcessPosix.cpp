/**
 * @file ProcessPosix.cpp
 * @brief POSIX back-end (Linux, macOS, *BSD): posix_spawn with a fork/exec fallback.
 *
 * @details Design:
 *  - one monitor thread blocks in waitid(WNOWAIT), so the zombie (and its pid and process group) stays
 *    reserved while signals may still be sent. The status is reaped under the lifecycle lock;
 *  - one I/O thread multiplexes stdout, stderr, stdin and a wake-up pipe with poll(2);
 *  - the child gets an empty signal mask, SIGPIPE reset to default and, optionally, no inherited
 *    descriptors above 2.
 *
 * @par Launch sequence, parent and child
 * @dot
 * digraph Spawn {
 *   rankdir=TB;
 *   node [shape=box, style=rounded, fontname="Helvetica"];
 *   P1 [label="Parent: validate, build env and argv,\nstat working directory"];
 *   P2 [label="Parent: pipe2(O_CLOEXEC) for stdout, stderr,\nstdin and wake-up; O_NONBLOCK on parent ends"];
 *   P3 [label="Parent: posix_spawnp (or fork)\nwith file actions, sigmask and pgroup"];
 *   C1 [label="Child: setpgid, dup2 onto 0/1/2,\nchdir, SIGPIPE to SIG_DFL"];
 *   C2 [label="Child: close descriptors >= 3,\nempty signal mask"];
 *   C3 [label="Child: execve (or posix_spawn exec)"];
 *   P4 [label="Parent: drop child pipe ends;\nstart I/O thread (poll loop)"];
 *   P5 [label="Parent: monitor waitid(WNOWAIT),\nzombie keeps pid reserved"];
 *   P6 [label="Child exits: sweep group if owned,\nwaitpid reaps, drain output"];
 *   P1 -> P2 [label="1"];
 *   P2 -> P3 [label="2"];
 *   P3 -> C1 [label="3 fork path only"];
 *   C1 -> C2 [label="4"];
 *   C2 -> C3 [label="5"];
 *   C3 -> P4 [label="6 error pipe closed\n by exec (fork path)"];
 *   P3 -> P4 [label="6 posix_spawn returns pid"];
 *   P4 -> P5 [label="7"];
 *   P5 -> P6 [label="8 child exits"];
 * }
 * @enddot
 *
 * @par Failure reporting
 * - posix_spawn path: the errno returned by posix_spawnp is mapped by classify_spawn_errno().
 * - fork path: the child writes {errno, stage} into a close-on-exec pipe. The parent reads it and
 *   maps the stage to an ErrorCode.
 *
 * @par Complexity
 * Constant number of system calls per launch, plus O(descriptors) for the fallback close loop.
 */
#ifndef _WIN32

#include "ProcessImpl.hpp"
#include "CgroupEvents.hpp"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#  include <sys/syscall.h>
#endif
#if defined(__APPLE__)
#  include <crt_externs.h>
#else
/** @brief The parent's environment, read by build_environment() when inherit_environment is set. */
extern char** environ;
#endif

// ---- feature detection (CMake injects TK4CPP_PROCESS_HAVE_*; heuristics otherwise) ----------
/**
 * @def TK4CPP_PROCESS_HAVE_ADDCHDIR
 * @brief 1 when posix_spawn_file_actions_addchdir_np() is available, 0 otherwise.
 * @details Injected by CMake when detected. Otherwise defaults to 1 on Apple and on glibc 2.29 or later.
 *          When 0 and a working directory is set, the fork path is used.
 */
#ifndef TK4CPP_PROCESS_HAVE_ADDCHDIR
#  if defined(__APPLE__) || (defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 29)))
#    define TK4CPP_PROCESS_HAVE_ADDCHDIR 1
#  else
#    define TK4CPP_PROCESS_HAVE_ADDCHDIR 0
#  endif
#endif
/**
 * @def TK4CPP_PROCESS_HAVE_ADDCLOSEFROM
 * @brief 1 when posix_spawn_file_actions_addclosefrom_np() is available, 0 otherwise.
 * @details Injected by CMake when detected. Otherwise defaults to 1 on glibc 2.34 or later.
 *          When 0, the posix_spawn path cannot close inherited descriptors above 2 in the child.
 */
#ifndef TK4CPP_PROCESS_HAVE_ADDCLOSEFROM
#  if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
#    define TK4CPP_PROCESS_HAVE_ADDCLOSEFROM 1
#  else
#    define TK4CPP_PROCESS_HAVE_ADDCLOSEFROM 0
#  endif
#endif
/**
 * @def TK4CPP_HAVE_WAITID
 * @brief 1 when waitid(2) with WNOWAIT is available. When 0, the monitor uses waitpid(2) and cannot keep the zombie.
 */
#if defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
#  define TK4CPP_HAVE_WAITID 1
#else
#  define TK4CPP_HAVE_WAITID 0
#endif
/**
 * @def TK4CPP_HAVE_PIPE2
 * @brief 1 when pipe2(2) with O_CLOEXEC is available; otherwise pipe(2) plus fcntl(FD_CLOEXEC).
 */
#if defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__DragonFly__)
#  define TK4CPP_HAVE_PIPE2 1
#else
#  define TK4CPP_HAVE_PIPE2 0
#endif

/** @brief POSIX back-end: spawn, the platform hooks of Impl and the I/O thread. */
namespace TK4CPP::Process {
/** @brief Helpers private to the POSIX back-end. */
namespace {

/** @brief Shorthand for detail::fail in this file. */
using detail::fail;

// ---- small helpers ---------------------------------------------------------------------------

/**
 * @brief Adapter for the XSI strerror_r(), which returns an int.
 * @param rc  Return value of strerror_r(); zero means success.
 * @param buf Buffer that strerror_r() filled.
 * @return buf on success, otherwise the fixed text "unknown error".
 */
[[maybe_unused]] const char* strerror_result(int rc, const char* buf) { return rc == 0 ? buf : "unknown error"; } // XSI
/**
 * @brief Adapter for the GNU strerror_r(), which returns the message pointer.
 * @param r Message pointer returned by strerror_r().
 * @return r.
 */
[[maybe_unused]] const char* strerror_result(const char* r, const char*) { return r; }           // GNU

/**
 * @brief Thread-safe strerror.
 * @param e errno value.
 * @return Message text. The GNU or XSI variant is chosen by the overloads above.
 */
std::string errno_text(int e) {
    char buf[256];
    buf[0] = '\0';
    return strerror_result(strerror_r(e, buf, sizeof buf), buf);
}

/**
 * @brief Move-only RAII file descriptor.
 * @details A value of -1 means empty. Closing preserves errno, so an error path can report the first failure.
 * @invariant Exactly one Fd owns each open descriptor.
 */
class Fd {
public:
    /** @brief Creates an empty descriptor (value -1). */
    Fd() = default;
    /**
     * @brief Takes ownership of @p fd.
     * @param fd Descriptor to own, or -1.
     */
    explicit Fd(int fd) noexcept : fd_(fd) {}
    /** @brief Moves ownership. The source becomes empty. @param o Source. */
    Fd(Fd&& o) noexcept : fd_(o.release()) {}
    /**
     * @brief Move assignment. Closes the current descriptor first.
     * @param o Source. Becomes empty.
     * @return *this.
     */
    Fd& operator=(Fd&& o) noexcept { if (this != &o) reset(o.release()); return *this; }
    /** @brief Copying is not allowed: a descriptor has one owner. */
    Fd(const Fd&) = delete;
    /** @brief Copy assignment is not allowed: a descriptor has one owner. */
    Fd& operator=(const Fd&) = delete;
    /** @brief Closes the descriptor if owned. */
    ~Fd() { reset(); }
    /**
     * @brief Returns the raw descriptor without transferring ownership.
     * @return The descriptor, or -1.
     */
    [[nodiscard]] int get() const noexcept { return fd_; }
    /** @brief True when a descriptor is owned. */
    explicit operator bool() const noexcept { return fd_ >= 0; }
    /**
     * @brief Gives up ownership without closing.
     * @return The former descriptor, or -1.
     */
    int release() noexcept { const int f = fd_; fd_ = -1; return f; }
    /**
     * @brief Closes the current descriptor (errno preserved) and takes @p fd.
     * @param fd New descriptor, or -1 for empty.
     */
    void reset(int fd = -1) noexcept {
        if (fd_ >= 0) { int saved = errno; ::close(fd_); errno = saved; }
        fd_ = fd;
    }
private:
    int fd_ = -1;
};

/**
 * @brief Requests a 1 MiB pipe buffer on Linux, best effort.
 * @param fd Pipe descriptor (a read or a write end).
 * @details Uses F_SETPIPE_SZ with \f$ 2^{20} \f$ bytes. A larger buffer means fewer wake-ups for a chatty child.
 * @note Failure is ignored: the default buffer is only slower.
 */
void grow_pipe(int fd) {
#if defined(__linux__) && defined(F_SETPIPE_SZ)
    fcntl(fd, F_SETPIPE_SZ, 1 << 20);
#else
    (void)fd;
#endif
}

/**
 * @brief Sets O_NONBLOCK on @p fd.
 * @param fd Descriptor.
 * @return true on success. Applied to every parent-side end, so poll-driven reads and writes never block.
 */
bool set_nonblocking(int fd) {
    const int fl = fcntl(fd, F_GETFL, 0);
    return fl >= 0 && fcntl(fd, F_SETFL, fl | O_NONBLOCK) == 0;
}

/**
 * @brief Creates a close-on-exec pipe whose ends are both above descriptor 2.
 * @param r Receives the read end.
 * @param w Receives the write end.
 * @return true on success. On failure errno is set and nothing is left open.
 * @details The keep-above-2 rule means that a host with closed stdio cannot have its standard descriptors
 *          replaced by pipe ends.
 * @par Algorithm
 * 1. pipe2(O_CLOEXEC) on Linux and BSD, otherwise pipe() followed by fcntl(FD_CLOEXEC) on both ends.
 * 2. Any end numbered below 3 is moved to a number of at least 3 with F_DUPFD_CLOEXEC.
 * 3. The ends are handed to r and w. On error the temporary Fd objects close everything.
 */
bool make_pipe(Fd& r, Fd& w) {
    int p[2];
#if TK4CPP_HAVE_PIPE2
    if (pipe2(p, O_CLOEXEC) != 0) return false;
#else
    if (pipe(p) != 0) return false;
    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    fcntl(p[1], F_SETFD, FD_CLOEXEC);
#endif
    Fd a(p[0]), b(p[1]);
    for (Fd* f : {&a, &b}) {
        if (f->get() < 3) {
            const int n = fcntl(f->get(), F_DUPFD_CLOEXEC, 3);
            if (n < 0) return false;
            f->reset(n);
        }
    }
    r = std::move(a);
    w = std::move(b);
    return true;
}

/**
 * @brief Maps an errno from the spawn to an ErrorCode.
 * @param e errno value.
 * @return ExecutableNotFound for ENOENT and ENOTDIR; PermissionDenied for EACCES and EPERM;
 *         InvalidArgument for E2BIG; SpawnFailed otherwise.
 */
ErrorCode classify_spawn_errno(int e) {
    switch (e) {
        case ENOENT: case ENOTDIR: return ErrorCode::ExecutableNotFound;
        case EACCES: case EPERM:   return ErrorCode::PermissionDenied;
        case E2BIG:                return ErrorCode::InvalidArgument;
        default:                   return ErrorCode::SpawnFailed;
    }
}

/**
 * @brief Builds the "NAME=VALUE" environment block of the child.
 * @param o Options with inherit_environment, unset_environment and environment.
 * @return The entries, inherited ones first. An override replaces the first entry with the same name, or is appended.
 * @par Algorithm
 * 1. If inherit_environment is set, copy the parent's environ.
 * 2. Remove every entry whose name equals one of unset_environment (exact, case-sensitive match).
 * 3. For each environment entry, replace the first entry with the same name or append it.
 * @par Complexity
 * O(E * (U + N)) with E base entries, U unset names and N overrides, because each name is searched linearly.
 */
std::vector<std::string> build_environment(const Options& o) {
    std::vector<std::string> env;
    if (o.inherit_environment) {
#if defined(__APPLE__)
        char** base = *_NSGetEnviron();
#else
        char** base = environ;
#endif
        for (char** p = base; p && *p; ++p) env.emplace_back(*p);
    }
    auto name_matches = [](const std::string& entry, std::string_view name) {
        return entry.size() > name.size() && entry[name.size()] == '=' &&
               entry.compare(0, name.size(), name) == 0;
    };
    for (const auto& u : o.unset_environment)
        std::erase_if(env, [&](const std::string& e) { return name_matches(e, u); });
    for (const auto& kv : o.environment) {
        const std::string_view name(kv.data(), kv.find('='));
        auto it = std::find_if(env.begin(), env.end(), [&](const std::string& e) { return name_matches(e, name); });
        if (it == env.end()) env.push_back(kv); else *it = kv;
    }
    return env;
}

/**
 * @brief Converts the usage reported by wait4() into the public ResourceUsage.
 * @param ru Usage of the direct child.
 * @return CPU times in microseconds. The peak working set is in bytes: ru_maxrss is in bytes on macOS and in KiB elsewhere.
 */
ResourceUsage to_usage(const rusage& ru) {
    ResourceUsage u;
    u.user_cpu = std::chrono::microseconds(static_cast<long long>(ru.ru_utime.tv_sec) * 1000000LL + ru.ru_utime.tv_usec);
    u.system_cpu = std::chrono::microseconds(static_cast<long long>(ru.ru_stime.tv_sec) * 1000000LL + ru.ru_stime.tv_usec);
#if defined(__APPLE__)
    u.peak_working_set_bytes = static_cast<std::uint64_t>(ru.ru_maxrss);
#else
    u.peak_working_set_bytes = static_cast<std::uint64_t>(ru.ru_maxrss) * 1024u;
#endif
    return u;
}

#if defined(__linux__)
/**
 * @brief Reads the state and start time of a process from /proc/<pid>/stat.
 * @param pid   Process id.
 * @param state Receives the one-letter state (R, S, D, Z, ...).
 * @param start Receives field 22, the start time in clock ticks since boot.
 * @return 0 on success, otherwise the errno of the failed open or read (ENOENT when the process does not exist).
 * @details The command name in field 2 sits in parentheses and may contain spaces or ')'. Fields are therefore
 *          counted from the last ')': the first token after it is field 3, and field 22 is the 20th token.
 */
int read_stat(long long pid, char& state, std::uint64_t& start) {
    const std::string path = "/proc/" + std::to_string(pid) + "/stat";
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return errno;
    char buf[1024];
    ssize_t n;
    do { n = ::read(fd, buf, sizeof buf - 1); } while (n < 0 && errno == EINTR);
    const int err = n < 0 ? errno : 0;
    ::close(fd);
    if (err) return err;
    if (n <= 0) return EIO;
    buf[n] = '\0';
    const char* rp = std::strrchr(buf, ')');
    if (!rp) return EIO;
    std::istringstream in(std::string(rp + 1));
    std::string st;
    in >> st;                       // field 3
    std::string skip;
    for (int i = 0; i < 18; ++i) in >> skip;   // fields 4 .. 21
    unsigned long long t = 0;
    in >> t;                        // field 22
    if (!in || st.empty()) return EIO;
    state = st[0];
    start = static_cast<std::uint64_t>(t);
    return 0;
}
#endif

#if defined(__linux__)
/**
 * @brief Moves the calling process into a cgroup by writing its pid to cgroup.procs.
 * @param procs Path of the cgroup.procs file. Only async-signal-safe calls are used: this runs in the forked child.
 * @details Best effort. A failure is ignored here, and the parent checks the membership after the spawn.
 */
void join_cgroup(const char* procs) noexcept {
    const int fd = ::open(procs, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return;
    char digits[24];
    int k = 0;
    long long v = static_cast<long long>(::getpid());
    do { digits[k++] = static_cast<char>('0' + v % 10); v /= 10; } while (v > 0 && k < 20);
    char out[24];
    int m = 0;
    while (k > 0) out[m++] = digits[--k];
    out[m++] = '\n';
    ssize_t ignored = ::write(fd, out, static_cast<std::size_t>(m));
    (void)ignored;
    ::close(fd);
}
#endif

/**
 * @brief Caps on the tree of one child, applied through cgroup v2 (Linux) or reported as not enforced elsewhere.
 * @details Only the Linux back-end writes control files. Everything here runs in the parent, before the spawn,
 *          except join_cgroup(), which runs in the child.
 */
namespace cgroup {

#if defined(__linux__)
/** @brief Mount point of the cgroup v2 unified hierarchy. */
const char* const kMount = "/sys/fs/cgroup";

/**
 * @brief Writes text to a control file of the cgroup filesystem.
 * @param path Control file path.
 * @param text Text to write, normally one value and a newline.
 * @return 0 on success, otherwise the errno of the failed open or write.
 */
int write_text(const std::string& path, const std::string& text) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CLOEXEC);
    if (fd < 0) return errno;
    ssize_t n;
    do { n = ::write(fd, text.data(), text.size()); } while (n < 0 && errno == EINTR);
    const int err = n == static_cast<ssize_t>(text.size()) ? 0 : (n < 0 ? errno : EIO);
    ::close(fd);
    return err;
}

/**
 * @brief Reads a whole small control file of the cgroup filesystem.
 * @param path File path.
 * @return The content, or an empty string when the file cannot be read.
 */
std::string read_file(const std::string& path) {
    std::ifstream in(path);
    std::ostringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

/**
 * @brief Reads the first unsigned integer of a cgroup control file, such as memory.peak.
 * @param path Control file path.
 * @return The value, or std::nullopt when the file is missing or does not start with a number.
 */
std::optional<std::uint64_t> read_u64(const std::string& path) {
    std::ifstream in(path);
    std::uint64_t value = 0;
    if (!(in >> value)) return std::nullopt;
    return value;
}

/**
 * @brief Directory of the cgroup that this process belongs to, on the unified hierarchy.
 * @return The absolute directory, or "" when the unified hierarchy is not mounted (cgroup v1 or a hybrid host).
 */
std::string own_dir() {
    if (::access((std::string(kMount) + "/cgroup.controllers").c_str(), F_OK) != 0) return {};
    std::ifstream in("/proc/self/cgroup");
    std::string line;
    while (std::getline(in, line))
        if (line.rfind("0::", 0) == 0) return std::string(kMount) + line.substr(3);
    return {};
}

/**
 * @brief True when the cgroup.procs file lists @p pid.
 * @param procs Path of cgroup.procs.
 * @param pid   Process id to look for.
 */
bool contains(const std::string& procs, long long pid) {
    std::ifstream in(procs);
    long long v = 0;
    while (in >> v)
        if (v == pid) return true;
    return false;
}

/**
 * @brief Removes a cgroup created for a child, after killing its members when requested.
 * @param dir  Cgroup directory.
 * @param kill When true, cgroup.kill is written first, which kills every member of the tree (Linux 5.14 and later).
 * @details rmdir fails with EBUSY while members remain, so it is retried for up to 500 ms: a killed process
 *          needs a moment to exit. Any other failure is ignored.
 */
void remove(const std::string& dir, bool kill) {
    if (kill) (void)write_text(dir + "/cgroup.kill", "1\n");
    for (int i = 0; i < 50; ++i) {
        if (::rmdir(dir.c_str()) == 0) return;
        if (errno != EBUSY) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

/**
 * @brief Creates the cgroup of a child and writes the caps that the host accepts.
 * @param lim Caps requested by the caller.
 * @param st  Receives the outcome per cap. A cap that was written keeps requested and no reason, and is
 *            confirmed after the spawn. A cap that could not be written gets a reason.
 * @return The cgroup directory, or "" when nothing was created.
 * @par Algorithm
 * 1. Nothing to do unless a cap is requested or @p measure is set. A measure-only cgroup has no caps to write.
 * 2. own_dir(): empty means no unified hierarchy, so each requested cap gets a reason.
 * 3. Enable the memory and cpu controllers for the children of our cgroup. Best effort: the write fails when the
 *    controllers are not available, or when our own cgroup has member processes (no-internal-processes rule).
 * 4. mkdir a directory unique to this process and launch. A failure gives every requested cap a reason.
 * 5. Write memory.max and cpu.max. A failed write gives a reason to that cap only.
 * 6. When no cap was written, remove the directory and return "".
 * @par CPU quota
 * cpu.max is "quota period" with period 100000 us, so quota = cpu_cores * 100000, at least 1000 us.
 */
std::string prepare(const ResourceLimits& lim, LimitsStatus& st, bool measure) {
    static std::atomic<unsigned> counter{0};
    const bool want_mem = lim.memory_max_bytes.has_value();
    const bool want_cpu = lim.cpu_cores.has_value();
    if (!want_mem && !want_cpu && !measure) return {};
    auto deny = [](LimitResult& lr, int err, std::string msg) {
        lr.enforced = false;
        lr.reason = Error{ErrorCode::Unsupported, err, std::move(msg)};
    };
    const std::string parent = own_dir();
    if (parent.empty()) {
        const std::string msg = "cgroup v2 (unified hierarchy) is not available on this host";
        if (want_mem) deny(st.memory, 0, msg);
        if (want_cpu) deny(st.cpu, 0, msg);
        return {};
    }
    (void)write_text(parent + "/cgroup.subtree_control", "+memory +cpu\n");
    const std::string dir = parent + "/tk4cpp-" + std::to_string(::getpid()) + "-" +
                            std::to_string(counter.fetch_add(1));
    if (::mkdir(dir.c_str(), 0755) != 0) {
        const int e = errno;
        const std::string msg = "cannot create cgroup " + dir + ": " + errno_text(e);
        if (want_mem) deny(st.memory, e, msg);
        if (want_cpu) deny(st.cpu, e, msg);
        return {};
    }
    bool written = false;
    if (want_mem) {
        const int e = write_text(dir + "/memory.max", std::to_string(*lim.memory_max_bytes) + "\n");
        if (e) deny(st.memory, e, "memory.max not writable (memory controller unavailable?): " + errno_text(e));
        else written = true;
    }
    if (want_cpu) {
        const long long quota = std::max<long long>(1000, std::llround(*lim.cpu_cores * 100000.0));
        const int e = write_text(dir + "/cpu.max", std::to_string(quota) + " 100000\n");
        if (e) deny(st.cpu, e, "cpu.max not writable (cpu controller unavailable?): " + errno_text(e));
        else written = true;
    }
    // A measure-only cgroup is kept even without a cap: it is what provides memory.peak for the tree.
    if (!written && !measure) {
        ::rmdir(dir.c_str());
        return {};
    }
    return dir;
}
#else
/**
 * @brief Non-Linux stub: resource caps are not enforced on this platform.
 * @param lim Caps requested by the caller.
 * @param st  Receives the reason for each requested cap, with ErrorCode::Unsupported.
 * @return Always "".
 */
std::string prepare(const ResourceLimits& lim, LimitsStatus& st, bool measure) {
    (void)measure;   // tree memory is measured through cgroup v2 on Linux only
    const std::string msg = "resource limits are not supported on this platform";
    if (lim.memory_max_bytes) { st.memory.enforced = false; st.memory.reason = Error{ErrorCode::Unsupported, 0, msg}; }
    if (lim.cpu_cores) { st.cpu.enforced = false; st.cpu.reason = Error{ErrorCode::Unsupported, 0, msg}; }
    return {};
}

/** @brief Non-Linux stub: there is never a cgroup to remove. @param dir Unused. @param kill Unused. */
void remove(const std::string& dir, bool kill) { (void)dir; (void)kill; }
#endif

} // namespace cgroup

/**
 * @brief Everything needed to create the child. All pointers must stay valid for the duration of the spawn call.
 */
struct SpawnRequest {
    /** @brief Executable as given. posix_spawnp() or resolve_executable() searches PATH with it. */
    const std::string* exe;
    /** @brief Null-terminated argv array. argv[0] is the executable string as given. */
    char* const* argv;
    /** @brief Null-terminated envp array built by build_environment(). */
    char* const* envp;
    const std::string* cwd;       ///< empty => inherit
    /** @brief Stdin connection. Pipe when a pipe was requested by stdin_data or stdin_mode. */
    StdinMode in_mode;
    int in_r;                     ///< read end of the stdin pipe when in_mode == Pipe
    /** @brief Write ends of the stdout and stderr pipes. err_w equals out_w when stderr is merged. */
    int out_w, err_w;
    bool group;                   ///< new process group
    /** @brief Close every descriptor above 2 in the child (close_inherited_handles). */
    bool close_others;
    /**
     * @brief cgroup.procs file the child moves itself into before exec, or nullptr.
     * @details Only the fork path honours it, because posix_spawn cannot run code between fork and exec.
     */
    const char* cgroup_procs = nullptr;
    /**
     * @brief Descriptor the child reads one byte from before exec, or -1.
     * @details Used by start_detached(): the child waits here until the caller has captured its identity.
     *          A closed gate (the caller gave up) makes the child exit without running the program.
     */
    int gate_fd = -1;
    /** @brief Start a new session in the child (setsid). Used by start_detached(). */
    bool new_session = false;
};

// ---- spawn back-end 1: posix_spawn --------------------------------------------------------------

/**
 * @brief Spawns the child with posix_spawnp(), describing its setup as file actions and attributes.
 * @param r Spawn request.
 * @return The pid, or a typed Error whose native_error is the errno.
 * @par Algorithm
 * 1. Create file actions and spawn attributes, with RAII destroy.
 * 2. posix_spawn_file_actions_addchdir_np() when available and a working directory is set.
 * 3. Stdin: open /dev/null (Null); dup2 the pipe read end (Pipe); nothing (Inherit).
 * 4. dup2 the stdout and stderr write ends onto 1 and 2.
 * 5. posix_spawn_file_actions_addclosefrom_np(3) when available and close_others is set.
 * 6. Attributes: empty signal mask, SIGPIPE reset to default, optional new process group (pgroup 0 means
 *    the child's own pid). On Apple with close_others, POSIX_SPAWN_CLOEXEC_DEFAULT is added.
 * 7. posix_spawnp().
 * @note A chdir failure is reported through the same errno path as an exec failure. It is not distinguished.
 * @warning Without addclosefrom_np (glibc before 2.34 and non-Apple systems that lack it) the posix_spawn path does
 *          not close inherited descriptors above 2. Those are inherited unless they carry FD_CLOEXEC.
 */
Expected<pid_t> spawn_with_posix_spawn(const SpawnRequest& r) {
    posix_spawn_file_actions_t fa;
    if (int rc = posix_spawn_file_actions_init(&fa); rc != 0)
        return fail(ErrorCode::SpawnFailed, rc, "posix_spawn_file_actions_init: " + errno_text(rc));
    struct FaGuard { posix_spawn_file_actions_t* p; ~FaGuard() { posix_spawn_file_actions_destroy(p); } } fa_guard{&fa};
    posix_spawnattr_t at;
    if (int rc = posix_spawnattr_init(&at); rc != 0)
        return fail(ErrorCode::SpawnFailed, rc, "posix_spawnattr_init: " + errno_text(rc));
    struct AtGuard { posix_spawnattr_t* p; ~AtGuard() { posix_spawnattr_destroy(p); } } at_guard{&at};

    int rc = 0;
#if TK4CPP_PROCESS_HAVE_ADDCHDIR
#if defined(__APPLE__) && defined(__clang__)
    // The macOS 26 SDK deprecates the _np name in favour of posix_spawn_file_actions_addchdir. The _np name is kept
    // because the library still supports older deployment targets, where the replacement is not available.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
    if (!r.cwd->empty()) rc = posix_spawn_file_actions_addchdir_np(&fa, r.cwd->c_str());
#if defined(__APPLE__) && defined(__clang__)
#pragma clang diagnostic pop
#endif
#endif
    if (rc == 0) {
        switch (r.in_mode) {
            case StdinMode::Null:    rc = posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0); break;
            case StdinMode::Pipe:    rc = posix_spawn_file_actions_adddup2(&fa, r.in_r, STDIN_FILENO); break;
            case StdinMode::Inherit:
#if defined(__APPLE__) && defined(POSIX_SPAWN_CLOEXEC_DEFAULT)
                if (r.close_others) rc = posix_spawn_file_actions_addinherit_np(&fa, STDIN_FILENO);
#endif
                break;
        }
    }
    if (rc == 0) rc = posix_spawn_file_actions_adddup2(&fa, r.out_w, STDOUT_FILENO);
    if (rc == 0) rc = posix_spawn_file_actions_adddup2(&fa, r.err_w, STDERR_FILENO);
#if TK4CPP_PROCESS_HAVE_ADDCLOSEFROM
    if (rc == 0 && r.close_others) rc = posix_spawn_file_actions_addclosefrom_np(&fa, 3);
#endif
    if (rc != 0) return fail(ErrorCode::SpawnFailed, rc, "posix_spawn file actions: " + errno_text(rc));

    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
    sigset_t empty, def;
    sigemptyset(&empty);
    sigemptyset(&def);
    sigaddset(&def, SIGPIPE);   // a host that ignores SIGPIPE must not make children ignore it too
    posix_spawnattr_setsigmask(&at, &empty);
    posix_spawnattr_setsigdefault(&at, &def);
    if (r.group) {
        flags = static_cast<short>(flags | POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&at, 0);
    }
#if defined(__APPLE__) && defined(POSIX_SPAWN_CLOEXEC_DEFAULT)
    if (r.close_others) flags = static_cast<short>(flags | POSIX_SPAWN_CLOEXEC_DEFAULT);
#endif
    posix_spawnattr_setflags(&at, flags);

    pid_t pid = -1;
    rc = posix_spawnp(&pid, r.exe->c_str(), &fa, &at, r.argv, r.envp);
    if (rc != 0)
        return fail(classify_spawn_errno(rc), rc, "Cannot execute '" + *r.exe + "': " + errno_text(rc));
    return pid;
}

// ---- spawn back-end 2: fork/exec (portable fallback, exact error reporting) ----------------------

/**
 * @brief Resolves an executable name the way execvp() does, in the parent process.
 * @param exe Name. A name containing '/' is returned unchanged.
 * @return The first candidate that is an executable regular file. Otherwise an error: EACCES if any
 *         regular candidate was found but was not executable, ENOENT otherwise.
 * @details Walks the parent's PATH, or "/usr/local/bin:/usr/bin:/bin" when PATH is unset. An empty entry
 *          means the current directory. Done before fork() so that the child only calls execve().
 */
Expected<std::string> resolve_executable(const std::string& exe) {
    if (exe.find('/') != std::string::npos) return exe;
    const char* path_env = std::getenv("PATH");
    const std::string path = path_env ? path_env : "/usr/local/bin:/usr/bin:/bin";
    int best_errno = ENOENT;
    std::size_t pos = 0;
    while (pos <= path.size()) {
        std::size_t end = path.find(':', pos);
        if (end == std::string::npos) end = path.size();
        std::string dir = path.substr(pos, end - pos);
        if (dir.empty()) dir = ".";
        const std::string cand = dir + "/" + exe;
        struct stat st{};
        if (stat(cand.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
            if (access(cand.c_str(), X_OK) == 0) return cand;
            best_errno = EACCES;
        }
        pos = end + 1;
    }
    return fail(classify_spawn_errno(best_errno), best_errno, "Cannot execute '" + exe + "': " + errno_text(best_errno));
}

/**
 * @brief Child side of fork(). Uses only async-signal-safe calls and never returns.
 * @param r        Spawn request.
 * @param path     Resolved executable.
 * @param errfd    Write end of the close-on-exec error pipe. Receives {errno, stage} on failure.
 * @param max_fd   Upper bound of the fallback close loop.
 * @param empty    Empty signal set, installed just before exec.
 * @details Failure stages: 1 setpgid, 2 stdio redirection, 3 chdir, 4 execve. On failure the child writes two
 *          integers and calls _exit(127).
 * @par Algorithm
 * 1. setpgid(0, 0) when a process group is requested.
 * 2. Redirect stdin (/dev/null, or the pipe read end), stdout and stderr with dup2.
 * 3. chdir() when a working directory is set.
 * 4. Set SIGPIPE to SIG_DFL.
 * 5. When close_others is set: close descriptors from 3 upward except errfd, which must survive until exec.
 *    close_range(2) is used where available; otherwise a loop up to max_fd.
 * 6. Install the empty signal mask.
 * 7. execve(path, argv, envp).
 */
[[noreturn]] void fork_child(const SpawnRequest& r, const char* path, int errfd, int max_fd, const sigset_t* empty) {
    auto die = [&](int stage) {
        int e[2] = {errno, stage};
        ssize_t ignored = write(errfd, e, sizeof e);
        (void)ignored;
        _exit(127);
    };
    if (r.group && setpgid(0, 0) != 0) die(1);
    if (r.new_session && setsid() < 0) die(1);
    switch (r.in_mode) {
        case StdinMode::Null: {
            const int fd = open("/dev/null", O_RDONLY);
            if (fd < 0) die(2);
            if (fd != STDIN_FILENO) { if (dup2(fd, STDIN_FILENO) < 0) die(2); close(fd); }
            break;
        }
        case StdinMode::Pipe:    if (dup2(r.in_r, STDIN_FILENO) < 0) die(2); break;
        case StdinMode::Inherit: break;
    }
    if (dup2(r.out_w, STDOUT_FILENO) < 0) die(2);
    if (dup2(r.err_w, STDERR_FILENO) < 0) die(2);
    if (!r.cwd->empty() && chdir(r.cwd->c_str()) != 0) die(3);
#if defined(__linux__)
    // Joining the cgroup before exec means the child and all its descendants are capped from their first instruction.
    if (r.cgroup_procs) join_cgroup(r.cgroup_procs);
#endif
    if (r.gate_fd >= 0) {
        // Wait for the caller's go byte. Read before close_others, which would close the gate.
        char go = 0;
        ssize_t g;
        do { g = read(r.gate_fd, &go, 1); } while (g < 0 && errno == EINTR);
        if (g != 1) die(4);   // the caller gave up: exec must not run
        close(r.gate_fd);
    }
    struct sigaction sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_handler = SIG_DFL;
    sigaction(SIGPIPE, &sa, nullptr);
    if (r.close_others) {
#if defined(__linux__) && defined(SYS_close_range)
        // close_range(3, errfd-1) and (errfd+1, ~0): errfd is close-on-exec and must survive until exec.
        bool done = false;
        if (errfd > 3) done = syscall(SYS_close_range, 3U, static_cast<unsigned>(errfd - 1), 0U) == 0;
        else done = true;
        if (done && syscall(SYS_close_range, static_cast<unsigned>(errfd + 1), ~0U, 0U) == 0) goto closed;
#endif
        for (int fd = 3; fd < max_fd; ++fd) if (fd != errfd) close(fd);
#if defined(__linux__) && defined(SYS_close_range)
    closed:;
#endif
    }
    pthread_sigmask(SIG_SETMASK, empty, nullptr);
    execve(path, r.argv, r.envp);
    die(4);
    _exit(127);
}

/**
 * @brief Spawns the child with fork() and execve(), reporting child-side failures exactly.
 * @param r Spawn request.
 * @return The pid, or a typed Error. For a child-side failure the native_error is the child's errno.
 * @par Algorithm
 * 1. resolve_executable() in the parent. Any allocation or PATH walk happens before fork().
 * 2. make_pipe() for the error report. Failure is PipeFailed.
 * 3. max_fd from sysconf(_SC_OPEN_MAX), capped at 65536; 1024 when the limit is unknown.
 * 4. Block all signals in the calling thread, fork(), then restore the previous mask in the parent.
 * 5. The child runs fork_child(). The parent drops its copy of the write end.
 * 6. Read the error pipe. EOF means exec succeeded, because close-on-exec closed the pipe. Eight bytes mean
 *    failure: waitpid() reaps the child. Stage 3 maps to WorkingDirectoryFailed. Others use classify_spawn_errno().
 * @par Complexity
 * One fork, plus a blocking read that ends at exec or at exit. The parent waits for the child's exec.
 * @note Because exec has happened when this returns, setpgid() in the child has also happened.
 * @warning A read error other than EINTR is treated as success, because the code falls through to return the pid.
 */
Expected<pid_t> spawn_with_fork(const SpawnRequest& r) {
    auto path = resolve_executable(*r.exe);
    if (!path) return std::unexpected(path.error());
    Fd ep_r, ep_w;
    if (!make_pipe(ep_r, ep_w)) return fail(ErrorCode::PipeFailed, errno, "error pipe: " + errno_text(errno));

    long lim = sysconf(_SC_OPEN_MAX);
    const int max_fd = static_cast<int>(lim <= 0 ? 1024 : std::min<long>(lim, 65536));
    sigset_t all, old, empty;
    sigfillset(&all);
    sigemptyset(&empty);
    pthread_sigmask(SIG_SETMASK, &all, &old);   // no handler may run in the child before exec
    const pid_t pid = fork();
    if (pid == 0) fork_child(r, path->c_str(), ep_w.get(), max_fd, &empty);
    const int fork_errno = errno;
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    if (pid < 0) return fail(ErrorCode::SpawnFailed, fork_errno, "fork: " + errno_text(fork_errno));
    ep_w.reset();

    int e[2] = {0, 0};
    ssize_t n;
    do { n = read(ep_r.get(), e, sizeof e); } while (n < 0 && errno == EINTR);
    if (n == static_cast<ssize_t>(sizeof e)) {
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        static const char* const stages[] = {"", "setpgid", "stdio redirection", "chdir", "exec"};
        const char* stage = (e[1] >= 1 && e[1] <= 4) ? stages[e[1]] : "spawn";
        ErrorCode code = e[1] == 3 ? ErrorCode::WorkingDirectoryFailed : classify_spawn_errno(e[0]);
        return fail(code, e[0], std::string("Cannot execute '") + *r.exe + "' (" + stage + "): " + errno_text(e[0]));
    }
    return pid;
}

} // namespace

// ============================================================================================
// FileSink
// ============================================================================================
/** @brief POSIX implementation of the file sink. */
namespace detail {

/**
 * @brief Opens the file (POSIX).
 * @param path   UTF-8 path.
 * @param append true for O_APPEND, false for O_TRUNC.
 * @return Empty on success. OutputFileFailed with errno otherwise.
 * @details Flags: O_WRONLY | O_CREAT | O_CLOEXEC plus O_APPEND or O_TRUNC. Mode 0666, subject to umask.
 *          open() is retried on EINTR.
 */
Expected<void> FileSink::open(const std::string& path, bool append) {
    close();
    const int flags = O_WRONLY | O_CREAT | O_CLOEXEC | (append ? O_APPEND : O_TRUNC);
    int fd;
    do { fd = ::open(path.c_str(), flags, 0666); } while (fd < 0 && errno == EINTR);
    if (fd < 0) return fail(ErrorCode::OutputFileFailed, errno, "Cannot open '" + path + "': " + errno_text(errno));
    fd_ = fd;
    return {};
}
/** @brief True when a descriptor is held. */
bool FileSink::is_open() const noexcept { return fd_ >= 0; }
/**
 * @brief Writes all of @p data.
 * @param data Bytes.
 * @return true when everything was written. false on the first error other than EINTR.
 * @details Partial writes are continued. The descriptor is blocking, so EAGAIN is not retried.
 */
bool FileSink::write(std::string_view data) noexcept {
    while (!data.empty()) {
        const ssize_t n = ::write(fd_, data.data(), data.size());
        if (n < 0) { if (errno == EINTR) continue; return false; }
        data.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
}
/** @brief Closes the descriptor if it is open. */
void FileSink::close() noexcept { if (fd_ >= 0) { ::close(fd_); fd_ = -1; } }

/**
 * @brief POSIX half of probe_identity(). Read-only.
 * @param id Identity to check.
 * @return Linux: Gone when /proc/<pid>/stat is missing or the process is a zombie; Reused when the start time differs;
 *         Alive otherwise. Unknown on read errors other than ENOENT and ESRCH, and on every other POSIX system.
 */
AttachState platform_probe_identity(const ProcessIdentity& id) {
#if defined(__linux__)
    if (id.pid <= 0 || id.start_time == 0) return AttachState::Unknown;
    char state = 0;
    std::uint64_t start = 0;
    const int e = read_stat(id.pid, state, start);
    if (e == ENOENT || e == ESRCH) return AttachState::Gone;
    if (e != 0) return AttachState::Unknown;
    if (state == 'Z' || state == 'X') return AttachState::Gone;   // exited, waiting to be reaped
    return start == id.start_time ? AttachState::Alive : AttachState::Reused;
#else
    (void)id;
    return AttachState::Unknown;
#endif
}

} // namespace detail

// ============================================================================================
// Native state and Impl hooks
// ============================================================================================

/**
 * @brief POSIX platform state of one child.
 * @details Owned through Impl::native_. Holds the child pid, the group flag, the parent's pipe ends,
 * the I/O thread, its stop flag, its completion latch and the errno from waitid().
 * Destroyed only after every thread has stopped.
 */
struct Process::Impl::Native {
    /** @brief Pid of the direct child. Also its process group id when group is true. */
    pid_t child = -1;
    /** @brief True when the child leads its own process group (TreePolicy other than None). */
    bool group = false;
    /**
     * @brief Parent-side pipe ends: stdout read, stderr read, stdin write, wake-up read and wake-up write.
     * @details Ends that are not in use are empty.
     */
    Fd out_r, err_r, in_w, wake_r, wake_w;
    std::mutex wake_mu;                    ///< Guards wake_w against use-after-close (fd reuse).
    /** @brief The single I/O thread (poll loop). Joined by platform_drain(). */
    std::thread io;
    /** @brief Set by platform_drain() when the output must be abandoned. */
    std::atomic<bool> stop{false};
    /** @brief Counted down by the I/O thread on exit; waited on with a timeout. */
    detail::Latch io_done;
    /** @brief errno from waitid() when it failed (typically ECHILD). Zero otherwise. */
    int wait_errno = 0;
    /** @brief cgroup created for this child, owned until platform_release(); empty when none. Linux only. */
    std::string cgroup_dir;
#if !TK4CPP_HAVE_WAITID
    /** @brief Status captured by waitpid() on platforms without waitid(). */
    int raw_status = 0;
    /** @brief True when raw_status holds a collected status. */
    bool have_status = false;
#endif
};

namespace {
/**
 * @brief Writes one byte to the wake-up pipe, if it is open.
 * @param m Mutex that guards @p w against concurrent close.
 * @param w Write end of the wake-up pipe.
 * @details Holding @p m prevents a write to a descriptor number that was closed and reused.
 */
void do_wake(std::mutex& m, Fd& w) {
    std::lock_guard<std::mutex> l(m);
    if (w) { const char b = 1; ssize_t ignored = ::write(w.get(), &b, 1); (void)ignored; }
}
}

/** @brief Body of the POSIX I/O thread (defined below). */
static void io_main(Process::Impl& self, Process::Impl::Native& n);

/**
 * @brief Spawns the child and starts the I/O thread (POSIX).
 * @return Empty on success, with native_ set. On failure the descriptors are released by RAII and the error is returned.
 * @par Algorithm
 * 1. If working_directory is set: stat() it. It must be a directory with search permission (access X_OK).
 *    Failure is WorkingDirectoryFailed.
 * 2. Build the environment block and argv (argv[0] is the executable as given). The pointers stay valid through the spawn.
 * 3. make_pipe() for stdout, for stderr unless merged, for stdin when a pipe is requested, and the wake-up pair.
 *    The child ends are kept in locals.
 * 4. set_nonblocking() on every parent end. grow_pipe() on the stdout, stderr and stdin pipes.
 * 5. group = (tree_policy != None). Build the SpawnRequest.
 * 6. Spawn with the fork path when TK4CPP_PROCESS_FORCE_FORK is defined, or when addchdir_np is unavailable and a
 *    working directory is set. Otherwise use posix_spawn.
 * 7. Close the child's ends in the parent. Record pid_ and tree_managed_ (= group).
 * 8. Start the I/O thread. If that fails, SIGKILL the group or the child, reap it, return SpawnFailed.
 * 9. Move the Native block into native_.
 * @par Complexity
 * O(E + A) for the environment and argv copies, plus the spawn.
 * @note Tree ownership on POSIX never degrades: BestEffort and Required both create the group.
 */
Expected<void> Process::Impl::platform_start() {
    auto nat = std::make_unique<Native>();
    Native& n = *nat;
    const Options& o = options_;

    if (!o.working_directory.empty()) {
        struct stat st{};
        if (stat(o.working_directory.c_str(), &st) != 0)
            return fail(ErrorCode::WorkingDirectoryFailed, errno,
                        "Working directory '" + o.working_directory + "': " + errno_text(errno));
        if (!S_ISDIR(st.st_mode) || access(o.working_directory.c_str(), X_OK) != 0)
            return fail(ErrorCode::WorkingDirectoryFailed, S_ISDIR(st.st_mode) ? EACCES : ENOTDIR,
                        "Working directory '" + o.working_directory + "' is not an accessible directory");
    }

    std::vector<std::string> env = build_environment(o);
    std::vector<char*> envp;
    envp.reserve(env.size() + 1);
    for (auto& e : env) envp.push_back(e.data());
    envp.push_back(nullptr);
    std::vector<std::string> argv_store;
    argv_store.reserve(arguments_.size() + 1);
    argv_store.push_back(executable_);
    argv_store.insert(argv_store.end(), arguments_.begin(), arguments_.end());
    std::vector<char*> argv;
    argv.reserve(argv_store.size() + 1);
    for (auto& a : argv_store) argv.push_back(a.data());
    argv.push_back(nullptr);

    Fd out_w, err_w, in_r;
    auto pipe_fail = [&](const char* what) {
        return fail(ErrorCode::PipeFailed, errno, std::string("Cannot create ") + what + " pipe: " + errno_text(errno));
    };
    if (!make_pipe(n.out_r, out_w)) return pipe_fail("stdout");
    if (!o.merge_stderr_to_stdout && !make_pipe(n.err_r, err_w)) return pipe_fail("stderr");
    if (wants_stdin_pipe() && !make_pipe(in_r, n.in_w)) return pipe_fail("stdin");
    if (!make_pipe(n.wake_r, n.wake_w)) return pipe_fail("wake-up");
    for (int fd : {n.out_r.get(), n.err_r.get(), n.in_w.get(), n.wake_r.get(), n.wake_w.get()})
        if (fd >= 0 && !set_nonblocking(fd)) return pipe_fail("non-blocking");
    grow_pipe(n.out_r.get());
    if (n.err_r) grow_pipe(n.err_r.get());
    if (n.in_w) grow_pipe(n.in_w.get());

    // Caps are prepared before the spawn: the child joins its cgroup before exec (fork path), so it
    // is capped from its first instruction. The outcome is confirmed after the spawn.
    const std::string cg_dir = cgroup::prepare(o.limits, limits_, o.measure_tree_memory);
    const std::string cg_procs = cg_dir.empty() ? std::string{} : cg_dir + "/cgroup.procs";

    n.group = o.tree_policy != TreePolicy::None;
    SpawnRequest req{&executable_, argv.data(), envp.data(), &o.working_directory,
                     wants_stdin_pipe() ? StdinMode::Pipe : o.stdin_mode,
                     in_r.get(), out_w.get(), o.merge_stderr_to_stdout ? out_w.get() : err_w.get(),
                     n.group, o.close_inherited_handles, cg_dir.empty() ? nullptr : cg_procs.c_str()};

    bool use_fork = !cg_dir.empty();
#if defined(TK4CPP_PROCESS_FORCE_FORK)
    use_fork = true;
#elif !TK4CPP_PROCESS_HAVE_ADDCHDIR
    use_fork = use_fork || !o.working_directory.empty();
#endif
    auto spawned = use_fork ? spawn_with_fork(req) : spawn_with_posix_spawn(req);
    if (!spawned) {
        if (!cg_dir.empty()) cgroup::remove(cg_dir, false);
        return std::unexpected(spawned.error());
    }
    n.child = *spawned;
    out_w.reset();
    err_w.reset();
    in_r.reset();

    pid_ = static_cast<long long>(n.child);
    tree_managed_ = n.group;

    // Identity is captured here, before the monitor thread exists: the child cannot be reaped yet.
#if defined(__linux__)
    {
        char state = 0;
        std::uint64_t start = 0;
        if (read_stat(n.child, state, start) == 0 && start != 0)
            identity_ = ProcessIdentity{static_cast<long long>(n.child), start};

        if (!cg_dir.empty()) {
            if (cgroup::contains(cg_procs, static_cast<long long>(n.child))) {
                if (limits_.memory.requested && !limits_.memory.reason) limits_.memory.enforced = true;
                if (limits_.cpu.requested && !limits_.cpu.reason) limits_.cpu.enforced = true;
                n.cgroup_dir = cg_dir;
            } else {
                const std::string msg = "child could not be moved into its cgroup " + cg_dir;
                for (LimitResult* lr : {&limits_.memory, &limits_.cpu})
                    if (lr->requested && !lr->reason) lr->reason = Error{ErrorCode::Unsupported, 0, msg};
                cgroup::remove(cg_dir, false);
            }
        }
    }
#endif

    n.io_done.add(1);
    try {
        n.io = std::thread([this, &n] { io_main(*this, n); });
    } catch (const std::exception& ex) {
        ::kill(n.group ? -n.child : n.child, SIGKILL);
        int st = 0;
        while (waitpid(n.child, &st, 0) < 0 && errno == EINTR) {}
        if (!n.cgroup_dir.empty()) cgroup::remove(n.cgroup_dir, false);
        return fail(ErrorCode::SpawnFailed, 0, std::string("Cannot create I/O thread: ") + ex.what());
    }
    native_ = nat.release();
    return {};
}

/**
 * @brief Blocks until the direct child exits, without reaping it.
 * @details waitid(P_PID, WEXITED | WNOWAIT) with EINTR retry. On any other error, wait_errno is set and the
 *          function returns at once.
 * @warning If SIGCHLD is ignored, the kernel reaps the child on exit. waitid() then fails with ECHILD and the
 *          zombie that reserves the pid is gone before the tree sweep runs. The sweep may then signal a recycled
 *          process group.
 * @todo Verify this on Linux and macOS. Consider skipping the sweep when wait_errno is set.
 */
void Process::Impl::platform_wait_exit() {
    Native& n = *native_;
#if TK4CPP_HAVE_WAITID
    siginfo_t info;
    std::memset(&info, 0, sizeof info);
    while (waitid(P_PID, static_cast<id_t>(n.child), &info, WEXITED | WNOWAIT) != 0) {
        if (errno == EINTR) continue;
        n.wait_errno = errno;   // typically ECHILD: SIGCHLD ignored or child reaped by foreign code
        break;
    }
#else
    int st = 0;
    pid_t r;
    do { r = waitpid(n.child, &st, 0); } while (r < 0 && errno == EINTR);
    if (r == n.child) { n.raw_status = st; n.have_status = true; } else n.wait_errno = errno;
#endif
}

/**
 * @brief Pids of the live descendants of @p root, read from /proc before any signal is sent (Linux).
 * @details killpg() reaches only the members of the process group. A descendant that calls setsid() or
 *          setpgid() leaves that group and would survive the tree kill. Its parent link still names a living
 *          ancestor, so the tree is rebuilt from /proc/<pid>/stat. A descendant whose parent exited before the
 *          snapshot was re-parented to init (or a subreaper) and cannot be found this way.
 * @param root Direct child of the Process object.
 * @return The descendants in breadth-first order; empty on other systems or when /proc cannot be read.
 */
std::vector<pid_t> live_descendants(pid_t root) {
#if defined(__linux__)
    std::map<pid_t, std::vector<pid_t>> children;
    if (DIR* dir = opendir("/proc")) {
        while (const dirent* e = readdir(dir)) {
            if (!std::isdigit(static_cast<unsigned char>(e->d_name[0]))) continue;
            std::ifstream in(std::string("/proc/") + e->d_name + "/stat");
            std::string line;
            if (!std::getline(in, line)) continue;
            const auto rp = line.rfind(')');
            if (rp == std::string::npos) continue;
            std::istringstream fields(line.substr(rp + 1));
            std::string state;
            long long ppid = 0;
            fields >> state >> ppid;
            if (fields.fail()) continue;
            children[static_cast<pid_t>(ppid)].push_back(static_cast<pid_t>(std::strtol(e->d_name, nullptr, 10)));
        }
        closedir(dir);
    }
    std::vector<pid_t> queue{root}, out;
    for (std::size_t i = 0; i < queue.size(); ++i)
        for (pid_t c : children[queue[i]]) { out.push_back(c); queue.push_back(c); }
    return out;
#else
    (void)root;
    return {};
#endif
}

/** @brief Sends @p sig to each pid of @p pids. ESRCH (already gone) is expected and ignored. */
void signal_each(const std::vector<pid_t>& pids, int sig) {
    for (pid_t p : pids) (void)::kill(p, sig);
}

/**
 * @brief Sends SIGTERM to the process group (when owned) or to the child.
 * @return Always true on POSIX: the request was attempted, so the grace period applies.
 * @details ESRCH is ignored. Other errors are recorded as SpawnFailed warnings.
 */
bool Process::Impl::platform_terminate_locked() {
    Native& n = *native_;
    const std::vector<pid_t> tree = n.group ? live_descendants(n.child) : std::vector<pid_t>{};
    if (::kill(n.group ? -n.child : n.child, SIGTERM) == 0) request_signal_ = SIGTERM;
    else if (errno != ESRCH) note_error({ErrorCode::SpawnFailed, errno, "SIGTERM: " + errno_text(errno)});
    signal_each(tree, SIGTERM);
    return true;
}

/**
 * @brief Sends SIGKILL to the process group (when owned) or to the child.
 * @details Called only while the child is unreaped, so the pid and process group id cannot be recycled.
 *          ESRCH is ignored. Other errors are recorded as SpawnFailed warnings.
 */
void Process::Impl::platform_kill_locked() {
    Native& n = *native_;
    const std::vector<pid_t> tree = n.group ? live_descendants(n.child) : std::vector<pid_t>{};
    if (::kill(n.group ? -n.child : n.child, SIGKILL) == 0) request_signal_ = SIGKILL;
    else if (errno != ESRCH) note_error({ErrorCode::SpawnFailed, errno, "SIGKILL: " + errno_text(errno)});
    signal_each(tree, SIGKILL);
}

/**
 * @brief Collects the status with waitpid() and decodes it.
 * @return Kind::Exited with the exit code, Kind::Signaled with the signal number, or Kind::Unknown with a
 *         WaitFailed error when the status is unavailable (SIGCHLD ignored, or reaped elsewhere).
 * @details Encoding of the POSIX wait status s (WIFEXITED and WIFSIGNALED select the branch):
 * \f[ c = \frac{s \,\&\, \mathtt{0xFF00}}{256}, \qquad \sigma = s \,\&\, \mathtt{0x7F} \f]
 * @pre mu_ is held and the child has exited.
 */
ExitStatus Process::Impl::platform_reap_locked() {
    Native& n = *native_;
    ExitStatus es;
    int st = 0;
    bool got = false;
    rusage ru{};
    bool have_ru = false;   // only the wait4() path collects usage; the waitpid() fallback does not
#if TK4CPP_HAVE_WAITID
    if (n.wait_errno == 0) {
        pid_t r;
        do { r = wait4(n.child, &st, 0, &ru); } while (r < 0 && errno == EINTR);
        got = r == n.child;
        have_ru = got;
        if (!got) n.wait_errno = errno;
    }
#else
    if (n.have_status) { st = n.raw_status; got = true; }
#endif
    if (!got) {
        note_error({ErrorCode::WaitFailed, n.wait_errno,
                    "Exit status unavailable (SIGCHLD ignored or child reaped elsewhere): " + errno_text(n.wait_errno)});
        return es;   // Kind::Unknown
    }
    if (WIFEXITED(st)) { es.kind = ExitStatus::Kind::Exited; es.code = WEXITSTATUS(st); }
    else if (WIFSIGNALED(st)) { es.kind = ExitStatus::Kind::Signaled; es.signal = WTERMSIG(st); es.code = -1; }
    // Killed by request only when the status shows the very signal that kill()/terminate() sent.
    es.killed_by_request = request_signal_ != 0 && es.kind == ExitStatus::Kind::Signaled && es.signal == request_signal_;
#if defined(__linux__)
    // An OOM kill of the child's own cgroup is a SIGKILL that the cgroup counts in memory.events.
    if (es.kind == ExitStatus::Kind::Signaled && es.signal == SIGKILL && !n.cgroup_dir.empty()) {
        const auto oom = detail::cgroup_event_count(cgroup::read_file(n.cgroup_dir + "/memory.events"), "oom_kill");
        es.oom_killed = oom.has_value() && *oom > 0;
    }
#endif
    if (have_ru) {
        resources_ = to_usage(ru);
#if defined(__linux__)
        // Read before the cgroup is removed (platform_release). Absent when no cgroup was created.
        if (!n.cgroup_dir.empty()) resources_->tree_peak_memory_bytes = cgroup::read_u64(n.cgroup_dir + "/memory.peak");
#endif
    }
    return es;
}

/**
 * @brief Waits up to @p timeout for EOF on the pipes, then asks the I/O thread to stop and joins it.
 * @param timeout Time allowed for the I/O thread to finish on its own.
 * @return true when the thread finished in time (output complete). false when it was stopped.
 * @par Algorithm
 * 1. Wait on io_done for timeout. If it completes, skip to step 4.
 * 2. Set stop and write to the wake-up pipe so that poll() returns.
 * 3. Wait up to 5 s on io_done. The I/O thread runs a final pass with a 500 ms deadline and zero-timeout polls.
 * 4. Join the thread unconditionally.
 * @par Bound
 * \f[ t_{\text{wait}} \le T_d + 5\,\mathrm{s} \f]  with T_d = output_drain_timeout.
 * @warning Step 4 joins even if io_done was not reached within 5 s. A thread stuck outside poll() would block the monitor.
 *          The I/O thread uses non-blocking descriptors, so this is unlikely.
 * @todo Replace the unconditional join with a bounded wait, detaching the thread and keeping the Native block alive if it expires.
 */
bool Process::Impl::platform_drain(std::chrono::milliseconds timeout) {
    if (!native_) return true;
    Native& n = *native_;
    bool clean = n.io_done.wait_for(timeout);
    if (!clean) {
        n.stop.store(true);
        do_wake(n.wake_mu, n.wake_w);
        n.io_done.wait_for(std::chrono::seconds(5));
    }
    if (n.io.joinable()) n.io.join();
    return clean;
}

/** @brief Writes one byte to the wake-up pipe so the I/O thread re-reads the stdin queue. */
void Process::Impl::platform_wake_stdin() {
    if (native_) do_wake(native_->wake_mu, native_->wake_w);
}

/**
 * @brief Closes the parent ends and the wake-up pipe. Idempotent.
 * @details Returns without action while the I/O thread is joinable. The monitor calls it again after the join.
 *          The wake-up write end is closed under wake_mu so that no write uses a reused descriptor.
 */
void Process::Impl::platform_release() {
    if (!native_) return;
    Native& n = *native_;
    if (n.io.joinable()) return;   // workers still running: the monitor releases after joining them
    n.out_r.reset();
    n.err_r.reset();
    n.in_w.reset();
    n.wake_r.reset();
    if (!n.cgroup_dir.empty()) {
        // Members are killed first when kill_tree_on_exit is set; a survivor leaves the directory in place.
        cgroup::remove(n.cgroup_dir, options_.kill_tree_on_exit);
        n.cgroup_dir.clear();
    }
    std::lock_guard<std::mutex> l(n.wake_mu);
    n.wake_w.reset();
}

/**
 * @brief Deletes the Native block and sets native_ to nullptr.
 * @pre No I/O thread is running.
 */
void Process::Impl::platform_destroy_native() {
    delete native_;
    native_ = nullptr;
}

// ============================================================================================
// I/O thread
// ============================================================================================

/**
 * @brief Body of the POSIX I/O thread. Multiplexes the pipes with poll(2).
 * @param self Owning Impl. Receives consume() calls and reads the stdin queue.
 * @param n    Native block of @p self.
 * @details SIGPIPE is blocked in this thread only, so a write to a dead child returns EPIPE rather than killing the host.
 * @par Algorithm
 * 1. Register as a worker of @p self. Block SIGPIPE. Allocate a 256 KiB read buffer.
 * 2. Loop:
 *    a. If stop was requested, enter the final pass with a 500 ms deadline and zero-timeout polls.
 *    b. Stdin: close the write end when the queue is shut, when the final pass has started, or when the queue is
 *       finished and drained. Otherwise, when wbuf is exhausted, take the next pending bytes into wbuf.
 *    c. Exit when no pipe end is open, or when the final-pass deadline has passed.
 *    d. poll() over stdout, stderr, stdin (only when wbuf has bytes) and the wake-up pipe. The timeout is infinite,
 *       or zero in the final pass.
 *    e. Empty the wake-up pipe. read_some() each readable stream: up to 8 reads per call, each up to the buffer size.
 *       EOF closes that end.
 *    f. Stdin: POLLERR, POLLHUP or POLLNVAL closes the write end and shuts the queue, because the reader is gone.
 *       POLLOUT writes as much as the pipe accepts and reports it through StdinQueue::note_sent().
 * 3. On return, the Done guard counts io_done down.
 * @par Complexity
 * One poll() per iteration over at most four descriptors. Reads and writes are O(bytes transferred).
 * @par Buffer sizing
 * Read buffer \f$ = 256 \cdot 1024 \f$ bytes. One call to read_some() reads at most 8 buffers per stream.
 */
static void io_main(Process::Impl& self, Process::Impl::Native& n) {
    struct Done { detail::Latch& l; ~Done() { l.count_down(); } } done{n.io_done};
    detail::tl_worker_owner = &self;

    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);                 // writes to a dead child must return EPIPE, not kill us
    pthread_sigmask(SIG_BLOCK, &blocked, nullptr);

    std::vector<char> buf(256 * 1024);
    std::string wbuf;
    std::size_t woff = 0;
    bool final_pass = false;
    std::chrono::steady_clock::time_point final_deadline{};

    auto read_some = [&](Fd& fd, bool is_err) {
        // Keep reading while the pipe is full-ish: saves a poll(2) per chunk under heavy output
        // while the bounded loop keeps stdout/stderr/stdin fair.
        for (int round = 0; round < 8 && fd; ++round) {
            const ssize_t r = ::read(fd.get(), buf.data(), buf.size());
            if (r > 0) {
                self.consume(std::string_view(buf.data(), static_cast<std::size_t>(r)), is_err);
            } else if (r == 0) { fd.reset(); }
            else {
                if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
                    self.note_error({ErrorCode::PipeFailed, errno, "read: " + errno_text(errno)});
                    fd.reset();
                }
                break;
            }
        }
    };
    auto close_in = [&](bool shut) {
        n.in_w.reset();
        wbuf.clear();
        woff = 0;
        if (shut) self.stdin_queue.shut();
    };

    for (;;) {
        if (!final_pass && n.stop.load()) {
            final_pass = true;
            final_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        }
        if (n.in_w) {
            if (final_pass || self.stdin_queue.is_shut()) close_in(false);
            else {
                if (woff >= wbuf.size()) { wbuf.clear(); woff = 0; self.stdin_queue.take(wbuf); }
                if (wbuf.empty() && self.stdin_queue.finished()) close_in(false);
            }
        }
        if (!n.out_r && !n.err_r && !n.in_w) break;
        if (final_pass && std::chrono::steady_clock::now() >= final_deadline) break;

        pollfd fds[4];
        int nfds = 0, i_out = -1, i_err = -1, i_in = -1;
        if (n.out_r) { i_out = nfds; fds[nfds++] = {n.out_r.get(), POLLIN, 0}; }
        if (n.err_r) { i_err = nfds; fds[nfds++] = {n.err_r.get(), POLLIN, 0}; }
        if (n.in_w && woff < wbuf.size()) { i_in = nfds; fds[nfds++] = {n.in_w.get(), POLLOUT, 0}; }
        const int i_wake = nfds;
        fds[nfds++] = {n.wake_r.get(), POLLIN, 0};

        const int rc = ::poll(fds, static_cast<nfds_t>(nfds), final_pass ? 0 : -1);
        if (rc < 0) {
            if (errno == EINTR) continue;
            self.note_error({ErrorCode::PipeFailed, errno, "poll: " + errno_text(errno)});
            break;
        }
        if (final_pass && rc == 0) break;

        if (fds[i_wake].revents & POLLIN) {
            char tmp[64];
            while (::read(n.wake_r.get(), tmp, sizeof tmp) > 0) {}
        }
        if (i_out >= 0 && (fds[i_out].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) read_some(n.out_r, false);
        if (i_err >= 0 && (fds[i_err].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) read_some(n.err_r, true);
        if (i_in >= 0 && n.in_w) {
            const short ev = fds[i_in].revents;
            if (ev & (POLLERR | POLLHUP | POLLNVAL)) close_in(true);    // reader side gone
            else if (ev & POLLOUT) {
                const ssize_t w = ::write(n.in_w.get(), wbuf.data() + woff, wbuf.size() - woff);
                if (w > 0) { woff += static_cast<std::size_t>(w); self.stdin_queue.note_sent(static_cast<std::size_t>(w)); }
                else if (w < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) close_in(true);
            }
        }
    }
}

namespace detail {

/**
 * @brief Starts a child that the caller never owns: double fork, new session, identity before exec.
 * @param executable Program as given by the caller.
 * @param arguments Arguments after the program name.
 * @param options Working directory, environment and output files.
 * @return The identity of the grandchild, or an Error with the child-side errno when exec failed.
 * @par Algorithm
 * 1. Validate the working directory, build argv and envp, open the output files (or /dev/null) in the caller.
 * 2. Create three pipes: the gate (caller to child), the exec-error report (close-on-exec on success) and the
 *    pid report (intermediate to caller). Block all signals around fork(), as spawn_with_fork() does.
 * 3. Fork an intermediate process. It forks the child and writes the child's pid to the pid report, then exits.
 *    The child runs fork_child() with the gate set, so it calls setsid() and waits for the gate before exec.
 * 4. The caller reads the pid, reaps the intermediate process, and reads the child's start time from /proc.
 * 5. Only then does the caller write the go byte. The child execs, and close-on-exec closes the error pipe.
 *    A read of eight bytes on the error pipe means the exec failed.
 * @par Ownership
 * The child is not a child of the caller, so the caller never waits for it and it leaves no zombie behind.
 * @note If the identity cannot be read, the child is killed before the go byte is written.
 */
void (*g_detach_before_go_hook)(long long) = nullptr;

Expected<ProcessIdentity> platform_start_detached(const std::string& executable,
                                                  const std::vector<std::string>& arguments,
                                                  const DetachOptions& options) {
    // Argument validation comes first, so an invalid name gives InvalidArgument on every platform.
    if (executable.empty() || executable.find('\0') != std::string::npos)
        return fail(ErrorCode::InvalidArgument, 0, "start_detached: empty or invalid executable name");
#if !defined(__linux__)
    (void)arguments;
    (void)options;
    return fail(ErrorCode::Unsupported, 0, "start_detached needs /proc to capture the identity: '" + executable + "'");
#else
    auto path = resolve_executable(executable);
    if (!path) return std::unexpected(path.error());

    if (!options.working_directory.empty()) {
        struct stat st{};
        const int e = stat(options.working_directory.c_str(), &st) != 0 ? errno : (S_ISDIR(st.st_mode) ? 0 : ENOTDIR);
        if (e != 0)
            return fail(ErrorCode::WorkingDirectoryFailed, e,
                        "Working directory '" + options.working_directory + "': " + errno_text(e));
    }

    Options env_opts;
    env_opts.inherit_environment = options.inherit_environment;
    env_opts.environment = options.environment;
    env_opts.unset_environment = options.unset_environment;
    std::vector<std::string> env = build_environment(env_opts);
    std::vector<char*> envp;
    envp.reserve(env.size() + 1);
    for (auto& e : env) envp.push_back(e.data());
    envp.push_back(nullptr);

    std::vector<std::string> argv_store;
    argv_store.reserve(arguments.size() + 1);
    argv_store.push_back(executable);
    argv_store.insert(argv_store.end(), arguments.begin(), arguments.end());
    std::vector<char*> argv;
    argv.reserve(argv_store.size() + 1);
    for (auto& a : argv_store) argv.push_back(a.data());
    argv.push_back(nullptr);

    auto open_output = [](const std::string& file, Fd& fd) {
        const std::string target = file.empty() ? std::string("/dev/null") : file;
        fd.reset(::open(target.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644));
        return fd.get() >= 0;
    };
    Fd out_fd, err_fd;
    if (!open_output(options.stdout_file, out_fd))
        return fail(ErrorCode::OutputFileFailed, errno, "stdout file '" + options.stdout_file + "': " + errno_text(errno));
    if (!open_output(options.stderr_file, err_fd))
        return fail(ErrorCode::OutputFileFailed, errno, "stderr file '" + options.stderr_file + "': " + errno_text(errno));

    Fd gate_r, gate_w, ep_r, ep_w, rp_r, rp_w;
    if (!make_pipe(gate_r, gate_w) || !make_pipe(ep_r, ep_w) || !make_pipe(rp_r, rp_w))
        return fail(ErrorCode::PipeFailed, errno, "start_detached pipes: " + errno_text(errno));

    long lim = sysconf(_SC_OPEN_MAX);
    const int max_fd = static_cast<int>(lim <= 0 ? 1024 : std::min<long>(lim, 65536));
    sigset_t all, old, empty;
    sigfillset(&all);
    sigemptyset(&empty);
    pthread_sigmask(SIG_SETMASK, &all, &old);   // no handler may run in either child before exec

    SpawnRequest req{&executable, argv.data(), envp.data(), &options.working_directory,
                     StdinMode::Null, -1, out_fd.get(), err_fd.get(),
                     /*group=*/false, /*close_others=*/true, /*cgroup_procs=*/nullptr,
                     gate_r.get(), /*new_session=*/true};

    const pid_t intermediate = fork();
    if (intermediate == 0) {
        // Only the caller writes the go byte. Dropping this copy before the second fork keeps the gate's
        // write end out of the grandchild, so if the caller dies before writing, fork_child reads
        // end-of-file and exits instead of waiting forever on a pipe that it keeps open itself.
        gate_w.reset();
        const pid_t child = fork();
        if (child == 0) fork_child(req, path->c_str(), ep_w.get(), max_fd, &empty);
        if (child > 0) {
            ssize_t ignored = write(rp_w.get(), &child, sizeof child);
            (void)ignored;
        }
        _exit(0);
    }
    const int fork_errno = errno;
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    if (intermediate < 0) return fail(ErrorCode::SpawnFailed, fork_errno, "fork: " + errno_text(fork_errno));

    // The caller keeps only the ends it uses. The child and the intermediate process hold the others.
    gate_r.reset();
    ep_w.reset();
    rp_w.reset();
    out_fd.reset();
    err_fd.reset();

    pid_t child = -1;
    ssize_t got;
    do { got = read(rp_r.get(), &child, sizeof child); } while (got < 0 && errno == EINTR);
    int st = 0;
    while (waitpid(intermediate, &st, 0) < 0 && errno == EINTR) {}
    if (got != static_cast<ssize_t>(sizeof child) || child <= 0) {
        if (child > 0) ::kill(child, SIGKILL);
        return fail(ErrorCode::SpawnFailed, 0, "Cannot start '" + executable + "': intermediate process failed");
    }

    // The child is blocked on the gate, so its start time is stable until the go byte.
    char state = 0;
    std::uint64_t start = 0;
    if (read_stat(static_cast<long long>(child), state, start) != 0 || start == 0) {
        const int e = errno;
        ::kill(child, SIGKILL);
        return fail(ErrorCode::Unsupported, e, "identity of '" + executable + "' cannot be read from /proc");
    }

    if (g_detach_before_go_hook) g_detach_before_go_hook(static_cast<long long>(child));
    // If the child died while waiting, the write fails with EPIPE and the kernel raises SIGPIPE in this
    // process, which would kill the caller. Block SIGPIPE around the write and drain it if it was raised,
    // so the caller gets the error below instead of its own death.
    const char go = 'g';
    sigset_t pipe_set, pipe_old;
    sigemptyset(&pipe_set);
    sigaddset(&pipe_set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_set, &pipe_old);
    ssize_t w;
    do { w = write(gate_w.get(), &go, 1); } while (w < 0 && errno == EINTR);
    const int go_errno = errno;
    if (w != 1) {
        const timespec none{0, 0};
        while (sigtimedwait(&pipe_set, nullptr, &none) == SIGPIPE) {}
    }
    pthread_sigmask(SIG_SETMASK, &pipe_old, nullptr);
    gate_w.reset();
    if (w != 1) {
        ::kill(child, SIGKILL);
        return fail(ErrorCode::SpawnFailed, go_errno, "start_detached: cannot release the child: " + errno_text(go_errno));
    }

    int e[2] = {0, 0};
    ssize_t n;
    do { n = read(ep_r.get(), e, sizeof e); } while (n < 0 && errno == EINTR);
    if (n == static_cast<ssize_t>(sizeof e)) {
        // exec failed in the child, which has already exited on its own. Stage numbers are those of fork_child().
        static const char* const stages[] = {"", "session", "stdio redirection", "chdir", "exec"};
        const char* stage = (e[1] >= 1 && e[1] <= 4) ? stages[e[1]] : "spawn";
        ErrorCode code = e[1] == 3 ? ErrorCode::WorkingDirectoryFailed : classify_spawn_errno(e[0]);
        return fail(code, e[0], "Cannot execute '" + executable + "' (" + stage + "): " + errno_text(e[0]));
    }
    return ProcessIdentity{static_cast<long long>(child), start};
#endif
}

} // namespace detail

} // namespace TK4CPP::Process

#endif // !_WIN32
