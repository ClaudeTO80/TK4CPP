/**
 * @file detach_gate_test.cpp
 * @brief Regression test for the launch gate of Process::start_detached() on POSIX.
 * @details The launch gate is a pipe the caller writes one go byte into after it has read the child's
 *          identity. If the caller dies before writing that byte, the child must see end-of-file and exit.
 *          Before the fix, the grandchild kept the gate's write end open and waited forever, ignoring
 *          SIGTERM. The window between the fork and the go byte is not reachable through the public API,
 *          so the test races it: a single-threaded parent forks a caller that runs start_detached(), kills
 *          it with SIGKILL at a varying delay, and then counts the grandchildren that are still alive and
 *          still before exec. Those are identified by a unique token in their argument vector, which the
 *          grandchild inherits from the caller until it calls execve().
 *
 *          The test is probabilistic in its trigger but deterministic in its verdict: a regression leaves
 *          stuck processes behind in most rounds, and the fixed code leaves none.
 *
 * Usage: process_detach_gate_test   (no arguments; the program re-executes itself with a token)
 *
 * @note Linux only: the scan reads /proc. The test is not built on other platforms.
 */
#include "TK4CPP/Process.hpp"

#include <cerrno>
#include <chrono>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

/** @brief Argument prefix of the test process; the caller and its grandchildren inherit it until exec. */
constexpr const char* kScanArg = "--gate-scan=";
/** @brief Argument prefix of the healthy detached child, which runs the sleep mode after a successful exec. */
constexpr const char* kSleepArg = "--gate-sleep=";
/** @brief Number of kill races. Each round forks a new caller. */
constexpr int kRounds = 200;

/**
 * @brief Absolute path of the running executable.
 * @return The resolved path of /proc/self/exe, or an empty string on failure.
 */
std::string self_path() {
    char buf[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return {};
    buf[n] = '\0';
    return buf;
}

/**
 * @brief Tells whether the command line of a process contains a needle.
 * @param pid Process to inspect.
 * @param needle Text to search for, matched against the arguments joined by spaces.
 * @return true when the needle occurs in the command line, false otherwise or when /proc is unreadable.
 */
bool cmdline_contains(pid_t pid, const std::string& needle) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
    if (!in) return false;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    for (char& c : raw) if (c == '\0') c = ' ';
    return raw.find(needle) != std::string::npos;
}

/**
 * @brief Lists the processes whose command line contains a needle, except this process.
 * @param needle Text to search for.
 * @return The matching pids. Zombies have an empty command line and never match.
 */
std::vector<pid_t> find_pids(const std::string& needle) {
    std::vector<pid_t> out;
    DIR* dir = opendir("/proc");
    if (!dir) return out;
    while (const dirent* entry = readdir(dir)) {
        if (entry->d_name[0] < '1' || entry->d_name[0] > '9') continue;
        const pid_t pid = static_cast<pid_t>(std::strtol(entry->d_name, nullptr, 10));
        if (pid == getpid()) continue;
        if (cmdline_contains(pid, needle)) out.push_back(pid);
    }
    closedir(dir);
    return out;
}

/**
 * @brief Sends SIGKILL to every process whose command line contains a needle.
 * @param needle Text identifying the processes.
 * @return The number of processes signalled.
 */
std::size_t kill_all(const std::string& needle) {
    const auto pids = find_pids(needle);
    for (const pid_t pid : pids) kill(pid, SIGKILL);
    return pids.size();
}

/**
 * @brief Runs the kill races and reports the result.
 * @param self Absolute path of this executable, used as the detached program.
 * @param token Unique token that separates this run from other runs on the same machine.
 * @return 0 when no stuck grandchild was found and the scan saw a healthy child; 1 otherwise; 2 on a system error.
 * @par Algorithm
 * 1. Fork a caller per round. The caller calls start_detached() on this executable in sleep mode.
 * 2. The parent waits a varying delay (0 to 399 microseconds) and sends SIGKILL to the caller.
 * 3. After a grace period, count the processes that still carry the scan token. Those are grandchildren
 *    blocked before exec, which is the defect.
 * 4. Control: one start_detached() from the parent must produce a healthy child that the scan can see,
 *    which proves the scan works.
 * 5. Kill every leftover process, so the test leaves nothing behind.
 */
int run_races(const std::string& self, const std::string& token) {
    const std::string scan_needle = std::string(kScanArg) + token;
    const std::string sleep_needle = std::string(kSleepArg) + token;
    std::vector<std::string> sleep_args{sleep_needle};

    for (int i = 0; i < kRounds; ++i) {
        const pid_t caller = fork();
        if (caller < 0) {
            std::perror("fork");
            return 2;
        }
        if (caller == 0) {
            // The parent never starts a thread, so this fork is safe even though start_detached() allocates.
            (void)TK4CPP::Process::Process::start_detached(self, sleep_args, TK4CPP::Process::DetachOptions{});
            _exit(0);
        }
        std::this_thread::sleep_for(std::chrono::microseconds((i * 37) % 400));
        kill(caller, SIGKILL);
        int status = 0;
        while (waitpid(caller, &status, 0) < 0 && errno == EINTR) {}
    }

    // Grace period: a fixed child exits within milliseconds of the caller's death.
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    const std::size_t stuck = kill_all(scan_needle);

    // Control: a normal launch must leave a healthy child that the scan can see.
    auto control = TK4CPP::Process::Process::start_detached(self, sleep_args, TK4CPP::Process::DetachOptions{});
    bool control_seen = false;
    if (control.has_value()) {
        for (int i = 0; i < 100 && !control_seen; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            control_seen = !find_pids(sleep_needle).empty();
        }
    }
    const std::size_t healthy = kill_all(sleep_needle);

    std::printf("rounds=%d stuck_before_exec=%zu control_launch=%s control_seen=%s healthy_killed=%zu\n",
                kRounds, stuck, control.has_value() ? "ok" : "failed", control_seen ? "yes" : "no", healthy);
    if (!control.has_value() || !control_seen) {
        std::printf("FAIL: the scan cannot see a healthy detached child; the result is not trustworthy\n");
        return 2;
    }
    if (stuck != 0) {
        std::printf("FAIL: %zu grandchild(ren) stayed blocked before exec after the caller was killed\n", stuck);
        return 1;
    }
    std::printf("PASS\n");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    // Detached child: exec happened, so the gate was released. Sleep until the test kills it.
    if (argc >= 2 && std::strncmp(argv[1], kSleepArg, std::strlen(kSleepArg)) == 0) {
        std::this_thread::sleep_for(std::chrono::seconds(60));
        return 0;
    }

    const std::string self = self_path();
    if (self.empty()) {
        std::fprintf(stderr, "cannot resolve /proc/self/exe\n");
        return 2;
    }

    // The scan needs the token in this process's own argument vector, so re-execute once with it.
    if (argc < 2 || std::strncmp(argv[1], kScanArg, std::strlen(kScanArg)) != 0) {
        const std::string token = std::to_string(getpid()) + "-" + std::to_string(std::time(nullptr));
        const std::string arg = std::string(kScanArg) + token;
        char* const args[] = {const_cast<char*>(self.c_str()), const_cast<char*>(arg.c_str()), nullptr};
        execv(self.c_str(), args);
        std::perror("execv");
        return 2;
    }

    const std::string token = std::string(argv[1]).substr(std::strlen(kScanArg));
    return run_races(self, token);
}
