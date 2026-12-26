/**
 * @file ProcessWin32.cpp
 * @brief Windows back-end: CreateProcessW, a Job Object and an explicit handle inheritance list.
 *
 * @details Design:
 *  - the executable is resolved explicitly, because CreateProcessW does not search PATH when an application
 *    name is given. Arguments are quoted with the CommandLineToArgvW rules;
 *  - only the three standard handles are inherited (PROC_THREAD_ATTRIBUTE_HANDLE_LIST), so concurrent
 *    launches cannot leak each other's pipes;
 *  - the child is created suspended, put into a Job Object, and only then resumed, so no descendant can
 *    escape the tree;
 *  - blocked reads and writes are interrupted with CancelIoEx when a descendant keeps a pipe open.
 *
 * @par Launch sequence (summary of platform_start())
 * 1. Convert and resolve the executable and the arguments. Reject unsafe characters for .bat and .cmd.
 * 2. Build the command line and, when customised, the UTF-16 environment block.
 * 3. Create the pipes (inheritable at creation, non-inheritable on the parent ends).
 * 4. Create the Job Object (if a tree is wanted) with KILL_ON_JOB_CLOSE when kill_tree_on_exit is set.
 * 5. CreateProcessW with CREATE_SUSPENDED and the explicit handle list.
 * 6. Close the parent's copies of the child's pipe ends. Assign the child to the job.
 * 7. ResumeThread. Start the reader and writer threads.
 *
 * @par Complexity
 * Dominated by the process creation. Conversions are linear in the length of the command line and environment.
 */
#ifdef _WIN32

/** @brief Defined before windows.h so that its min and max macros do not break std::min and std::max. */
#ifndef NOMINMAX
#  define NOMINMAX
#endif
/** @brief Defined before windows.h to exclude rarely used headers. */
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>

#include "ProcessImpl.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <optional>

/** @brief Windows back-end: spawn, the platform hooks of Impl, and the reader and writer threads. */
namespace TK4CPP::Process {
/** @brief Helpers private to the Windows back-end. */
namespace {

/** @brief Shorthand for detail::fail in this file. */
using detail::fail;

/**
 * @brief Move-only RAII Win32 handle.
 * @details Both nullptr and INVALID_HANDLE_VALUE count as empty. Destruction calls CloseHandle.
 * @invariant Exactly one Handle owns each handle.
 */
class Handle {
public:
    /** @brief Creates an empty handle. */
    Handle() = default;
    /** @brief Takes ownership of @p h. @param h Handle, or nullptr. */
    explicit Handle(HANDLE h) noexcept : h_(h) {}
    /** @brief Moves ownership. The source becomes empty. @param o Source. */
    Handle(Handle&& o) noexcept : h_(o.release()) {}
    /**
     * @brief Move assignment. Closes the current handle first.
     * @param o Source. Becomes empty.
     * @return *this.
     */
    Handle& operator=(Handle&& o) noexcept { if (this != &o) reset(o.release()); return *this; }
    /** @brief Copying is not allowed: a handle has one owner. */
    Handle(const Handle&) = delete;
    /** @brief Copy assignment is not allowed: a handle has one owner. */
    Handle& operator=(const Handle&) = delete;
    /** @brief Closes the handle if valid. */
    ~Handle() { reset(); }
    /**
     * @brief Returns the raw handle without transferring ownership.
     * @return The handle, or nullptr / INVALID_HANDLE_VALUE when empty.
     */
    [[nodiscard]] HANDLE get() const noexcept { return h_; }
    /** @brief True when the handle is neither nullptr nor INVALID_HANDLE_VALUE. */
    [[nodiscard]] bool valid() const noexcept { return h_ && h_ != INVALID_HANDLE_VALUE; }
    /** @brief Same as valid(). */
    explicit operator bool() const noexcept { return valid(); }
    /**
     * @brief Gives up ownership without closing.
     * @return The former handle.
     */
    HANDLE release() noexcept { HANDLE h = h_; h_ = nullptr; return h; }
    /**
     * @brief Closes the current handle if valid, then takes @p h.
     * @param h New handle, or nullptr.
     */
    void reset(HANDLE h = nullptr) noexcept { if (valid()) CloseHandle(h_); h_ = h; }
private:
    HANDLE h_ = nullptr;
};

/**
 * @brief Formats a Win32 error code as UTF-8 text.
 * @param code Value of GetLastError().
 * @return "Windows error N: <system message>", with the message converted to UTF-8 and trailing whitespace removed.
 *         Only the number is returned when FormatMessageW fails.
 * @note The buffer from FormatMessageW is released with LocalFree.
 */
std::string win_error_text(DWORD code) {
    LPWSTR buffer = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::string result = "Windows error " + std::to_string(code);
    if (n && buffer) {
        std::wstring w(buffer, n);
        while (!w.empty() && (w.back() == L'\r' || w.back() == L'\n' || w.back() == L' ')) w.pop_back();
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        if (bytes > 0) {
            std::string u(static_cast<std::size_t>(bytes), '\0');
            WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), u.data(), bytes, nullptr, nullptr);
            result += ": " + u;
        }
    }
    if (buffer) LocalFree(buffer);
    return result;
}

/**
 * @brief Maps a Win32 error from CreateProcessW to an ErrorCode.
 * @param e Value of GetLastError().
 * @return ExecutableNotFound for FILE_NOT_FOUND, PATH_NOT_FOUND and INVALID_NAME. PermissionDenied for
 *         ACCESS_DENIED and ELEVATION_REQUIRED. WorkingDirectoryFailed for ERROR_DIRECTORY. InvalidArgument for
 *         FILENAME_EXCED_RANGE and BAD_LENGTH. SpawnFailed otherwise.
 */
ErrorCode classify(DWORD e) {
    switch (e) {
        case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_NAME: return ErrorCode::ExecutableNotFound;
        case ERROR_ACCESS_DENIED: case ERROR_ELEVATION_REQUIRED:                        return ErrorCode::PermissionDenied;
        case ERROR_DIRECTORY:                                                           return ErrorCode::WorkingDirectoryFailed;
        case ERROR_FILENAME_EXCED_RANGE: case ERROR_BAD_LENGTH:                         return ErrorCode::InvalidArgument;
        default:                                                                        return ErrorCode::SpawnFailed;
    }
}

/**
 * @brief Converts UTF-8 to UTF-16, rejecting malformed input.
 * @param s    UTF-8 text.
 * @param what Name used in the error message, for example "Argument".
 * @return The wide string (empty for empty input), or InvalidArgument.
 * @note MB_ERR_INVALID_CHARS makes malformed UTF-8 an error instead of a replacement character.
 */
Expected<std::wstring> to_wide(std::string_view s, const char* what) {
    if (s.empty()) return std::wstring{};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return fail(ErrorCode::InvalidArgument, 0, std::string(what) + " is not valid UTF-8");
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

/**
 * @brief Quotes one argv element following the CommandLineToArgvW and MSVCRT rules.
 * @param arg Argument text.
 * @return The argument unchanged when it is non-empty and has no space, tab, newline, vertical tab or double quote.
 *         Otherwise it is wrapped in double quotes. Inside the quotes, each run of backslashes before an embedded
 *         double quote is doubled and one more backslash escapes the quote. A run of backslashes at the end is doubled.
 * @note The same quoting is applied to the executable name.
 */
std::wstring quote_arg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    std::size_t slashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') { ++slashes; continue; }
        if (c == L'"') { out.append(slashes * 2 + 1, L'\\'); out += c; slashes = 0; continue; }
        out.append(slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    out += L'"';
    return out;
}

/**
 * @brief Case-insensitive ordinal comparison of two wide strings.
 * @return true when CompareStringOrdinal reports equality with ignore-case.
 */
bool ieq(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() &&
           CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

/**
 * @brief True when the path names an existing non-directory.
 * @param p Path.
 * @return true iff GetFileAttributesW succeeds and the directory attribute is clear.
 */
bool is_file(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/**
 * @brief True when the last path component has a dot in it.
 * @param p Path.
 * @return true iff the last dot comes after the last path separator.
 */
bool has_extension(const std::wstring& p) {
    const auto slash = p.find_last_of(L"\\/");
    const auto dot = p.find_last_of(L'.');
    return dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash);
}

/**
 * @brief Resolves the program the way a shell would for a program name.
 * @param exe Executable as given (UTF-16).
 * @return The full path of an existing file, or ExecutableNotFound.
 * @par Algorithm
 * 1. If exe contains a path separator or a colon, try it as given, then with ".exe" appended when it has no extension.
 * 2. Otherwise walk the parent's PATH (GetEnvironmentVariableW). Entries may be quoted. Empty entries are skipped.
 *    A separator is appended when missing. Each directory gets the same two tries.
 * 3. As a last resort, call SearchPathW with the extension ".exe".
 * @note Resolution happens before CreateProcessW, because passing the bare name to CreateProcessW would disable
 *       the PATH search (see the 3.0.0 entry of CHANGELOG.md).
 */
Expected<std::wstring> find_executable(const std::wstring& exe) {
    auto try_one = [](const std::wstring& base) -> std::wstring {
        if (is_file(base)) return base;
        if (!has_extension(base) && is_file(base + L".exe")) return base + L".exe";
        return {};
    };
    if (exe.find_first_of(L"\\/:") != std::wstring::npos) {
        if (auto r = try_one(exe); !r.empty()) return r;
        return fail(ErrorCode::ExecutableNotFound, ERROR_FILE_NOT_FOUND, "Executable not found");
    }
    const DWORD need = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    std::wstring path;
    if (need > 0) {
        path.resize(need);
        const DWORD got = GetEnvironmentVariableW(L"PATH", path.data(), need);
        path.resize(got);
    }
    std::size_t pos = 0;
    while (pos <= path.size()) {
        std::size_t end = path.find(L';', pos);
        if (end == std::wstring::npos) end = path.size();
        std::wstring dir = path.substr(pos, end - pos);
        pos = end + 1;
        if (dir.size() >= 2 && dir.front() == L'"' && dir.back() == L'"') dir = dir.substr(1, dir.size() - 2);
        if (dir.empty()) continue;
        if (dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
        if (auto r = try_one(dir + exe); !r.empty()) return r;
    }
    // Last resort: standard locations (application directory, system directories).
    wchar_t buf[MAX_PATH * 2];
    const DWORD n = SearchPathW(nullptr, exe.c_str(), L".exe", static_cast<DWORD>(std::size(buf)), buf, nullptr);
    if (n > 0 && n < std::size(buf)) return std::wstring(buf, n);
    return fail(ErrorCode::ExecutableNotFound, ERROR_FILE_NOT_FOUND, "Executable not found in PATH");
}

/**
 * @brief True when the program is a .bat or .cmd script (case-insensitive).
 * @details cmd.exe re-parses the command line of these scripts, which is why platform_start() rejects unsafe characters.
 */
bool is_batch_file(const std::wstring& p) {
    if (p.size() < 4) return false;
    const std::wstring_view ext(p.data() + p.size() - 4, 4);
    return ieq(ext, L".bat") || ieq(ext, L".cmd");
}

/**
 * @brief Builds the sorted UTF-16 environment block: base environment, plus overrides, minus unsets.
 * @param o Options with inherit_environment, unset_environment and environment.
 * @return The block: NUL-terminated entries followed by one extra NUL. Or InvalidArgument when a name or value is not valid UTF-8.
 * @par Algorithm
 * 1. Copy the parent's environment block when inherit_environment is set.
 * 2. Remove the entries whose name matches each unset name (case-insensitive).
 * 3. Replace or append each NAME=VALUE override.
 * 4. Sort ordinally, ignoring case, as the Windows environment block requires.
 * 5. Concatenate with NUL separators. An empty environment still yields a double NUL.
 */
Expected<std::vector<wchar_t>> build_environment(const Options& o) {
    std::vector<std::wstring> entries;
    if (o.inherit_environment) {
        if (LPWCH env = GetEnvironmentStringsW()) {
            for (const wchar_t* p = env; *p; p += std::wcslen(p) + 1) entries.emplace_back(p);
            FreeEnvironmentStringsW(env);
        }
    }
    auto matches = [](const std::wstring& e, const std::wstring& name) {
        return e.size() > name.size() && e[name.size()] == L'=' && ieq(std::wstring_view(e.data(), name.size()), name);
    };
    for (const auto& u : o.unset_environment) {
        auto name = to_wide(u, "Environment variable name");
        if (!name) return std::unexpected(name.error());
        std::erase_if(entries, [&](const std::wstring& e) { return matches(e, *name); });
    }
    for (const auto& kv : o.environment) {
        const auto eq = kv.find('=');
        auto name = to_wide(kv.substr(0, eq), "Environment variable name");
        auto value = to_wide(kv.substr(eq + 1), "Environment variable value");
        if (!name) return std::unexpected(name.error());
        if (!value) return std::unexpected(value.error());
        auto it = std::find_if(entries.begin(), entries.end(), [&](const std::wstring& e) { return matches(e, *name); });
        const std::wstring full = *name + L"=" + *value;
        if (it == entries.end()) entries.push_back(full); else *it = full;
    }
    std::sort(entries.begin(), entries.end(), [](const std::wstring& a, const std::wstring& b) {
        return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_LESS_THAN;
    });
    std::vector<wchar_t> block;
    for (const auto& e : entries) { block.insert(block.end(), e.begin(), e.end()); block.push_back(L'\0'); }
    if (block.empty()) block.push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

/**
 * @brief RAII holder for a PROC_THREAD_ATTRIBUTE_LIST.
 * @details The storage is a byte vector sized by InitializeProcThreadAttributeList. The list is deleted only when it was initialised.
 */
struct AttrList {
    /** @brief Backing store for the attribute list. */
    std::vector<char> storage;
    /** @brief Points into storage. */
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    /** @brief True once InitializeProcThreadAttributeList succeeded. */
    bool initialised = false;
    /** @brief Calls DeleteProcThreadAttributeList when the list was initialised. */
    ~AttrList() { if (initialised) DeleteProcThreadAttributeList(list); }
};

/**
 * @brief Converts a FILETIME to its 64-bit count of 100-nanosecond intervals.
 * @param ft Value filled by GetProcessTimes() or similar.
 * @return The count since 1601-01-01 UTC, or a duration when used for CPU times.
 */
std::uint64_t filetime_ticks(const FILETIME& ft) {
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

/**
 * @brief Collects CPU times and memory peaks of a process handle.
 * @param process Process handle with PROCESS_QUERY_INFORMATION rights (the handle from CreateProcessW has them).
 * @return The usage, or nullopt when either GetProcessTimes or GetProcessMemoryInfo fails. All-or-nothing, so a
 *         partial result is never reported as complete.
 * @note Describes the direct child only, as on POSIX (see Result::resources).
 */
std::optional<ResourceUsage> collect_usage(HANDLE process) {
    FILETIME creation{}, exit_time{}, kernel{}, user{};
    if (!GetProcessTimes(process, &creation, &exit_time, &kernel, &user)) return std::nullopt;
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof pmc;
    if (!GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof pmc)) return std::nullopt;
    ResourceUsage r{};
    // FILETIME counts 100 ns intervals; one microsecond is ten of them.
    r.user_cpu = std::chrono::microseconds(static_cast<std::int64_t>(filetime_ticks(user) / 10));
    r.system_cpu = std::chrono::microseconds(static_cast<std::int64_t>(filetime_ticks(kernel) / 10));
    r.peak_working_set_bytes = static_cast<std::uint64_t>(pmc.PeakWorkingSetSize);
    r.peak_committed_bytes = static_cast<std::uint64_t>(pmc.PeakPagefileUsage);   // peak commit charge
    return r;
}

/**
 * @brief Applies the Job Object settings of Options to a Job Object that is not yet assigned to a process.
 * @param job Job Object handle.
 * @param o   Options: kill_tree_on_exit and limits.
 * @param st  Receives a reason for each requested cap that could not be set.
 * @return false when the lifetime flag (KILL_ON_JOB_CLOSE) could not be applied. The caller must then drop the job,
 *         because a job without that flag could leak descendants. true otherwise, even if a cap failed.
 * @par Algorithm
 * 1. Set KILL_ON_JOB_CLOSE when kill_tree_on_exit, and JOB_OBJECT_LIMIT_JOB_MEMORY with the byte limit when a
 *    memory cap is requested, in one call.
 * 2. If that call fails, record the memory reason and retry with the lifetime flag alone.
 * 3. For a CPU cap, convert cores to a hard rate in 1/100 percent of the whole machine:
 *    rate = clamp(round(cores / ncpu * 10000), 1, 10000), where ncpu = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS).
 *    A cap of at least ncpu cores therefore reaches 10000 and does not limit anything.
 * @note The job-wide memory limit counts the committed memory of all processes in the job together.
 */
bool configure_job(HANDLE job, const Options& o, LimitsStatus& st) {
    const bool kill_flag = o.kill_tree_on_exit;
    const bool mem_requested = o.limits.memory_max_bytes.has_value();
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
    if (kill_flag) lim.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (mem_requested) {
        lim.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_JOB_MEMORY;
        lim.JobMemoryLimit = static_cast<SIZE_T>(*o.limits.memory_max_bytes);
    }
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim)) {
        const DWORD e = GetLastError();
        if (mem_requested)
            st.memory.reason = Error{ErrorCode::Unsupported, static_cast<int>(e), "Job memory limit: " + win_error_text(e)};
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION base{};
        if (kill_flag) base.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &base, sizeof base)) return false;
    }
    if (o.limits.cpu_cores) {
        JOBOBJECT_CPU_RATE_CONTROL_INFORMATION cpu{};
        cpu.ControlFlags = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
        const double ncpu = static_cast<double>(std::max<DWORD>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)));
        const double rate = std::clamp(std::round(*o.limits.cpu_cores / ncpu * 10000.0), 1.0, 10000.0);
        cpu.CpuRate = static_cast<DWORD>(rate);
        if (!SetInformationJobObject(job, JobObjectCpuRateControlInformation, &cpu, sizeof cpu)) {
            const DWORD e = GetLastError();
            st.cpu.reason = Error{ErrorCode::Unsupported, static_cast<int>(e), "Job CPU rate: " + win_error_text(e)};
        }
    }
    return true;
}

} // namespace

// ============================================================================================
// FileSink
// ============================================================================================
/** @brief Windows implementation of the file sink. */
namespace detail {

/**
 * @brief Opens the output file with CreateFileW.
 * @param path   UTF-8 path, converted to UTF-16.
 * @param append true: OPEN_ALWAYS, then seek to the end. false: CREATE_ALWAYS (truncate).
 * @return Empty on success. OutputFileFailed with GetLastError() as native_error otherwise.
 * @details Sharing is read, write and delete, so the file can be inspected or rotated while the child writes.
 */
Expected<void> FileSink::open(const std::string& path, bool append) {
    close();
    auto w = to_wide(path, "Output file path");
    if (!w) return std::unexpected(w.error());
    HANDLE h = CreateFileW(w->c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        return fail(ErrorCode::OutputFileFailed, static_cast<int>(e), "Cannot open '" + path + "': " + win_error_text(e));
    }
    if (append) {
        LARGE_INTEGER zero{};
        SetFilePointerEx(h, zero, nullptr, FILE_END);
    }
    handle_ = h;
    return {};
}
/** @brief True when a handle is held. */
bool FileSink::is_open() const noexcept { return handle_ != nullptr; }
/**
 * @brief Writes all of @p data.
 * @param data Bytes.
 * @return true when everything was written. false on a failed or zero-byte WriteFile.
 * @details Writes in chunks of at most 1 MiB (\f$ 2^{20} \f$ bytes).
 */
bool FileSink::write(std::string_view data) noexcept {
    while (!data.empty()) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(data.size(), 1u << 20));
        if (!WriteFile(static_cast<HANDLE>(handle_), data.data(), chunk, &written, nullptr) || written == 0) return false;
        data.remove_prefix(written);
    }
    return true;
}
/** @brief Closes the handle if open. */
void FileSink::close() noexcept {
    if (handle_) { CloseHandle(static_cast<HANDLE>(handle_)); handle_ = nullptr; }
}

} // namespace detail

// ============================================================================================
// Native state
// ============================================================================================

/**
 * @brief Windows platform state of one child.
 * @details Owned through Impl::native_. Holds the process and Job Object handles, the parent ends of the pipes,
 * the mutex that guards the stdin write handle, the three I/O threads, the stop flag and the completion latch.
 */
struct Process::Impl::Native {
    /**
     * @brief Process handle (waited on and queried), Job Object (empty when the tree is not owned),
     * and the parent read ends of stdout and stderr.
     */
    Handle process, job, out_r, err_r;
    std::mutex in_mu;           ///< Guards in_w (closed by the writer, cancelled by the monitor).
    /**
     * @brief Parent write end of the stdin pipe.
     * @details Guarded by in_mu. Closed by the writer at end of stream, or by platform_release().
     */
    Handle in_w;
    /** @brief Process id of the direct child. */
    DWORD pid = 0;
    /** @brief Reader threads for stdout and stderr, and the stdin writer. Joined by platform_drain() or the monitor. */
    std::thread out_t, err_t, in_t;
    /** @brief Set when the output must be abandoned. Readers then finish with what is already buffered. */
    std::atomic<bool> stop{false};
    /** @brief Counted down by each I/O thread on exit. */
    detail::Latch io_done;
};

namespace {

/**
 * @brief Body of a pipe reader thread (stdout or stderr).
 * @param self    Owning Impl.
 * @param n       Native block.
 * @param h       Read end of the pipe.
 * @param is_err true for the stderr reader.
 * @param latch   Latch that is counted down on exit.
 * @par Algorithm
 * 1. Register as a worker of @p self.
 * 2. While stop is clear: ReadFile into a 64 KiB buffer. Any error other than BROKEN_PIPE, OPERATION_ABORTED,
 *    HANDLE_EOF or NO_DATA is recorded as PipeFailed, and the loop ends. Bytes read go to consume().
 * 3. After a stop request, read what PeekNamedPipe reports as available.
 * 4. Count down the latch.
 * @note CancelIoEx() from platform_drain() makes a blocked ReadFile fail with OPERATION_ABORTED.
 */
void reader_main(Process::Impl& self, Process::Impl::Native& n, HANDLE h, bool is_err, detail::Latch& latch) {
    struct Done { detail::Latch& l; ~Done() { l.count_down(); } } done{latch};
    detail::tl_worker_owner = &self;
    std::vector<char> buf(64 * 1024);
    while (!n.stop.load()) {
        DWORD got = 0;
        if (!ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr)) {
            const DWORD e = GetLastError();
            if (e != ERROR_BROKEN_PIPE && e != ERROR_OPERATION_ABORTED && e != ERROR_HANDLE_EOF && e != ERROR_NO_DATA)
                self.note_error({ErrorCode::PipeFailed, static_cast<int>(e), "ReadFile: " + win_error_text(e)});
            break;
        }
        if (got) self.consume(std::string_view(buf.data(), got), is_err);
    }
    // Abandoned (stop) or finished: pick up whatever is still buffered in the pipe.
    DWORD avail = 0;
    while (n.stop.load() && PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
        DWORD got = 0;
        if (!ReadFile(h, buf.data(), std::min<DWORD>(avail, static_cast<DWORD>(buf.size())), &got, nullptr) || got == 0) break;
        self.consume(std::string_view(buf.data(), got), is_err);
    }
}

/**
 * @brief Body of the stdin writer thread.
 * @details Waits on the stdin queue, writes chunks of at most 64 KiB with WriteFile, and reports each write
 *          through StdinQueue::note_sent(). A failed or zero-byte write marks the queue shut. At end of stream
 *          the write handle is closed under in_mu, which gives the child EOF.
 * @par Algorithm
 * 1. Register as a worker of @p self.
 * 2. While not broken: wait_take() a chunk. Write it in pieces of at most 64 KiB.
 * 3. A failed or zero-byte write sets broken and ends the loop.
 * 4. If broken, shut the queue. Close in_w under in_mu.
 * 5. Count down io_done.
 */
void writer_main(Process::Impl& self, Process::Impl::Native& n) {
    struct Done { detail::Latch& l; ~Done() { l.count_down(); } } done{n.io_done};
    detail::tl_worker_owner = &self;
    std::string chunk;
    bool broken = false;
    while (!broken && self.stdin_queue.wait_take(chunk)) {
        std::size_t off = 0;
        while (off < chunk.size()) {
            DWORD w = 0;
            const DWORD len = static_cast<DWORD>(std::min<std::size_t>(chunk.size() - off, 64 * 1024));
            if (!WriteFile(n.in_w.get(), chunk.data() + off, len, &w, nullptr) || w == 0) { broken = true; break; }
            off += w;
            self.stdin_queue.note_sent(w);
        }
        chunk.clear();
    }
    if (broken) self.stdin_queue.shut();
    std::lock_guard<std::mutex> l(n.in_mu);
    n.in_w.reset();                       // child sees EOF
}

/**
 * @brief State passed to close_windows_proc() through EnumWindows().
 * @details pids lists the process ids of the tree. posted counts the WM_CLOSE messages actually posted.
 */
struct CloseCtx { const std::vector<DWORD>* pids; int posted; };
/**
 * @brief EnumWindows callback that posts WM_CLOSE to each top-level window owned by a process of the tree.
 * @param hwnd Window being enumerated.
 * @param lp   Pointer to a CloseCtx.
 * @return TRUE, so that the enumeration continues.
 * @note EnumWindows visits only top-level windows. Child and message-only windows are not affected.
 */
BOOL CALLBACK close_windows_proc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<CloseCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (std::find(ctx->pids->begin(), ctx->pids->end(), pid) != ctx->pids->end())
        if (PostMessageW(hwnd, WM_CLOSE, 0, 0)) ++ctx->posted;
    return TRUE;
}

} // namespace

// ============================================================================================
// Impl hooks
// ============================================================================================

/**
 * @brief Creates the child and starts its I/O threads (Windows).
 * @return Empty on success, with native_ set. On failure everything created here is released.
 * @par Algorithm
 * 1. Convert the executable, arguments and paths to UTF-16. Invalid UTF-8 gives InvalidArgument.
 *    Resolve the executable with find_executable().
 * 2. For .bat or .cmd targets, reject arguments that contain a double quote, percent sign, caret, ampersand,
 *    pipe, angle bracket, CR or LF.
 * 3. Build the command line with quote_arg(). Accept only \f$ |\mathit{command}| \le 32766 \f$ characters.
 * 4. Check that the working directory exists and is a directory. Failure is WorkingDirectoryFailed.
 * 5. When the environment is customised, build the UTF-16 block and add CREATE_UNICODE_ENVIRONMENT.
 * 6. Create the stdout pipe, the stderr pipe unless merged, and the stdin pipe when Pipe mode is used.
 *    Each is inheritable at creation, and the parent's ends are made non-inheritable. For Inherit mode,
 *    duplicate the parent's stdin. For Null mode, or when the duplicate fails, open NUL.
 * 7. Fill STARTUPINFOEXW with the three child handles. When close_inherited_handles is set, build a
 *    PROC_THREAD_ATTRIBUTE_HANDLE_LIST with exactly those handles, and add EXTENDED_STARTUPINFO_PRESENT.
 * 8. When a tree is wanted, create a Job Object. Set KILL_ON_JOB_CLOSE when kill_tree_on_exit is set.
 *    Failure is ProcessTreeFailed under Required. Otherwise the job is dropped.
 * 9. CreateProcessW with CREATE_SUSPENDED, CREATE_NO_WINDOW when create_no_window is set, and bInheritHandles TRUE.
 *    The handle list limits what is actually inherited.
 * 10. Close the parent's copies of the child's pipe ends, so that EOF can be observed.
 * 11. Assign the suspended process to the job. On failure: under Required, terminate the child, wait up to 5 s,
 *     and return ProcessTreeFailed. Otherwise drop the job.
 * 12. ResumeThread. On failure, terminate the child.
 * 13. Set pid_ and tree_managed_. Count io_done for each reader and the writer, then start the threads.
 *     If a thread cannot start, terminate the child, cancel the I/O, join the threads, and return SpawnFailed.
 * 14. Move the Native block into native_.
 * @par Complexity
 * O(A + E) for the conversions and the environment block, plus the process creation.
 * @note The child is created suspended and placed in the job before it runs, so no descendant can escape the tree.
 */
Expected<void> Process::Impl::platform_start() {
    const Options& o = options_;
    auto nat = std::make_unique<Native>();
    Native& n = *nat;

    // ---- resolve and convert everything first: nothing to clean up on early failure --------------
    auto exe_w = to_wide(executable_, "Executable path");
    if (!exe_w) return std::unexpected(exe_w.error());
    auto resolved = find_executable(*exe_w);
    if (!resolved) return std::unexpected(resolved.error());
    std::vector<std::wstring> args_w;
    for (const auto& a : arguments_) {
        auto w = to_wide(a, "Argument");
        if (!w) return std::unexpected(w.error());
        args_w.push_back(std::move(*w));
    }
    if (is_batch_file(*resolved)) {
        // cmd.exe re-parses the command line: refuse anything that could be interpreted as syntax.
        for (const auto& a : args_w)
            if (a.find_first_of(L"\"%^&|<>\r\n") != std::wstring::npos)
                return fail(ErrorCode::InvalidArgument, 0,
                            "Argument contains characters that cannot be passed safely to a .bat/.cmd file");
    }
    std::wstring command = quote_arg(*exe_w);
    for (const auto& a : args_w) { command += L' '; command += quote_arg(a); }
    if (command.size() >= 32767) return fail(ErrorCode::InvalidArgument, 0, "Command line is too long (limit 32766 characters)");
    std::vector<wchar_t> mutable_command(command.begin(), command.end());
    mutable_command.push_back(L'\0');

    std::wstring cwd;
    if (!o.working_directory.empty()) {
        auto w = to_wide(o.working_directory, "Working directory");
        if (!w) return std::unexpected(w.error());
        const DWORD attr = GetFileAttributesW(w->c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY))
            return fail(ErrorCode::WorkingDirectoryFailed, static_cast<int>(GetLastError()),
                        "Working directory '" + o.working_directory + "' is not an accessible directory");
        cwd = std::move(*w);
    }
    std::vector<wchar_t> env_block;
    const bool custom_env = !o.inherit_environment || !o.environment.empty() || !o.unset_environment.empty();
    if (custom_env) {
        auto b = build_environment(o);
        if (!b) return std::unexpected(b.error());
        env_block = std::move(*b);
    }

    // ---- pipes -----------------------------------------------------------------------------------
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    auto pipe_fail = [&](const char* what) {
        const DWORD e = GetLastError();
        return fail(ErrorCode::PipeFailed, static_cast<int>(e), std::string("Cannot create ") + what + " pipe: " + win_error_text(e));
    };
    Handle out_w, err_w, in_r;
    {
        HANDLE r = nullptr, w = nullptr;
        if (!CreatePipe(&r, &w, &sa, 64 * 1024)) return pipe_fail("stdout");
        n.out_r.reset(r); out_w.reset(w);
        if (!SetHandleInformation(n.out_r.get(), HANDLE_FLAG_INHERIT, 0)) return pipe_fail("stdout");
    }
    if (!o.merge_stderr_to_stdout) {
        HANDLE r = nullptr, w = nullptr;
        if (!CreatePipe(&r, &w, &sa, 64 * 1024)) return pipe_fail("stderr");
        n.err_r.reset(r); err_w.reset(w);
        if (!SetHandleInformation(n.err_r.get(), HANDLE_FLAG_INHERIT, 0)) return pipe_fail("stderr");
    }
    const StdinMode in_mode = wants_stdin_pipe() ? StdinMode::Pipe : o.stdin_mode;
    if (in_mode == StdinMode::Pipe) {
        HANDLE r = nullptr, w = nullptr;
        if (!CreatePipe(&r, &w, &sa, 64 * 1024)) return pipe_fail("stdin");
        in_r.reset(r); n.in_w.reset(w);
        if (!SetHandleInformation(n.in_w.get(), HANDLE_FLAG_INHERIT, 0)) return pipe_fail("stdin");
    } else if (in_mode == StdinMode::Inherit) {
        HANDLE cur = GetStdHandle(STD_INPUT_HANDLE), dup = nullptr;
        if (cur && cur != INVALID_HANDLE_VALUE &&
            DuplicateHandle(GetCurrentProcess(), cur, GetCurrentProcess(), &dup, 0, TRUE, DUPLICATE_SAME_ACCESS))
            in_r.reset(dup);
    }
    if (!in_r) {   // Null mode, or no usable parent stdin
        HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (nul == INVALID_HANDLE_VALUE) return pipe_fail("NUL");
        in_r.reset(nul);
    }
    HANDLE child_err = o.merge_stderr_to_stdout ? out_w.get() : err_w.get();

    // ---- startup info with an explicit inheritance list -------------------------------------------
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in_r.get();
    si.StartupInfo.hStdOutput = out_w.get();
    si.StartupInfo.hStdError = child_err;
    AttrList attrs;
    HANDLE inherit_list[3];
    DWORD inherit_count = 0;
    DWORD flags = CREATE_SUSPENDED | (o.create_no_window ? CREATE_NO_WINDOW : 0) | (custom_env ? CREATE_UNICODE_ENVIRONMENT : 0);
    if (o.close_inherited_handles) {
        inherit_list[inherit_count++] = in_r.get();
        inherit_list[inherit_count++] = out_w.get();
        if (child_err != out_w.get()) inherit_list[inherit_count++] = child_err;
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        attrs.storage.resize(size);
        attrs.list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.storage.data());
        if (!InitializeProcThreadAttributeList(attrs.list, 1, 0, &size)) {
            const DWORD e = GetLastError();
            return fail(ErrorCode::SpawnFailed, static_cast<int>(e), "InitializeProcThreadAttributeList: " + win_error_text(e));
        }
        attrs.initialised = true;
        if (!UpdateProcThreadAttribute(attrs.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit_list,
                                       inherit_count * sizeof(HANDLE), nullptr, nullptr)) {
            const DWORD e = GetLastError();
            return fail(ErrorCode::SpawnFailed, static_cast<int>(e), "UpdateProcThreadAttribute: " + win_error_text(e));
        }
        si.lpAttributeList = attrs.list;
        flags |= EXTENDED_STARTUPINFO_PRESENT;
    }

    // ---- job object (created before the process so a failure costs nothing) -----------------------
    const bool want_tree = o.tree_policy != TreePolicy::None;
    if (want_tree) {
        HANDLE j = CreateJobObjectW(nullptr, nullptr);
        if (j) {
            n.job.reset(j);
            if (!configure_job(n.job.get(), o, limits_)) n.job.reset();
        }
        if (!n.job && o.tree_policy == TreePolicy::Required) {
            const DWORD e = GetLastError();
            return fail(ErrorCode::ProcessTreeFailed, static_cast<int>(e), "Cannot create Job Object: " + win_error_text(e));
        }
    }

    // ---- launch ---------------------------------------------------------------------------------------
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(resolved->c_str(), mutable_command.data(), nullptr, nullptr, TRUE, flags,
                                   custom_env ? env_block.data() : nullptr, cwd.empty() ? nullptr : cwd.c_str(),
                                   &si.StartupInfo, &pi);
    const DWORD launch_error = GetLastError();
    out_w.reset(); err_w.reset(); in_r.reset();      // child owns its ends now
    if (!ok)
        return fail(classify(launch_error), static_cast<int>(launch_error),
                    "Cannot execute '" + executable_ + "': " + win_error_text(launch_error));
    n.process.reset(pi.hProcess);
    Handle main_thread(pi.hThread);
    n.pid = pi.dwProcessId;

    auto abort_child = [&](ErrorCode code, DWORD e, const std::string& msg) {
        TerminateProcess(n.process.get(), 1);
        WaitForSingleObject(n.process.get(), 5000);
        return fail(code, static_cast<int>(e), msg);
    };
    bool tree = false;
    if (n.job) {
        if (AssignProcessToJobObject(n.job.get(), n.process.get())) tree = true;
        else {
            const DWORD e = GetLastError();
            if (o.tree_policy == TreePolicy::Required)
                return abort_child(ErrorCode::ProcessTreeFailed, e, "Cannot assign process to Job Object: " + win_error_text(e));
            n.job.reset();   // degrade to direct-child control (e.g. Windows 7 nested-job restrictions)
        }
    }
    // Limits are confirmed only now: the caps act on the job, and the child is in it.
    for (LimitResult* lr : {&limits_.memory, &limits_.cpu}) {
        if (!lr->requested || lr->reason) continue;
        if (tree) lr->enforced = true;
        else lr->reason = Error{ErrorCode::Unsupported, 0,
                                o.tree_policy == TreePolicy::None
                                    ? "resource limits need a managed tree (TreePolicy::BestEffort or Required)"
                                    : "child could not be placed in a Job Object"};
    }
    if (ResumeThread(main_thread.get()) == static_cast<DWORD>(-1)) {
        const DWORD e = GetLastError();
        return abort_child(ErrorCode::SpawnFailed, e, "ResumeThread: " + win_error_text(e));
    }

    pid_ = static_cast<long long>(n.pid);
    tree_managed_ = tree;
    {
        FILETIME creation{}, exit_time{}, kernel{}, user{};
        if (GetProcessTimes(n.process.get(), &creation, &exit_time, &kernel, &user))
            identity_ = ProcessIdentity{static_cast<long long>(n.pid), filetime_ticks(creation)};
    }

    try {
        n.io_done.add(1 + (o.merge_stderr_to_stdout ? 0 : 1) + (n.in_w ? 1 : 0));
        n.out_t = std::thread([this, &n] { reader_main(*this, n, n.out_r.get(), false, n.io_done); });
        if (n.err_r) n.err_t = std::thread([this, &n] { reader_main(*this, n, n.err_r.get(), true, n.io_done); });
        if (n.in_w) n.in_t = std::thread([this, &n] { writer_main(*this, n); });
    } catch (const std::exception& ex) {
        n.stop = true;
        if (n.job) TerminateJobObject(n.job.get(), 1); else TerminateProcess(n.process.get(), 1);
        WaitForSingleObject(n.process.get(), 5000);
        CancelIoEx(n.out_r.get(), nullptr);
        if (n.err_r) CancelIoEx(n.err_r.get(), nullptr);
        for (std::thread* t : {&n.out_t, &n.err_t, &n.in_t}) if (t->joinable()) t->join();
        return fail(ErrorCode::SpawnFailed, 0, std::string("Cannot create I/O thread: ") + ex.what());
    }
    native_ = nat.release();
    return {};
}

/**
 * @brief Blocks until the process object is signalled, which means the process has exited.
 * @details WaitForSingleObject(process, INFINITE). Does not reap: the exit code stays available through the handle.
 */
void Process::Impl::platform_wait_exit() {
    WaitForSingleObject(native_->process.get(), INFINITE);
}

/**
 * @brief Posts WM_CLOSE to the top-level windows of the tree: the Windows graceful stop.
 * @return true when at least one WM_CLOSE was posted. false when no window exists; the caller then escalates at once.
 * @par Algorithm
 * 1. Collect the process ids. With a job, JobObjectBasicProcessIdList is queried (ERROR_MORE_DATA is accepted).
 *    Without a job, only the direct child's pid is used.
 * 2. EnumWindows with close_windows_proc(): PostMessageW(WM_CLOSE) to each top-level window whose owner pid is in the list.
 * @note A console program without a window has no graceful path and is killed at once by the caller.
 * @warning The query buffer holds 512 process ids. A larger tree is only partly covered.
 */
bool Process::Impl::platform_terminate_locked() {
    Native& n = *native_;
    std::vector<DWORD> pids{n.pid};
    if (n.job) {
        std::vector<char> buf(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + 511 * sizeof(ULONG_PTR));
        auto* list = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(buf.data());
        if (QueryInformationJobObject(n.job.get(), JobObjectBasicProcessIdList, list, static_cast<DWORD>(buf.size()), nullptr) ||
            GetLastError() == ERROR_MORE_DATA) {
            pids.clear();
            for (DWORD i = 0; i < list->NumberOfProcessIdsInList; ++i) pids.push_back(static_cast<DWORD>(list->ProcessIdList[i]));
        }
    }
    CloseCtx ctx{&pids, 0};
    EnumWindows(close_windows_proc, reinterpret_cast<LPARAM>(&ctx));
    // Console/windowless programs have no portable graceful signal: report "not possible" so the
    // caller escalates immediately instead of idling for the whole grace period.
    return ctx.posted > 0;
}

/**
 * @brief Forceful termination (Windows).
 * @details TerminateJobObject(job, 1) when the tree is owned, otherwise TerminateProcess(process, 1). The exit code is 1.
 *          ERROR_ACCESS_DENIED, which means the process is already exiting, is not recorded as an error.
 */
void Process::Impl::platform_kill_locked() {
    Native& n = *native_;
    // Only a live direct child makes this a forced kill of the request. The tree sweep after an exit must not.
    const bool alive = WaitForSingleObject(n.process.get(), 0) == WAIT_TIMEOUT;
    const BOOL ok = n.job ? TerminateJobObject(n.job.get(), 1) : TerminateProcess(n.process.get(), 1);
    if (ok && alive) forced_kill_ = true;
    if (!ok) {
        const DWORD e = GetLastError();
        if (e != ERROR_ACCESS_DENIED)    // access denied == already exiting
            note_error({ErrorCode::SpawnFailed, static_cast<int>(e), "Terminate: " + win_error_text(e)});
    }
}

/**
 * @brief Reads the exit code with GetExitCodeProcess (Windows).
 * @return Kind::Exited with the code. Kind::Unknown, plus a WaitFailed error, when the call fails.
 * @details Crash codes such as 0xC0000005 are NTSTATUS values. They appear as negative int values in code.
 *          Windows never produces Kind::Signaled.
 */
ExitStatus Process::Impl::platform_reap_locked() {
    ExitStatus es;
    DWORD code = 0;
    if (GetExitCodeProcess(native_->process.get(), &code)) {
        es.kind = ExitStatus::Kind::Exited;
        es.code = static_cast<int>(code);    // NTSTATUS crash codes (0xC0000005 ...) appear as negative ints
    } else {
        const DWORD e = GetLastError();
        note_error({ErrorCode::WaitFailed, static_cast<int>(e), "GetExitCodeProcess: " + win_error_text(e)});
    }
    // A forced kill of a live child always ends with code 1. Any other code is not reported as a kill.
    es.killed_by_request = forced_kill_ && es.kind == ExitStatus::Kind::Exited && es.code == 1;
    resources_ = collect_usage(native_->process.get());
    // Tree peak: only with a Job Object (the tree is owned) and only when the caller asked for it.
    // PeakJobMemoryUsed is the largest committed memory of all processes in the job at one time, in bytes.
    if (resources_ && options_.measure_tree_memory && native_->job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        if (QueryInformationJobObject(native_->job.get(), JobObjectExtendedLimitInformation, &info, sizeof info, nullptr))
            resources_->tree_peak_memory_bytes = static_cast<std::uint64_t>(info.PeakJobMemoryUsed);
    }
    return es;
}

/**
 * @brief Waits up to @p timeout for the I/O threads, then cancels their blocked I/O and joins them.
 * @param timeout Time allowed for the threads to finish on their own.
 * @return true when all threads finished in time (output complete). false when they had to be stopped.
 * @par Algorithm
 * 1. Wait on io_done for timeout. If it completes, skip to step 4.
 * 2. Set stop.
 * 3. Up to 100 times: CancelIoEx on the stdout read end, the stderr read end and the stdin write end,
 *    then wait 50 ms on io_done. This repeats because a cancel can race with a read that has not started yet.
 * 4. Join the threads that are joinable.
 * @par Complexity
 * \f$ 100 \times 50\,\text{ms} = 5\,\text{s} \f$ of waiting in step 3, plus the joins.
 * @note Pipe handles are synchronous. CancelIoEx() works on them and makes the blocked calls fail.
 */
bool Process::Impl::platform_drain(std::chrono::milliseconds timeout) {
    if (!native_) return true;
    Native& n = *native_;
    bool clean = n.io_done.wait_for(timeout);
    if (!clean) {
        n.stop.store(true);
        for (int i = 0; i < 100; ++i) {      // repeat: a cancel can race with a read that has not started yet
            CancelIoEx(n.out_r.get(), nullptr);
            if (n.err_r) CancelIoEx(n.err_r.get(), nullptr);
            {
                std::lock_guard<std::mutex> l(n.in_mu);
                if (n.in_w) CancelIoEx(n.in_w.get(), nullptr);
            }
            if (n.io_done.wait_for(std::chrono::milliseconds(50))) break;
        }
    }
    for (std::thread* t : {&n.out_t, &n.err_t, &n.in_t}) if (t->joinable()) t->join();
    return clean;
}

/**
 * @brief Reports whether a pid still names the process that was recorded (Windows).
 * @param id Identity recorded at spawn: pid and creation time as a FILETIME tick count.
 * @return Gone when the pid does not exist or the process has exited (even if not yet reaped). Reused when the pid
 *         exists with another creation time. Alive when both match. Unknown when the process cannot be opened for
 *         querying, or when its times cannot be read.
 * @par Algorithm
 * 1. OpenProcess with PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE. ERROR_INVALID_PARAMETER means no such pid.
 * 2. WaitForSingleObject(h, 0): signalled means exited.
 * 3. GetProcessTimes and compare the creation time with id.start_time.
 * @note Read-only: nothing is signalled and nothing is waited for.
 */
AttachState detail::platform_probe_identity(const ProcessIdentity& id) {
    if (id.pid <= 0 || id.start_time == 0) return AttachState::Unknown;
    Handle h(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, static_cast<DWORD>(id.pid)));
    if (!h) return GetLastError() == ERROR_INVALID_PARAMETER ? AttachState::Gone : AttachState::Unknown;
    if (WaitForSingleObject(h.get(), 0) == WAIT_OBJECT_0) return AttachState::Gone;
    FILETIME creation{}, exit_time{}, kernel{}, user{};
    if (!GetProcessTimes(h.get(), &creation, &exit_time, &kernel, &user)) return AttachState::Unknown;
    return filetime_ticks(creation) == id.start_time ? AttachState::Alive : AttachState::Reused;
}

/** @brief No-op on Windows: the writer thread waits on the stdin queue directly. */
void Process::Impl::platform_wake_stdin() {}   // the writer thread waits on the queue itself

/**
 * @brief Closes the process, Job Object and pipe handles. Idempotent.
 * @details Returns without action while any I/O thread is joinable; the monitor calls it again after the join.
 *          Closing the last handle of a Job Object that has KILL_ON_JOB_CLOSE terminates the remaining descendants.
 *          This is the final safety net when kill_tree_on_exit is set.
 */
void Process::Impl::platform_release() {
    if (!native_) return;
    Native& n = *native_;
    if (n.out_t.joinable() || n.err_t.joinable() || n.in_t.joinable()) return;   // monitor releases after joining
    n.out_r.reset();
    n.err_r.reset();
    {
        std::lock_guard<std::mutex> l(n.in_mu);
        n.in_w.reset();
    }
    n.process.reset();
    n.job.reset();                       // KILL_ON_JOB_CLOSE (if enabled) sweeps leftover descendants
}

/**
 * @brief Deletes the Native block and sets native_ to nullptr.
 * @pre No I/O thread is running.
 */
void Process::Impl::platform_destroy_native() {
    delete native_;
    native_ = nullptr;
}

namespace detail {

/**
 * @brief Windows back-end of Process::start_detached().
 * @param executable Program as given by the caller.
 * @param arguments Arguments after the program name.
 * @param options Working directory, environment and output files.
 * @return The identity (pid and creation time), or an Error. On error no process is left running.
 * @par Algorithm
 * 1. Convert and check everything, with the same rules as Process::Impl::platform_start(): explicit executable
 *    resolution, command-line quoting, the .bat/.cmd character check, and the working directory check.
 * 2. Open the output files for append (or NUL), and NUL for stdin. Each handle is inheritable and has its own
 *    descriptor, so the explicit handle list never holds a duplicate.
 * 3. CreateProcessW with DETACHED_PROCESS and CREATE_NEW_PROCESS_GROUP, and the explicit handle list. No Job Object
 *    is created: nothing ties the child's lifetime to the caller.
 * 4. The identity is (pid, creation time), read from the process handle. The creation time does not change, so
 *    unlike POSIX no gate is needed to keep the identity stable before the program runs.
 * @note A caller whose own Job Object forbids breakaway keeps the child inside that job, which then ends with it.
 */
Expected<ProcessIdentity> platform_start_detached(const std::string& executable,
                                                  const std::vector<std::string>& arguments,
                                                  const DetachOptions& options) {
    // Same rule as the POSIX back-end: an empty or NUL-containing executable is InvalidArgument.
    if (executable.empty() || executable.find('\0') != std::string::npos)
        return fail(ErrorCode::InvalidArgument, 0, "start_detached: empty or invalid executable name");
    // ---- resolve and convert, as Process::Impl::platform_start() does ---------------------------
    auto exe_w = to_wide(executable, "Executable path");
    if (!exe_w) return std::unexpected(exe_w.error());
    auto resolved = find_executable(*exe_w);
    if (!resolved) return std::unexpected(resolved.error());
    std::vector<std::wstring> args_w;
    for (const auto& a : arguments) {
        auto w = to_wide(a, "Argument");
        if (!w) return std::unexpected(w.error());
        args_w.push_back(std::move(*w));
    }
    if (is_batch_file(*resolved)) {
        for (const auto& a : args_w)
            if (a.find_first_of(L"\"%^&|<>\r\n") != std::wstring::npos)
                return fail(ErrorCode::InvalidArgument, 0,
                            "Argument contains characters that cannot be passed safely to a .bat/.cmd file");
    }
    std::wstring command = quote_arg(*exe_w);
    for (const auto& a : args_w) { command += L' '; command += quote_arg(a); }
    if (command.size() >= 32767) return fail(ErrorCode::InvalidArgument, 0, "Command line is too long (limit 32766 characters)");
    std::vector<wchar_t> mutable_command(command.begin(), command.end());
    mutable_command.push_back(L'\0');

    std::wstring cwd;
    if (!options.working_directory.empty()) {
        auto w = to_wide(options.working_directory, "Working directory");
        if (!w) return std::unexpected(w.error());
        const DWORD attr = GetFileAttributesW(w->c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY))
            return fail(ErrorCode::WorkingDirectoryFailed, static_cast<int>(GetLastError()),
                        "Working directory '" + options.working_directory + "' is not an accessible directory");
        cwd = std::move(*w);
    }
    Options env_opts;
    env_opts.inherit_environment = options.inherit_environment;
    env_opts.environment = options.environment;
    env_opts.unset_environment = options.unset_environment;
    auto env_built = build_environment(env_opts);
    if (!env_built) return std::unexpected(env_built.error());
    std::vector<wchar_t> env_block = std::move(*env_built);
    const bool custom_env = !options.inherit_environment || !options.environment.empty() ||
                            !options.unset_environment.empty();

    // ---- handles: stdin NUL, stdout and stderr files (or NUL), each inheritable with its own descriptor -
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    auto open_nul = [&](DWORD access, Handle& h) {
        HANDLE raw = CreateFileW(L"NUL", access, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (raw == INVALID_HANDLE_VALUE) return false;
        h.reset(raw);
        return true;
    };
    auto open_output = [&](const std::string& file, Handle& h) -> Expected<void> {
        if (file.empty()) {
            if (!open_nul(GENERIC_WRITE, h)) {
                const DWORD e = GetLastError();
                return fail(ErrorCode::OutputFileFailed, static_cast<int>(e), "NUL: " + win_error_text(e));
            }
            return {};
        }
        auto w = to_wide(file, "Output file");
        if (!w) return std::unexpected(w.error());
        // FILE_APPEND_DATA without GENERIC_WRITE: every write goes to the end, as the POSIX path does with O_APPEND.
        HANDLE raw = CreateFileW(w->c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (raw == INVALID_HANDLE_VALUE) {
            const DWORD e = GetLastError();
            return fail(ErrorCode::OutputFileFailed, static_cast<int>(e), "Output file '" + file + "': " + win_error_text(e));
        }
        h.reset(raw);
        return {};
    };
    Handle in_h, out_h, err_h;
    if (!open_nul(GENERIC_READ, in_h)) {
        const DWORD e = GetLastError();
        return fail(ErrorCode::PipeFailed, static_cast<int>(e), "NUL for stdin: " + win_error_text(e));
    }
    if (auto r = open_output(options.stdout_file, out_h); !r) return std::unexpected(r.error());
    if (auto r = open_output(options.stderr_file, err_h); !r) return std::unexpected(r.error());

    // ---- startup info with an explicit inheritance list, so nothing else leaks into the child ----
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in_h.get();
    si.StartupInfo.hStdOutput = out_h.get();
    si.StartupInfo.hStdError = err_h.get();
    HANDLE inherit_list[3] = {in_h.get(), out_h.get(), err_h.get()};
    AttrList attrs;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    attrs.storage.resize(size);
    attrs.list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.storage.data());
    if (!InitializeProcThreadAttributeList(attrs.list, 1, 0, &size)) {
        const DWORD e = GetLastError();
        return fail(ErrorCode::SpawnFailed, static_cast<int>(e), "InitializeProcThreadAttributeList: " + win_error_text(e));
    }
    attrs.initialised = true;
    if (!UpdateProcThreadAttribute(attrs.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit_list, sizeof inherit_list,
                                   nullptr, nullptr)) {
        const DWORD e = GetLastError();
        return fail(ErrorCode::SpawnFailed, static_cast<int>(e), "UpdateProcThreadAttribute: " + win_error_text(e));
    }
    si.lpAttributeList = attrs.list;

    // ---- launch ----------------------------------------------------------------------------------------
    DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | EXTENDED_STARTUPINFO_PRESENT |
                  (custom_env ? CREATE_UNICODE_ENVIRONMENT : 0);
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(resolved->c_str(), mutable_command.data(), nullptr, nullptr, TRUE, flags,
                                   custom_env ? env_block.data() : nullptr, cwd.empty() ? nullptr : cwd.c_str(),
                                   &si.StartupInfo, &pi);
    const DWORD launch_error = GetLastError();
    if (!ok)
        return fail(classify(launch_error), static_cast<int>(launch_error),
                    "Cannot execute '" + executable + "': " + win_error_text(launch_error));
    Handle process(pi.hProcess);
    Handle thread(pi.hThread);

    FILETIME creation{}, exit_time{}, kernel{}, user{};
    if (!GetProcessTimes(process.get(), &creation, &exit_time, &kernel, &user)) {
        const DWORD e = GetLastError();
        TerminateProcess(process.get(), 1);
        return fail(ErrorCode::WaitFailed, static_cast<int>(e), "GetProcessTimes: " + win_error_text(e));
    }
    return ProcessIdentity{static_cast<long long>(pi.dwProcessId), filetime_ticks(creation)};
}

} // namespace detail

} // namespace TK4CPP::Process

#endif // _WIN32
