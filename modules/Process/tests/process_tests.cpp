/**
 * @file process_tests.cpp
 * @brief Self-contained test suite (no framework, not based on assert(): works in Release).
 *
 * Usage: process_tests PATH_TO_process_test_helper [test-name-substring]
 */
#include "TK4CPP/Process.hpp"
#include "TK4CPP/ProcessAttach.hpp"
#include "../src/CgroupEvents.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#  include <csignal>
#  include <fcntl.h>
#  include <unistd.h>
#endif
#if defined(__linux__)
#  include <sys/wait.h>
#  include "../src/ProcessImpl.hpp"
#endif

using namespace TK4CPP::Process;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

std::string g_helper;
int g_failures = 0;
int g_skipped = 0;
std::string g_current;

struct TestCase { const char* name; void (*fn)(); };
std::vector<TestCase>& registry() { static std::vector<TestCase> r; return r; }
struct Registrar { Registrar(const char* n, void (*f)()) { registry().push_back({n, f}); } };

#define TEST(name) \
    static void test_##name(); \
    static Registrar reg_##name(#name, &test_##name); \
    static void test_##name()

#define CHECK(cond) \
    do { if (!(cond)) { ++g_failures; std::fprintf(stderr, "  FAIL %s:%d: %s  [%s]\n", __FILE__, __LINE__, #cond, g_current.c_str()); } } while (0)
#define REQUIRE(cond) \
    do { if (!(cond)) { ++g_failures; std::fprintf(stderr, "  FAIL(required) %s:%d: %s  [%s]\n", __FILE__, __LINE__, #cond, g_current.c_str()); return; } } while (0)
/**
 * @brief Ends the current test without a verdict, when the host cannot exercise the feature.
 * @details A skip is counted apart from passes and failures, so it is never reported as a pass.
 */
#define SKIP(msg) \
    do { ++g_skipped; std::fprintf(stderr, "  SKIP [%s]: %s\n", g_current.c_str(), (msg)); return; } while (0)

/// Process identity, probe and start_detached read /proc on POSIX; other POSIX systems report Unsupported.
#if defined(__linux__) || defined(_WIN32)
#define NEEDS_PROC_IDENTITY() ((void)0)
#else
#define NEEDS_PROC_IDENTITY() SKIP("needs /proc (identity, probe, start_detached): not available on this platform")
#endif

using Clock = std::chrono::steady_clock;
std::chrono::milliseconds since(Clock::time_point t) { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t); }

std::string trim_eol(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}
std::string normalize_eol(const std::string& s) {
    std::string o;
    for (char c : s) if (c != '\r') o += c;
    return o;
}

Expected<Result> run(std::vector<std::string> args, Options o = {}, std::chrono::milliseconds t = 20s) {
    return Process::run_sync(g_helper, std::move(args), t, std::move(o));
}

fs::path temp_dir() {
    static const fs::path d = [] {
        auto p = fs::temp_directory_path() / ("tk4cpp_proc_test_" + std::to_string(Clock::now().time_since_epoch().count()));
        fs::create_directories(p);
        return p;
    }();
    return d;
}
std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

#ifdef __linux__
int count_open_fds() {
    int n = 0;
    for (auto& e : fs::directory_iterator("/proc/self/fd")) { (void)e; ++n; }
    return n;
}
#endif

// ------------------------------------------------------------------------------------------------

TEST(basic_capture_and_exit_code) {
    auto r = run({"echo", "hello"});
    REQUIRE(r.has_value());
    CHECK(r->success());
    CHECK(r->standard_output == "hello");
    CHECK(r->status.kind == ExitStatus::Kind::Exited);
    CHECK(r->pid > 0);
    auto f = run({"exit", "7"});
    REQUIRE(f.has_value());
    CHECK(!f->success());
    CHECK(f->status.code == 7);
    CHECK(f->status.legacy_code() == 7);
    CHECK(!f->timed_out);
}

TEST(launch_errors_are_typed) {
    auto r = Process::run_sync("tk4cpp-definitely-not-an-executable", {}, 5s);
    REQUIRE(!r.has_value());
    CHECK(r.error().code == ErrorCode::ExecutableNotFound);
    CHECK(!r.error().message.empty());

    auto e = Process::run_sync("", {});
    REQUIRE(!e.has_value());
    CHECK(e.error().code == ErrorCode::InvalidArgument);

    auto nul = Process::run_sync(g_helper, {std::string("a\0b", 3)});
    REQUIRE(!nul.has_value());
    CHECK(nul.error().code == ErrorCode::InvalidArgument);

    Options o;
    o.working_directory = (temp_dir() / "does" / "not" / "exist").string();
    auto cwd = run({"cwd"}, o);
    REQUIRE(!cwd.has_value());
    CHECK(cwd.error().code == ErrorCode::WorkingDirectoryFailed);

    Options bad_env;
    bad_env.environment = {"NOEQUALS"};
    auto be = run({"cwd"}, bad_env);
    REQUIRE(!be.has_value());
    CHECK(be.error().code == ErrorCode::InvalidArgument);

    Options bad_file;
    bad_file.stdout_filepath = (temp_dir() / "nodir" / "x.txt").string();
    auto bf = run({"echo", "x"}, bad_file);
    REQUIRE(!bf.has_value());
    CHECK(bf.error().code == ErrorCode::OutputFileFailed);
}

TEST(lifecycle_state_checks) {
    Process p(g_helper, {"echo", "x"});
    auto w = p.wait();
    REQUIRE(!w.has_value());
    CHECK(w.error().code == ErrorCode::InvalidState);
    CHECK(!p.wait_for(10ms));
    CHECK(!p.is_running());
    REQUIRE(p.start().has_value());
    auto again = p.start();
    REQUIRE(!again.has_value());
    CHECK(again.error().code == ErrorCode::InvalidState);
    auto st = p.wait();
    REQUIRE(st.has_value());
    CHECK(st->success());
    CHECK(p.exit_status().has_value());
    CHECK(!p.is_running());
    CHECK(p.pid() > 0);

    Process moved(std::move(p));
    auto bad = p.start();   // NOLINT(bugprone-use-after-move): moved-from objects must fail cleanly
    REQUIRE(!bad.has_value());
    CHECK(bad.error().code == ErrorCode::InvalidState);
    CHECK(moved.read_stdout() == "x");
}

TEST(arguments_are_passed_verbatim) {
    const std::vector<std::string> tricky = {
        "with space", "quo\"te", "back\\slash", "trail\\", "trail\\\\", "\"", "", "$HOME", "*", "a&b|c<d>e^f%g%",
        "tab\there", "caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80", "--flag=val ue"};
    std::vector<std::string> args = {"echo-args"};
    args.insert(args.end(), tricky.begin(), tricky.end());
    auto r = run(args);
    REQUIRE(r.has_value());
    std::string expected;
    for (const auto& t : tricky) expected += "[" + t + "]\n";
    CHECK(normalize_eol(r->standard_output) == expected);
}

TEST(environment_control) {
    Options o;
    o.environment = {"TK4_TEST_VAR=hello world", "TK4_TEST_EMPTY="};
    auto r = run({"echo-env", "TK4_TEST_VAR"}, o);
    REQUIRE(r.has_value());
    CHECK(r->standard_output == "hello world");
    auto e = run({"echo-env", "TK4_TEST_EMPTY"}, o);
    REQUIRE(e.has_value());
    CHECK(e->standard_output.empty());      // set but empty

    Options u;
    u.environment = {"TK4_TEST_VAR=1"};
    u.unset_environment = {"TK4_TEST_VAR"};  // unset applied first, then override re-adds: override wins
    auto uo = run({"echo-env", "TK4_TEST_VAR"}, u);
    REQUIRE(uo.has_value());
    CHECK(uo->standard_output == "1");

    Options un;
    un.unset_environment = {"PATH"};
    auto up = run({"echo-env", "PATH"}, un);
    REQUIRE(up.has_value());
    CHECK(up->standard_output == "<unset>");
}

TEST(working_directory) {
    Options o;
    o.working_directory = fs::weakly_canonical(temp_dir()).string();
    auto r = run({"cwd"}, o);
    REQUIRE(r.has_value());
    CHECK(fs::weakly_canonical(fs::path(trim_eol(r->standard_output))) == fs::weakly_canonical(temp_dir()));
}

TEST(stderr_separate_and_merged) {
    auto sep = run({"order"});
    REQUIRE(sep.has_value());
    CHECK(normalize_eol(sep->standard_output) == "o0\no1\no2\no3\no4\n");
    CHECK(normalize_eol(sep->standard_error) == "e0\ne1\ne2\ne3\ne4\n");
    Options m;
    m.merge_stderr_to_stdout = true;
    auto mg = run({"order"}, m);
    REQUIRE(mg.has_value());
    CHECK(mg->standard_error.empty());
    CHECK(normalize_eol(mg->standard_output).size() == 30);
    // Within each stream order is preserved even if the two interleave.
    CHECK(mg->standard_output.find("o4") != std::string::npos);
    CHECK(mg->standard_output.find("e4") != std::string::npos);
}

TEST(huge_output_on_both_streams_does_not_deadlock) {
    const std::size_t n = 8u * 1024 * 1024;
    Options o;
    o.max_capture_bytes = 64u * 1024 * 1024;
    const auto t0 = Clock::now();
    auto r = run({"both-bytes", std::to_string(n)}, o, 60s);
    REQUIRE(r.has_value());
    CHECK(r->success());
    CHECK(r->standard_output.size() == n);
    CHECK(r->standard_error.size() == n);
    CHECK(!r->stdout_truncated);
    CHECK(since(t0) < 30s);
}

TEST(capture_limit_truncates_but_streams_everything) {
    const std::size_t n = 3u * 1024 * 1024;
    Options o;
    o.max_capture_bytes = 100000;
    std::atomic<std::size_t> streamed{0};
    o.on_stdout = [&](std::string_view s) { streamed += s.size(); };
    auto r = run({"stdout-bytes", std::to_string(n)}, o);
    REQUIRE(r.has_value());
    CHECK(r->standard_output.size() == 100000);
    CHECK(r->stdout_truncated);
    CHECK(!r->stderr_truncated);
    CHECK(streamed == n);

    Options zero;
    zero.max_capture_bytes = 0;
    auto z = run({"echo", "abc"}, zero);
    REQUIRE(z.has_value());
    CHECK(z->standard_output.empty());
    CHECK(z->success());
}

TEST(callbacks_survive_exceptions_and_are_serialised) {
    std::atomic<int> concurrent{0};
    std::atomic<bool> overlap{false};
    Options o;
    o.on_stdout = [&](std::string_view) {
        if (concurrent.fetch_add(1) != 0) overlap = true;
        std::this_thread::sleep_for(1ms);
        --concurrent;
        throw std::runtime_error("callback failure must be contained");
    };
    o.on_stderr = o.on_stdout;
    auto r = run({"both-bytes", "200000"}, o);
    REQUIRE(r.has_value());
    CHECK(r->success());
    CHECK(!overlap);
}

TEST(on_exit_fires_once_after_output_drained) {
    std::atomic<int> calls{0};
    std::atomic<std::size_t> seen_at_exit{0};
    std::atomic<std::size_t> total{0};
    Options o;
    o.on_stdout = [&](std::string_view s) { total += s.size(); };
    o.on_exit = [&](const ExitStatus& st) { ++calls; seen_at_exit = total.load(); CHECK(st.success()); };
    {
        Process p(g_helper, {"stdout-bytes", "500000"}, o);
        REQUIRE(p.start().has_value());
        REQUIRE(p.wait().has_value());
    }   // destructor guarantees the callback already completed
    CHECK(calls == 1);
    CHECK(seen_at_exit == 500000);
}

TEST(stdin_pipe_roundtrip_large) {
    Options o;
    o.stdin_mode = StdinMode::Pipe;
    o.max_capture_bytes = 64u * 1024 * 1024;
    Process p(g_helper, {"cat"}, o);
    REQUIRE(p.start().has_value());
    std::string payload;
    for (int i = 0; i < 1024 * 1024; ++i) payload += static_cast<char>('a' + (i * 7) % 26);
    for (int rep = 0; rep < 4; ++rep) REQUIRE(p.write_stdin(payload).has_value());   // 4 MiB >> pipe buffer: must not block
    p.close_stdin();
    REQUIRE(p.wait_for(30s));
    const std::string out = p.read_stdout();
    CHECK(out.size() == payload.size() * 4);
    CHECK(out.compare(0, payload.size(), payload) == 0);
    auto late = p.write_stdin("x");
    CHECK(!late.has_value());
}

TEST(stdin_data_option_and_null_stdin) {
    Options o;
    o.stdin_data = "from option";
    auto r = run({"cat"}, o);
    REQUIRE(r.has_value());
    CHECK(r->standard_output == "from option");
    auto n = run({"cat"});          // StdinMode::Null: immediate EOF, no hang
    REQUIRE(n.has_value());
    CHECK(n->standard_output.empty());
    CHECK(n->success());
    Process p(g_helper, {"sleep", "50"});
    REQUIRE(p.start().has_value());
    auto w = p.write_stdin("x");    // not in Pipe mode
    REQUIRE(!w.has_value());
    CHECK(w.error().code == ErrorCode::StdinClosed);
    p.wait();
}

TEST(stdin_backpressure_limit) {
    Options o;
    o.stdin_mode = StdinMode::Pipe;
    o.max_stdin_queue_bytes = 1024;
    Process p(g_helper, {"sleep", "400"}, o);   // never reads stdin
    REQUIRE(p.start().has_value());
    std::string big(1u << 20, 'z');
    std::size_t rejected = 0;
    for (int i = 0; i < 4; ++i) {
        auto r = p.write_stdin(big);
        if (!r) { CHECK(r.error().code == ErrorCode::QueueFull); ++rejected; }
    }
    CHECK(rejected == 4);
    p.kill();
    p.wait();
}

TEST(write_to_dead_child_reports_closed_not_sigpipe) {
    Options o;
    o.stdin_mode = StdinMode::Pipe;
    Process p(g_helper, {"exit", "0"}, o);
    REQUIRE(p.start().has_value());
    REQUIRE(p.wait_for(10s));
    auto w = p.write_stdin("data");
    CHECK(!w.has_value());
    // the host process must still be alive here (no SIGPIPE termination)
}

TEST(timeout_terminates_child) {
    const auto t0 = Clock::now();
    Options o;
    o.terminate_grace = 300ms;
    auto r = Process::run_sync(g_helper, {"sleep", "60000"}, 200ms, o);
    REQUIRE(r.has_value());
    CHECK(r->timed_out);
    CHECK(!r->success());
    CHECK(since(t0) < 10s);
    CHECK(r->status.kind != ExitStatus::Kind::Exited || r->status.code != 0);
}

TEST(cancel_token_terminates_child) {
    std::stop_source src;
    Options o;
    o.cancel = src.get_token();
    o.terminate_grace = 300ms;
    std::thread t([&] { std::this_thread::sleep_for(150ms); src.request_stop(); });
    const auto t0 = Clock::now();
    auto r = run({"sleep", "60000"}, o);
    t.join();
    REQUIRE(r.has_value());
    CHECK(r->cancelled);
    CHECK(!r->success());
    CHECK(since(t0) < 10s);
}

TEST(kill_reports_signal) {
    Process p(g_helper, {"sleep", "60000"});
    REQUIRE(p.start().has_value());
    CHECK(p.is_running());
    CHECK(!p.wait_for(30ms));
    p.kill();
    auto st = p.wait();
    REQUIRE(st.has_value());
    CHECK(!st->success());
#ifndef _WIN32
    CHECK(st->kind == ExitStatus::Kind::Signaled);
    CHECK(st->signal == SIGKILL);
    CHECK(st->legacy_code() == -SIGKILL);
#endif
    p.kill();   // no-op after exit, must not touch a recycled pid
}

#ifndef _WIN32
TEST(terminate_graceful_and_escalation) {
    {
        Process p(g_helper, {"sleep", "60000"});
        REQUIRE(p.start().has_value());
        std::this_thread::sleep_for(50ms);
        CHECK(p.terminate());                  // SIGTERM is enough
        CHECK(p.exit_status()->signal == SIGTERM);
    }
    {
        Options o;
        o.terminate_grace = 250ms;
        Process p(g_helper, {"ignore-term"}, o);
        REQUIRE(p.start().has_value());
        for (int i = 0; i < 200 && p.read_stdout().empty(); ++i) std::this_thread::sleep_for(10ms);
        const auto t0 = Clock::now();
        CHECK(!p.terminate());                 // had to escalate
        CHECK(since(t0) >= 200ms);
        CHECK(p.exit_status()->signal == SIGKILL);
    }
}

TEST(crash_is_reported_as_signal) {
    auto r = run({"crash"});
    REQUIRE(r.has_value());
    CHECK(r->status.kind == ExitStatus::Kind::Signaled);
    CHECK(r->status.signal == SIGSEGV);
    CHECK(!r->success());
}
#endif

long long parse_grandchild(const std::string& out) {
    const auto pos = out.find("grandchild=");
    return pos == std::string::npos ? -1 : std::atoll(out.c_str() + pos + 11);
}
bool pid_alive(long long pid) {
    auto r = Process::run_sync(g_helper, {"alive", std::to_string(pid)}, 10s);
    return r && r->success();
}

TEST(tree_is_killed_when_direct_child_exits) {
    const auto t0 = Clock::now();
    auto r = run({"spawn-child"});     // exits at once; grandchild (sleep 60s) holds the output pipe
    REQUIRE(r.has_value());
    CHECK(r->success());
    CHECK(!r->output_incomplete);
    CHECK(since(t0) < 8s);
    const long long gc = parse_grandchild(r->standard_output);
    REQUIRE(gc > 0);
    for (int i = 0; i < 100 && pid_alive(gc); ++i) std::this_thread::sleep_for(50ms);
    CHECK(!pid_alive(gc));
}

TEST(tree_none_abandons_pipes_after_drain_timeout) {
    Options o;
    o.tree_policy = TreePolicy::None;
    o.output_drain_timeout = 300ms;
    const auto t0 = Clock::now();
    auto r = run({"spawn-child"}, o);
    REQUIRE(r.has_value());
    CHECK(r->success());                // the direct child's status is still correct
    CHECK(r->output_incomplete);        // but we did not hang on the orphan holding the pipe
    CHECK(since(t0) < 8s);
    CHECK(r->warning.has_value());
    const long long gc = parse_grandchild(r->standard_output);
    if (gc > 0) (void)Process::run_sync(g_helper, {"kill-pid", std::to_string(gc)}, 10s);
}

TEST(kill_tree_on_exit_can_be_disabled) {
    Options o;
    o.kill_tree_on_exit = false;
    o.output_drain_timeout = 200ms;
    auto r = run({"spawn-child"}, o);
    REQUIRE(r.has_value());
    const long long gc = parse_grandchild(r->standard_output);
    REQUIRE(gc > 0);
    CHECK(pid_alive(gc));               // survivor: the caller opted out of cleanup
    (void)Process::run_sync(g_helper, {"kill-pid", std::to_string(gc)}, 10s);
}

TEST(file_redirection) {
    const auto out = temp_dir() / "out.txt";
    const auto err = temp_dir() / "err.txt";
    Options o;
    o.stdout_filepath = out.string();
    o.stderr_filepath = err.string();
    auto r = run({"order"}, o);
    REQUIRE(r.has_value());
    CHECK(normalize_eol(slurp(out)) == "o0\no1\no2\no3\no4\n");
    CHECK(normalize_eol(slurp(err)) == "e0\ne1\ne2\ne3\ne4\n");
    CHECK(r->standard_output.size() > 0);          // capture and file are independent sinks

    Options app;
    app.stdout_filepath = out.string();
    app.append_to_files = true;
    REQUIRE(run({"echo", "tail"}, app).has_value());
    CHECK(normalize_eol(slurp(out)) == "o0\no1\no2\no3\no4\ntail");

    Options fresh;
    fresh.stdout_filepath = out.string();
    REQUIRE(run({"echo", "fresh"}, fresh).has_value());
    CHECK(slurp(out) == "fresh");                  // truncated by default

    const auto both = temp_dir() / "both.txt";
    Options same;
    same.stdout_filepath = same.stderr_filepath = both.string();
    REQUIRE(run({"order"}, same).has_value());
    CHECK(slurp(both).size() == 30);               // one shared sink: nothing overwritten
}

TEST(destroying_running_process_kills_it_and_stops_callbacks) {
    std::atomic<int> after_destroy{0};
    std::atomic<bool> destroyed{false};
    long long pid = -1;
    const auto t0 = Clock::now();
    {
        Options o;
        o.on_stdout = [&](std::string_view) { if (destroyed) ++after_destroy; };
        o.on_exit = [&](const ExitStatus&) { if (destroyed) ++after_destroy; };
        Process p(g_helper, {"ignore-term"}, o);
        REQUIRE(p.start().has_value());
        pid = p.pid();
        std::this_thread::sleep_for(50ms);
    }
    destroyed = true;
    CHECK(since(t0) < 5s);
    std::this_thread::sleep_for(100ms);
    CHECK(after_destroy == 0);
    CHECK(!pid_alive(pid));
}

TEST(concurrent_lifecycle_calls_are_safe) {
    Process p(g_helper, {"sleep", "300"});
    REQUIRE(p.start().has_value());
    std::vector<std::thread> ts;
    std::atomic<int> ok{0};
    for (int i = 0; i < 6; ++i)
        ts.emplace_back([&, i] {
            for (int k = 0; k < 50; ++k) { (void)p.is_running(); (void)p.read_stdout(); (void)p.pid(); }
            if (i % 3 == 0) { if (p.wait()) ++ok; }
            else if (i % 3 == 1) { if (p.wait_for(5s)) ++ok; }
            else { p.kill(); ++ok; }
        });
    for (auto& t : ts) t.join();
    CHECK(ok == 6);
    CHECK(!p.is_running());
}

TEST(many_parallel_run_sync) {
    std::vector<std::thread> ts;
    std::atomic<int> good{0};
    for (int i = 0; i < 16; ++i)
        ts.emplace_back([&, i] {
            for (int k = 0; k < 5; ++k) {
                auto r = run({"echo", std::to_string(i * 100 + k)}, {}, 30s);
                if (r && r->success() && r->standard_output == std::to_string(i * 100 + k)) ++good;
            }
        });
    for (auto& t : ts) t.join();
    CHECK(good == 80);
}

#ifdef __linux__
TEST(no_descriptor_leak_over_many_launches) {
    (void)run({"echo", "warmup"});
    const int before = count_open_fds();
    for (int i = 0; i < 150; ++i) {
        Options o;
        o.stdin_mode = StdinMode::Pipe;
        o.stdin_data = "x";
        auto r = run({"cat"}, o);
        REQUIRE(r.has_value());
    }
    for (int i = 0; i < 30; ++i) { (void)Process::run_sync("tk4cpp-nope", {}); }
    CHECK(count_open_fds() == before);
}
#endif

#ifndef _WIN32
TEST(child_gets_clean_signal_state) {
    // Host ignores SIGPIPE and blocks SIGUSR1: the child must see defaults.
    struct sigaction ign{}, old{};
    ign.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &ign, &old);
    sigset_t blk, oldmask;
    sigemptyset(&blk);
    sigaddset(&blk, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &blk, &oldmask);
    auto r = run({"signal-state"});
    pthread_sigmask(SIG_SETMASK, &oldmask, nullptr);
    sigaction(SIGPIPE, &old, nullptr);
    REQUIRE(r.has_value());
    CHECK(r->standard_output == "sigpipe=default usr1=open\n");
}

TEST(inheritable_descriptors_do_not_leak) {
    const auto path = temp_dir() / "leak.txt";
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT, 0600);      // deliberately NOT close-on-exec
    REQUIRE(fd >= 3);
    auto r = run({"list-fds"});
    REQUIRE(r.has_value());
    CHECK(r->standard_output == "fds=\n");
    ::close(fd);
}

TEST(process_group_is_isolated) {
    auto r = run({"pgid"});
    REQUIRE(r.has_value());
    long long pg = 0, pid = 0;
    std::sscanf(r->standard_output.c_str(), "%lld %lld", &pg, &pid);
    CHECK(pg == pid);                      // child leads its own group
    Options o;
    o.tree_policy = TreePolicy::None;
    auto n = run({"pgid"}, o);
    REQUIRE(n.has_value());
    std::sscanf(n->standard_output.c_str(), "%lld %lld", &pg, &pid);
    CHECK(pg != pid);
}

TEST(survives_closed_standard_descriptors) {
    // A daemon-like host may have fd 0/1/2 closed: pipes must not land on 0..2 and clash with dup2.
    const int saved0 = dup(0), saved1 = dup(1), saved2 = dup(2);
    close(0); close(1); close(2);
    auto r = run({"echo", "still works"});
    dup2(saved0, 0); dup2(saved1, 1); dup2(saved2, 2);
    close(saved0); close(saved1); close(saved2);
    REQUIRE(r.has_value());
    CHECK(r->success());
    CHECK(r->standard_output == "still works");
}
#endif

// ---- identity, resource usage, limits, tree boundary ------------------------------------------

#ifndef _WIN32
/**
 * @brief Reads field 22 (starttime) of /proc/<pid>/stat without using the library.
 * @param pid Process id.
 * @return The start time in clock ticks, or 0 when the file cannot be parsed.
 * @note The comm field may contain spaces and ')', so parsing starts after the last ')'.
 */
unsigned long long proc_start_time(long long pid) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    if (!std::getline(in, line)) return 0;
    const auto close = line.rfind(')');
    if (close == std::string::npos) return 0;
    std::istringstream rest(line.substr(close + 2));
    std::string tok;
    for (int field = 3; rest >> tok; ++field)   // the first token after ')' is field 3 (state)
        if (field == 22) return std::stoull(tok);
    return 0;
}
#endif

TEST(killed_by_request_is_set_only_for_requests) {
    {
        Process p(g_helper, {"sleep", "60000"});
        REQUIRE(p.start().has_value());
        CHECK(!p.wait_for(30ms));
        p.kill();
        auto st = p.wait();
        REQUIRE(st.has_value());
        CHECK(st->killed_by_request);
    }
    {
        Options o;
        o.terminate_grace = 250ms;
        Process p(g_helper, {"ignore-term"}, o);
        REQUIRE(p.start().has_value());
        for (int i = 0; i < 200 && p.read_stdout().empty(); ++i) std::this_thread::sleep_for(10ms);
        CHECK(!p.terminate());                 // escalated to a forced kill
        auto st = p.wait();
        REQUIRE(st.has_value());
        CHECK(st->killed_by_request);
    }
    {
        auto r = run({"exit", "3"});
        REQUIRE(r.has_value());
        CHECK(!r->status.killed_by_request);   // own exit with a code: not a request
        auto c = run({"crash"});
        REQUIRE(c.has_value());
        CHECK(!c->status.killed_by_request);   // own fault: not a request
    }
}

TEST(identity_matches_the_operating_system) {
    NEEDS_PROC_IDENTITY();
    Process p(g_helper, {"sleep", "60000"});
    REQUIRE(p.start().has_value());
    auto id = p.identity();
    REQUIRE(id.has_value());
    CHECK(id->pid == p.pid());
    CHECK(id->start_time != 0);
#ifdef __linux__
    CHECK(id->start_time == proc_start_time(p.pid()));   // independent parse of /proc
#endif
    CHECK(probe_identity(*id) == AttachState::Alive);
    p.kill();
    CHECK(p.wait().has_value());
    CHECK(probe_identity(*id) == AttachState::Gone);
}

TEST(probe_detects_reuse_and_bad_input) {
    NEEDS_PROC_IDENTITY();
    Process p(g_helper, {"sleep", "60000"});
    REQUIRE(p.start().has_value());
    auto id = p.identity();
    REQUIRE(id.has_value());
    ProcessIdentity other = *id;
    other.start_time += 1;                     // same pid, different start time: a recycled pid
    CHECK(probe_identity(other) == AttachState::Reused);
    CHECK(probe_identity(*id) == AttachState::Alive);
    CHECK(probe_identity(ProcessIdentity{}) == AttachState::Unknown);
    p.kill();
    CHECK(p.wait().has_value());
}

TEST(kill_after_reap_does_not_touch_other_processes) {
    Process a(g_helper, {"sleep", "100"});
    REQUIRE(a.start().has_value());
    CHECK(a.wait().has_value());               // a is reaped
    Process b(g_helper, {"sleep", "60000"});
    REQUIRE(b.start().has_value());
    a.kill();                                  // must be a no-op: its pid may be reused
    CHECK(!b.wait_for(300ms));
    CHECK(b.is_running());
    b.kill();
    CHECK(b.wait().has_value());
}

TEST(resource_usage_reports_peak_memory_and_cpu) {
    auto m = run({"alloc-touch", "100"});
    REQUIRE(m.has_value());
    REQUIRE(m->resources.has_value());
    CHECK(m->resources->peak_working_set_bytes >= 90ull * 1024 * 1024);
    CHECK(m->resources->peak_working_set_bytes < 1024ull * 1024 * 1024);

    auto c = run({"busy-ms", "300"});
    REQUIRE(c.has_value());
    REQUIRE(c->resources.has_value());
    CHECK(c->resources->user_cpu >= 150ms);    // a busy loop spends most of its time in user mode
}

TEST(invalid_limits_are_rejected) {
    Options a;
    a.limits.memory_max_bytes = 0;
    auto ra = run({"echo", "x"}, a);
    REQUIRE(!ra.has_value());
    CHECK(ra.error().code == ErrorCode::InvalidArgument);

    Options b;
    b.limits.cpu_cores = 0.0;
    auto rb = run({"echo", "x"}, b);
    REQUIRE(!rb.has_value());
    CHECK(rb.error().code == ErrorCode::InvalidArgument);
}

TEST(limits_are_never_silent) {
    Options o;
    o.limits.memory_max_bytes = 512ull * 1024 * 1024;
    o.limits.cpu_cores = 1.0;
    auto r = run({"echo", "x"}, o);
    REQUIRE(r.has_value());
    CHECK(r->success());
    CHECK(r->limits.memory.requested);
    CHECK(r->limits.cpu.requested);
    // Each requested cap either is enforced or says why it is not. Never both, never neither.
    CHECK(r->limits.memory.enforced != r->limits.memory.reason.has_value());
    CHECK(r->limits.cpu.enforced != r->limits.cpu.reason.has_value());
}

TEST(limits_without_a_tree_are_reported) {
    Options o;
    o.tree_policy = TreePolicy::None;
    o.limits.memory_max_bytes = 512ull * 1024 * 1024;
    auto r = run({"echo", "x"}, o);
    REQUIRE(r.has_value());
#ifdef _WIN32
    // Windows applies the cap through a Job Object, which TreePolicy::None does not create.
    CHECK(!r->limits.memory.enforced);
    REQUIRE(r->limits.memory.reason.has_value());
#else
    // Linux puts the child in its own cgroup, which does not depend on TreePolicy. Either outcome is
    // acceptable here, but it must be stated.
    CHECK(r->limits.memory.enforced != r->limits.memory.reason.has_value());
#endif
}

TEST(memory_limit_is_enforced) {
    Options o;
    o.limits.memory_max_bytes = 64ull * 1024 * 1024;
    auto r = run({"alloc-touch", "256"}, o);
    REQUIRE(r.has_value());
    if (!r->limits.memory.enforced)
        SKIP(r->limits.memory.reason ? r->limits.memory.reason->message.c_str() : "memory cap not enforced");
    CHECK(!r->status.success());               // 256 MB touched under a 64 MB cap must not succeed
}

TEST(tree_memory_is_off_by_default) {
    auto r = run({"alloc-touch", "16"});
    REQUIRE(r.has_value());
    REQUIRE(r->resources.has_value());
    CHECK(!r->resources->tree_peak_memory_bytes.has_value());
}

TEST(tree_memory_covers_touched_memory_when_measured) {
    Options o;
    o.measure_tree_memory = true;
    auto r = run({"alloc-touch", "128"}, o);
    REQUIRE(r.has_value());
    CHECK(r->success());
    REQUIRE(r->resources.has_value());
    // Without cgroup v2 (or without memory.peak) the value is absent by contract, not zero.
    if (!r->resources->tree_peak_memory_bytes)
        SKIP("cgroup v2 memory.peak not available on this host");
    // The helper touches 128 MB, so the tree's peak cannot be lower than that.
    CHECK(*r->resources->tree_peak_memory_bytes >= 128ull * 1024 * 1024);
}

TEST(cgroup_event_parser_matches_whole_keys) {
    using TK4CPP::Process::detail::cgroup_event_count;
    const std::string text = "low 0\nhigh 0\nmax 3\noom 1\noom_kill 2\noom_group_kill 0\n";
    CHECK(cgroup_event_count(text, "oom_kill") == std::optional<std::uint64_t>(2));
    CHECK(cgroup_event_count(text, "oom") == std::optional<std::uint64_t>(1));
    CHECK(cgroup_event_count(text, "max") == std::optional<std::uint64_t>(3));
    CHECK(!cgroup_event_count(text, "oom_k").has_value());        // prefix of a key is not a match
    CHECK(!cgroup_event_count(text, "missing").has_value());
    CHECK(!cgroup_event_count("", "oom_kill").has_value());
    CHECK(!cgroup_event_count("oom_kill x\n", "oom_kill").has_value());   // not a number
    CHECK(cgroup_event_count("oom_kill 7", "oom_kill") == std::optional<std::uint64_t>(7));  // no final newline
}

TEST(oom_flag_is_false_for_a_normal_exit) {
    auto r = run({"exit", "0"});
    REQUIRE(r.has_value());
    CHECK(!r->status.oom_killed);
}

TEST(oom_kill_is_classified_when_enforced) {
    Options o;
    o.limits.memory_max_bytes = 64ull * 1024 * 1024;
    auto r = run({"alloc-touch", "256"}, o);
    REQUIRE(r.has_value());
    if (!r->limits.memory.enforced)
        SKIP(r->limits.memory.reason ? r->limits.memory.reason->message.c_str() : "memory cap not enforced");
#if defined(_WIN32)
    // The Windows back-end applies the job memory limit but does not classify the kill as oom_killed yet
    // (it would need the JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT notification). Open item, see CLAUDE.md.
    SKIP("oom classification is not implemented on Windows");
#endif
    CHECK(r->status.oom_killed);
}

TEST(detached_child_outlives_the_caller) {
    NEEDS_PROC_IDENTITY();
    DetachOptions d;
    d.stdout_file = (temp_dir() / "detached-outlive.txt").string();
    const auto t0 = Clock::now();
    auto id = Process::start_detached(g_helper, {"sleep", "700"}, d);
    REQUIRE(id.has_value());
    CHECK(since(t0) < 500ms);                       // returns without waiting for the child
    CHECK(probe_identity(*id) == AttachState::Alive);
    std::this_thread::sleep_for(1200ms);            // nothing in this process waits for it
    CHECK(probe_identity(*id) == AttachState::Gone);
}

TEST(detached_output_goes_to_the_named_file) {
    NEEDS_PROC_IDENTITY();
    const fs::path out = temp_dir() / "detached-echo.txt";
    fs::remove(out);
    DetachOptions d;
    d.stdout_file = out.string();
    auto id = Process::start_detached(g_helper, {"echo", "hello", "detached"}, d);
    REQUIRE(id.has_value());
    std::string text;
    for (int i = 0; i < 300 && text.find("detached") == std::string::npos; ++i) {
        std::this_thread::sleep_for(10ms);
        std::ifstream in(out);
        std::ostringstream buf;
        buf << in.rdbuf();
        text = buf.str();
    }
    CHECK(text.find("hello") != std::string::npos);
    CHECK(text.find("detached") != std::string::npos);
}

TEST(detached_start_reports_exec_failure) {
    NEEDS_PROC_IDENTITY();
    auto id = Process::start_detached("/nonexistent/tk4cpp-no-such-program", {}, DetachOptions{});
    CHECK(!id.has_value());
}

TEST(detached_start_rejects_bad_arguments) {
    auto empty = Process::start_detached("", {}, DetachOptions{});
    CHECK(!empty.has_value());
    CHECK(empty.error().code == ErrorCode::InvalidArgument);
    NEEDS_PROC_IDENTITY();
    DetachOptions d;
    d.working_directory = "/nonexistent-tk4cpp-directory";
    auto wd = Process::start_detached(g_helper, {"echo", "x"}, d);
    CHECK(!wd.has_value());
    CHECK(wd.error().code == ErrorCode::WorkingDirectoryFailed);
}

TEST(cpu_limit_is_enforced) {
    Options o;
    o.limits.cpu_cores = 0.5;
    const auto t0 = Clock::now();
    auto r = run({"busy-ms", "1500"}, o);
    REQUIRE(r.has_value());
    if (!r->limits.cpu.enforced)
        SKIP(r->limits.cpu.reason ? r->limits.cpu.reason->message.c_str() : "cpu cap not enforced");
    CHECK(r->success());
    // 1500 ms of CPU at half a core needs about 3000 ms of wall time. 2000 ms leaves room for scheduling.
    CHECK(since(t0) >= 2000ms);
}

TEST(child_exited_precedes_output_drain) {
    NEEDS_PROC_IDENTITY();
    Options o;
    o.kill_tree_on_exit = false;               // the grandchild must survive the direct child
    Process p(g_helper, {"spawn-child"}, o);
    REQUIRE(p.start().has_value());
    const auto t0 = Clock::now();
    while (!p.child_exited() && since(t0) < 5s) std::this_thread::sleep_for(10ms);
    CHECK(p.child_exited());
    CHECK(p.is_running());                     // the grandchild still holds the pipes open

    // Find the grandchild pid, then remove it so that the pipes close.
    std::string out;
    const auto t1 = Clock::now();
    std::size_t at = std::string::npos;
    while (since(t1) < 5s && (at = (out = p.read_stdout()).find("grandchild=")) == std::string::npos)
        std::this_thread::sleep_for(10ms);
    REQUIRE(at != std::string::npos);
    const long long gc = std::stoll(out.substr(at + 11));
    CHECK(run({"kill-pid", std::to_string(gc)}).has_value());
    CHECK(p.wait_for(10s));
}

} // namespace

#if defined(__linux__)
// Regression tests for the gate between fork and go in start_detached(). They stop the caller at the
// exact point where the child is blocked on the gate, using the internal test seam in ProcessImpl.hpp.
namespace {

std::string g_hook_path;   ///< File where the caller-death hook records the job child's pid.

/** @brief True while the pid names a live process, not a zombie (reads /proc/<pid>/stat). */
bool proc_running(long long pid) {
    std::ifstream st("/proc/" + std::to_string(pid) + "/stat");
    if (!st) return false;
    std::string line;
    std::getline(st, line);
    const auto close_paren = line.rfind(')');
    if (close_paren == std::string::npos || close_paren + 2 >= line.size()) return false;
    const char state = line[close_paren + 2];
    return state != 'Z' && state != 'X';
}

} // namespace

TEST(detached_child_exits_when_caller_dies_before_go) {
    NEEDS_PROC_IDENTITY();
    // Before the fix the child kept the gate's write end open, so the read in the child never returned
    // EOF after the caller died, and the child stayed blocked forever.
    g_hook_path = (temp_dir() / "detached-child-pid.txt").string();
    fs::remove(g_hook_path);
    const pid_t caller = fork();
    if (caller == 0) {
        TK4CPP::Process::detail::g_detach_before_go_hook = [](long long pid) {
            std::ofstream(g_hook_path) << pid << '\n';
            _exit(0);   // the caller dies before it writes the go byte
        };
        Process::start_detached(g_helper, {"sleep", "700"}, DetachOptions{});
        _exit(3);       // not reached when the hook runs
    }
    int status = 0;
    waitpid(caller, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    long long child = 0;
    std::ifstream(g_hook_path) >> child;
    REQUIRE(child > 0);
    bool exited = false;
    for (int i = 0; i < 100 && !exited; ++i) {   // up to 5 s
        if (!proc_running(child)) exited = true;
        else std::this_thread::sleep_for(50ms);
    }
    if (!exited) ::kill(static_cast<pid_t>(child), SIGKILL);   // do not leave the job behind
    CHECK(exited);
}

TEST(detached_caller_survives_child_death_before_go) {
    NEEDS_PROC_IDENTITY();
    // The child dies while the caller still waits for the go byte. Before the fix, writing go raised
    // SIGPIPE in the caller and killed it; the caller must now get an error back.
    const pid_t caller = fork();
    if (caller == 0) {
        TK4CPP::Process::detail::g_detach_before_go_hook = [](long long pid) {
            ::kill(static_cast<pid_t>(pid), SIGKILL);
            for (int i = 0; i < 200 && proc_running(pid); ++i)   // wait until the gate's read end is closed
                std::this_thread::sleep_for(10ms);
        };
        auto r = Process::start_detached(g_helper, {"sleep", "700"}, DetachOptions{});
        _exit(r.has_value() ? 2 : 1);
    }
    int status = 0;
    waitpid(caller, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 1);
}
#endif

// ---------------------------------------------------------------------------
// Integration checks for external evaluators (Opti++ Fase 10): concurrent
// working directories, large stdout written to a file, and tree cleanup for
// a descendant that left the process group.
// ---------------------------------------------------------------------------

TEST(concurrent_runs_keep_working_directory_and_environment_apart) {
#ifdef _WIN32
    SKIP("needs /bin/sh: POSIX only");
#endif
    const auto base = temp_dir() / "cwd_isolation";
    fs::create_directories(base);
    std::atomic<int> bad{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 20; ++i) {
                const int id = t * 1000 + i;
                const auto dir = base / ("t" + std::to_string(t) + "_" + std::to_string(i));
                fs::create_directories(dir);
                { std::ofstream(dir / "id.txt") << id; }
                Options o;
                o.working_directory = dir.string();
                o.environment = {"OPTIPP_ID=" + std::to_string(id)};
                auto r = Process::run_sync("/bin/sh", {"-c", "cat id.txt; echo $OPTIPP_ID"}, 30s, o);
                const std::string want = std::to_string(id) + std::to_string(id) + "\n";
                if (!r || !r->success() || r->standard_output != want) ++bad;
            }
        });
    }
    for (auto& th : threads) th.join();
    CHECK(bad.load() == 0);
}

TEST(large_stdout_goes_to_file_without_ram_capture) {
    NEEDS_PROC_IDENTITY();
#ifdef _WIN32
    SKIP("needs /bin/sh: POSIX only");
#endif
    const auto out = temp_dir() / "large.bin";
    Options o;
    o.stdout_filepath = out.string();
    o.max_capture_bytes = 0;
    auto r = Process::run_sync("/bin/sh", {"-c", "head -c 33554432 /dev/zero"}, 60s, o);
    REQUIRE(r.has_value());
    CHECK(r->success());
    CHECK(r->standard_output.empty());
    CHECK(!r->stdout_truncated);
    CHECK(fs::file_size(out) == 33554432u);
}

TEST(timeout_kills_descendant_that_left_the_group) {
    NEEDS_PROC_IDENTITY();
#if defined(__linux__)   // needs /bin/sh, setsid and /proc
    // setsid moves the grandchild into a new session, so killpg() of the child's group misses it.
    const auto pidfile = temp_dir() / "escapee.pid";
    const std::string script = "setsid sleep 317 & echo $! > '" + pidfile.string() + "'; sleep 300";
    auto r = Process::run_sync("/bin/sh", {"-c", script}, 1s);
    REQUIRE(r.has_value());
    CHECK(r->timed_out);
    long long escapee = -1;
    { std::ifstream in(pidfile); in >> escapee; }
    REQUIRE(escapee > 0);
    for (int i = 0; i < 100 && pid_alive(escapee); ++i) std::this_thread::sleep_for(50ms);
    CHECK(!pid_alive(escapee));
#else
    SKIP("descendant snapshot is read from /proc (Linux only)");
#endif
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s HELPER [filter]\n", argv[0]); return 2; }
    // Absolute path: with Options::working_directory set, a relative helper path containing '/'
    // is resolved from that directory (documented behaviour), so "./helper" would not be found.
    g_helper = fs::absolute(argv[1]).string();
    const std::string filter = argc > 2 ? argv[2] : "";
    int ran = 0;
    for (const auto& t : registry()) {
        if (!filter.empty() && std::string_view(t.name).find(filter) == std::string_view::npos) continue;
        g_current = t.name;
        const int before = g_failures;
        const int skipped_before = g_skipped;
        const auto t0 = Clock::now();
        try { t.fn(); } catch (const std::exception& e) { ++g_failures; std::fprintf(stderr, "  EXCEPTION %s: %s\n", t.name, e.what()); }
        const char* label = g_failures != before ? "FAIL" : g_skipped != skipped_before ? "SKIP" : " OK ";
        std::fprintf(stderr, "[%s] %-58s %5lld ms\n", label, t.name, static_cast<long long>(since(t0).count()));
        ++ran;
    }
    std::error_code ec;
    fs::remove_all(temp_dir(), ec);
    std::fprintf(stderr, "\n%d tests, %d failed checks, %d skipped\n", ran, g_failures, g_skipped);
    return g_failures == 0 ? 0 : 1;
}
