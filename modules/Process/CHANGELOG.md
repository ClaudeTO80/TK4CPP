# Changelog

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
