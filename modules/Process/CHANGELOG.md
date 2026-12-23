# Changelog

## Unreleased

### Fixed
- Test `process_tests` (both variants): the helper path given on the command line is made absolute. With
  `Options::working_directory` set, a relative path containing `/` is resolved from that directory, so `working_directory`
  failed when the helper was passed as `./process_test_helper`. `ctest` passes an absolute path and was not affected.
  Verified: GCC 13.3, Debug, `-Werror`, run with the relative path: 54 tests, 0 failed checks, 4 skipped (cgroup v2).
- POSIX `Process::start_detached`: the grandchild kept the write end of the launch gate open until `exec`. When the
  caller died between the fork and the go byte, the grandchild waited forever on a pipe it held open itself, and it
  ignored SIGTERM because it still had the caller's signal handlers. The intermediate and the grandchild now drop
  their copy of the gate's write end, so the grandchild sees end-of-file and exits. Stress test: a caller SIGKILLed at
  a random moment left a stuck child in 74 of 120 runs before the fix and in 0 of 120 after it.
- Regression test `process_detach_gate_test` (Linux): 200 rounds that SIGKILL a `start_detached()` caller at varying
  delays and count grandchildren still blocked before exec. Before the fix: 104, 109 and 115 stuck in three runs. After
  the fix: 0 in every run.

## 0.5.0

**No ABI change.** Source and binary compatible with 0.4.0. Relinking is not required, but harmless.

### Added
- Windows: `Process::start_detached`. A `CreateProcessW` with `DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP`, no Job
  Object, and an explicit handle list: stdin is NUL, stdout and stderr go to the named files (appended) or NUL. The
  identity is (pid, creation time), read from the process handle before the caller returns. The caller's Job Object,
  if any, still applies to the child, as the Windows rules require.
- Windows: `ResourceUsage::tree_peak_memory_bytes` from `PeakJobMemoryUsed` of the Job Object, when
  `Options::measure_tree_memory` is set and the tree is owned. It is the largest committed memory of all processes in
  the job at one time: not the working set, and not a sum of per-process peaks.

### Changed
- Documentation of `Options::measure_tree_memory`, `ResourceUsage::tree_peak_memory_bytes` and `DetachOptions`
  now describes the Windows behaviour (the 0.3.0 and 0.4.0 wording said Linux only).

### Verified
- Windows cross-build with MinGW-w64 (GCC, posix threads), Debug, `-Werror`, shared and static: `process_tests`,
  `process_test_helper` and `process_example` build with 0 errors and 0 warnings in both variants.
- Linux, GCC 13.3, Debug, `-Werror`, shared and static: `process_tests` and `process_tests_forkpath` each 52 checks,
  0 failed, 4 skipped (the cgroup v2 tests), in every combination. (A relative helper path makes `working_directory`
  fail, because the test changes the child's directory first. Use an absolute path.)

### Not verified
- Windows at run time. Wine 9.0 on this host aborts at start-up (`free(): invalid pointer`), so none of the
  Windows code (`start_detached`, the Job Object tree peak, the existing Windows tests) has been executed. The tests
  `detached_*` now also run on Windows and are unverified there.
- Clang, MSVC, and C++20 on Windows.

### Not done
- Windows graceful stop for console programs (CTRL_BREAK). Not implemented, by decision: a console control event
  only reaches a child that shares or attaches to the caller's console, which changes the process model. Stop on
  Windows still means WM_CLOSE to the top-level windows, then TerminateJobObject or TerminateProcess.

## 0.4.0

**ABI changed.** `ExitStatus` gained `oom_killed`. Relink every consumer. Source compatibility is kept.

### Added
- `Process::start_detached(executable, arguments, DetachOptions)`: starts a child that the caller never owns.
  It is not waited for, not signalled and not killed by the caller's destructor. POSIX: a double fork, a new
  session, and an identity read from `/proc` before the program runs, so the returned identity always names the
  program that runs. Output goes to the files named in `DetachOptions`, or to `/dev/null`. An exec failure is
  returned as an error. Linux only returns an identity; other POSIX returns `ErrorCode::Unsupported`.
- `ExitStatus::oom_killed` (Linux): set when the child died from SIGKILL and its cgroup's `memory.events` counts an
  `oom_kill`. It needs the child's cgroup, which exists when a memory cap is requested or
  `Options::measure_tree_memory` is set.

### Verified
- Linux, GCC 13.3, Debug, `-Werror`, shared and static: `process_tests` and `process_tests_forkpath`, 52 checks
  run, 0 failed, 4 skipped in each (the skips are the cgroup v2 tests, see below). Build clean in both variants.
- ASan + UBSan (static, `TK4CPP_PROCESS_SANITIZE="address;undefined"`): 52 checks, 0 failed, 4 skipped, no sanitizer
  report, no LeakSanitizer report.
- New tests: the `memory.events` parser (pure, runs on every host), `start_detached` (outlives the caller, output
  redirection, exec failure, bad arguments), and the OOM flag (a normal exit stays false).

### Not verified
- The OOM classification on a real OOM: the host has cgroup v1, and a cgroup v2 mount in a private namespace exposes
  no memory controller. The test takes its skip branch, so the cgroup reading is compiled but not run.
- Windows: `start_detached` returns `ErrorCode::Unsupported`. No MinGW toolchain is installed here, so even the
  stub is not compiled.

### Not done
- Windows graceful stop for console programs (CTRL_BREAK), and the Job Object tree peak.
- The detached child is not tracked by any Process object: its exit status is never collected by the caller.

## 0.3.0

**ABI changed.** `Options` gained `measure_tree_memory` and `ResourceUsage` gained `tree_peak_memory_bytes`.
Relink every consumer. Source compatibility is kept: both new fields have defaults.

### Added
- `Options::measure_tree_memory` (default `false`). On Linux with cgroup v2 it creates the child's cgroup even
  when no cap is requested, so the peak memory of the whole tree can be read.
- `ResourceUsage::tree_peak_memory_bytes`: the `memory.peak` of that cgroup, read when the child is reaped and
  before the cgroup is removed. `std::nullopt` on Windows, on other POSIX systems, on cgroup v1 hosts, and when
  the kernel does not expose `memory.peak` (Linux 5.19 and later).

### Verified
- Linux, GCC 13.3, Debug, `-Werror`, shared build: `process_tests` and `process_tests_forkpath` (see the
  commit message for counts). The host used for this release has cgroup v1 only, so the value path
  (`tree_peak_memory_bytes` present) is **not exercised**; the tests take the skip branch there.

### Not done
- Windows: the tree peak through the Job Object is not implemented.
- Attribution of an out-of-memory kill: `killed_by_request` still covers only `kill()` and `terminate()`.

## 0.2.0

**ABI changed.** `ExitStatus`, `Result` and `Options` gained members, which changes their layout. Relink every
consumer. The `Process` class itself keeps its pimpl layout, but gained public methods. Source compatibility is kept:
existing code compiles, and the new fields have defaults.

### Added
- `ExitStatus::killed_by_request`: true only when the child died from `kill()`/`terminate()` escalation.
  POSIX: the status shows the signal that was sent. Windows: a forced kill reached a live child and the code is 1.
  Graceful `WM_CLOSE` does not set it. Residual Windows ambiguity: a child that exits with code 1 at the same
  moment as a forced kill is reported as killed.
- `Process::identity()` and `probe_identity()` (`TK4CPP/ProcessAttach.hpp`): pid plus start time, so a recycled pid
  can be told apart. `probe_identity()` is read-only: it sends no signal and waits for nothing.
  Start time: Linux `/proc/<pid>/stat` field 22; Windows creation time as a FILETIME count.
- `Process::resource_usage()` and `Result::resources`: user and system CPU time, peak working set, and peak
  commit (Windows) or peak RSS (POSIX). Direct child only, on every platform.
- `Options::limits` (`ResourceLimits`): `memory_max_bytes` and `cpu_cores` (rate limit, identical on every platform).
  Caps apply to the whole tree. Each cap has an outcome in `Process::limits_status()` / `Result::limits`: enforced,
  or not enforced with the reason. Nothing fails silently. Linux uses cgroup v2 (`memory.max`, `cpu.max`); Windows
  uses Job Object limits and requires a managed tree.
- `Process::child_exited()`: true once the direct child is reaped, before the output pipes are drained.

### Changed
- `Options` validation rejects `memory_max_bytes == 0` and `cpu_cores <= 0` with `InvalidArgument`.
- Doc of the destructor no longer refers to `shutdown()`, which does not exist.
- The tree sweep after the child exits no longer changes the recorded termination request.

### Not done
- Graceful stop for console programs without a window on Windows (CTRL_BREAK). Requires a console constraint
  that was not verified.
- Windows back-end: compiled with MinGW-w64 13.2 under `-Werror` and linked, but not executed (no Wine or Windows host).
- cgroup v2 enforcement: not exercised here (the host has only cgroup v1). The two enforcement tests are skipped on such hosts.

## 3.0.0

### Fixed (defects of 2.x)
- Windows: `CreateProcessW` was given the bare name as application name, which disables PATH search (`cmd.exe` could not start). Executable is now resolved explicitly.
- Windows: an empty argument was dropped from the command line.
- Windows: `bInheritHandles=TRUE` leaked every inheritable handle of the host to the child; now an explicit handle list is used.
- POSIX: `wait()` and `is_running()` both called `waitpid` and could steal each other's status (`ECHILD`). A single monitor thread now owns waiting.
- POSIX: `kill(-pgid)` after the leader was reaped could hit a recycled pgid. Signals are sent only while the zombie is unreaped (`waitid(WNOWAIT)`).
- POSIX: descendants outliving the child kept the pipes open, hanging `wait()` forever; now swept at exit and, failing that, bounded by `output_drain_timeout`.
- POSIX: child inherited the host's blocked signals and ignored `SIGPIPE`, plus every non-CLOEXEC descriptor.
- POSIX: pipes could land on fd 0-2 if the host had them closed.
- macOS: `POSIX_SPAWN_CLOEXEC_DEFAULT` closed an inherited stdin.
- Capture was silently disabled whenever a callback or file was set; sinks are now independent.
- Output files were re-opened on every chunk; now opened once, natively (UTF-8 paths on Windows).
- Tests used `assert` (compiled out in Release). Replaced by a framework-free suite with a cross-platform helper child.

### Changed (API break)
- C++23; `start()`/`wait()`/`run_sync()` return `std::expected`; `Result::success` is now a method; `ExitStatus` replaces the magic `-999`; callbacks take `std::string_view`; `manage_process_tree` → `TreePolicy`.
- `terminate()` blocks until the child is gone.

### Added
- stdin pipe, `on_exit`, `std::stop_token` cancellation, `unset_environment`/`inherit_environment`, `kill_tree_on_exit`, `output_drain_timeout`, truncation/incomplete flags, `duration`, `tree_managed()`.
- fork/exec backend for platforms without `posix_spawn_file_actions_addchdir_np`; Windows `WM_CLOSE` graceful stop; shared-library export macros; sanitizer option.
