# CLAUDE.md

Guidance for Claude (and any other contributor) working in this repository. Read it before changing
code or build files. For a user-facing overview, see `README.md`.

## What this repository is

TK4CPP ("Toolkit 4 C++") is a modular C++23 framework built with CMake. Each module under
`modules/<Name>/` is an independent CMake component with its own namespace, exported as
`TK4CPP::<Name>`, and built as a shared library, a static library, or both. Some modules are written
from scratch (Process, Thread, Encode, Utility), others wrap third-party libraries (Logging → spdlog,
XML → libxml2, Zip → libzip, JWT → jwt-cpp).

Version 1.7.0 (declared in `project()` of the root `CMakeLists.txt`; documented as such; several modules are still early development). The repository is mid-integration: several modules were imported
from standalone projects and still carry their old build files. Treat the *Known problems* section
below as authoritative for the state at the time of writing, and re-check before relying on it.

## Working rules

These come from the maintainer's preferences for this project:

1. **Compile and run before declaring anything correct.** A change to code or CMake is not done until
   it has been configured, built and, where tests exist, run. Say exactly what was run.
2. **Be honest about unverified paths.** If something was not built or run (Windows, Clang, shared
   variant, sanitizers, C++20), say so instead of implying it works.
3. **Back qualitative claims with numbers** (tests passed/total, error counts, timings).
4. **Separate test bugs from code bugs.** When a test fails, isolate it (a minimal reproduction, or
   compile the test without the library under test) before changing library code. Several failing
   tests here are stale tests, not library defects.
5. Source comments are **English, Doxygen style** (`@file`, `@brief`, `@param`, `@return`, `@throws`,
   `@note`). Conversation with the maintainer may be in Italian; code and comments stay English.
6. Use **C++23 with `std::expected`** for recoverable errors in new code, and keep **CMake with
   `find_package` support** working for every module you touch (installed package must be usable).
7. Do not edit anything under `3rdParty/` (submodules). Do not commit build directories.

## Environment and commands

Toolchain verified on Ubuntu 24.04: GCC 13.3, CMake 3.28, Ninja 1.11. Clang 20 with libstdc++ 14
(`g++-14`, `libstdc++-14-dev` installed next to `clang-20`) builds and passes the full suite; the CI Clang
job uses that. Clang 18 + libc++ 18 does not provide `std::stop_token` / `std::move_only_function`, and
Clang 18 + libstdc++ 13 does not expose `std::expected` (see Process README). Clang 20 + libc++ 20 also lacks
`std::move_only_function`, so libc++ is not used. The repository requires **CMake ≥ 3.23** (`CMakePresets.json` declares
3.21, which is lower than what the root `CMakeLists.txt` actually needs).

```sh
git submodule update --init --recursive      # jwt-cpp, spdlog, libxml2, libzip (all four are needed for a full build)

# Configuration that builds cleanly today (also with the `debug` preset, i.e. -Werror):
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DTK4CPP_BUILD_TESTS=OFF -DTK4CPP_BUILD_XML=OFF -DTK4CPP_BUILD_ZIP=OFF
cmake --build build

# Build and run the tests that work (static libraries only):
cmake -S . -B build-static -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DTK4CPP_BUILD_SHARED=OFF -DTK4CPP_BUILD_XML=OFF -DTK4CPP_BUILD_ZIP=OFF
cmake --build build-static -k 0              # -k 0: do not stop at the first stale test
ctest --test-dir build-static --output-on-failure
```

The second recipe configures and builds with tests on (the `Thread` test target name is fixed, see problem 1).

Zip needs libzip ≥ 1.11 installed and found by `find_package(libzip 1.11 CONFIG REQUIRED)`; the
`3rdParty/libzip` submodule is not consumed automatically. Build and install it, then pass
`-DCMAKE_PREFIX_PATH=<prefix>`:

```sh
cmake -S 3rdParty/libzip -B build-libzip -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
      -DENABLE_OPENSSL=ON -DBUILD_TOOLS=OFF -DBUILD_REGRESS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_DOC=OFF \
      -DCMAKE_INSTALL_PREFIX=/opt/libzip
cmake --build build-libzip && cmake --install build-libzip
```

Run a single test executable or a subset: `ctest --test-dir build -R <regex> --output-on-failure`.
Test executables land in `build/bin/`.

Presets: `debug` (Ninja, `-Werror`), `release`, `debug-clang`, `static`, `docs`, `msvc` (Windows).
The binary directory is `build/<preset>`.

The root documentation is built with `cmake -S . -B build -DTK4CPP_BUILD_DOCS=ON && cmake --build build --target docs`
(Doxygen 1.9 and Graphviz; see `docs/README.md`). The workflow `.github/workflows/docs.yml` publishes it to the
`gh-pages` branch. `modules/Zip` also has its own Doxyfile and doc build (`TK4CPP_ZIP_BUILD_DOCS`).

## Architecture

### Root build

- `CMakeLists.txt` defines the options, the ordered module list `TK4CPP_KNOWN_MODULES`, the default-off
  list (`Lua`), per-module `TK4CPP_BUILD_<MODULE>` options (created only if `modules/<Name>/` exists),
  GoogleTest discovery (system package first, otherwise FetchContent v1.15.2), `add_subdirectory` of
  each enabled module in list order, and the install of `TK4CPPConfig.cmake`.
- Inter-module dependencies are declared as `TK4CPP_MODULE_DEPENDS_<NAME>`: `XML → Utility`,
  `UTILITY → Thread` and `SCHEDULER → Thread` (2026-12-06). Disabling `Thread` while `Utility` is on now fails at configure time with a clear message.
- Module order matters: it is the dependency order, and `TK4CPP_BUILT_MODULES` (a global property)
  is filled in that order for the installed `TK4CPPConfig.cmake`.

### `cmake/TK4CPPModule.cmake`

- `tk4cpp_add_module(NAME ... SOURCES ... MODULE_DEPENDS ... PUBLIC_LINK ... PRIVATE_LINK ...
  PUBLIC_PACKAGES ... PRIVATE_PACKAGES ... PRIVATE_SYSTEM_INCLUDES ... EXCLUDE_HEADERS ...
  STATIC_ONLY_INSTALL_TARGETS ...)` is the canonical way to define a module. It creates the targets
  `TK4CPP_<Name>` (shared, or the only variant) and `TK4CPP_<Name>_static` with aliases
  `TK4CPP::<Name>` / `TK4CPP::<Name>_static`; sets hidden visibility, PIC, `-Wall -Wextra -Wpedantic`
  (`/W4 /permissive- /utf-8`); generates `<build>/include/TK4CPP/<Name>/Export.h` with
  `generate_export_header(BASE_NAME TK4CPP_<NAME>)`; defines `TK4CPP_<NAME>_EXPORTS` when building the
  shared library and `TK4CPP_<NAME>_STATIC_DEFINE` (PUBLIC) for the static one; writes install rules,
  `TK4CPP_<Name>Targets.cmake` and `TK4CPP_<Name>Deps.cmake`; and adds `tests/` if it has a
  `CMakeLists.txt`.
- `tk4cpp_add_tests(MODULE <Name> SOURCES ... LINK ...)` builds one GoogleTest executable
  `TK4CPP_<Name>_tests` linked to `TK4CPP::<Name>` (the shared one if both exist) and `GTest::gtest_main`,
  and registers cases with `gtest_discover_tests`.
- `tk4cpp_target_defaults(<target>)` applies the warning flags and `-Werror` / `/WX` when
  `TK4CPP_WARNINGS_AS_ERRORS` is on.

### Two kinds of modules

| Kind | Modules | How they build |
| ---- | ------- | -------------- |
| Framework-native | Utility, JWT, XML, Encode, Thread, DB | `tk4cpp_add_module(...)`; generated `Export.h`; install handled by the helper; discoverable through `find_package(TK4CPP COMPONENTS ...)` |
| Standalone-style (imported) | Logging, Process, Zip | Own `project()`, own targets, own install and package config; honour `TK4CPP_*` variables when defined, with defaults otherwise; add themselves to `TK4CPP_BUILT_MODULES` manually |

Standalone-style modules emit `TK4CPP_<Name>Deps.cmake` inside the framework (Process since 2026-11-24, Logging on
branch `chore/module-status-logging-packaging`), so the aggregate `find_package(TK4CPP COMPONENTS Logging)` works.
Zip emits it too (2026-12-06, branch `chore/open-points-zip-scheduler-deps`), so `find_package(TK4CPP COMPONENTS Zip)` works (problem 5, closed). When touching these modules keep them
buildable standalone as well as through the root, or convert them to `tk4cpp_add_module` deliberately
and say so.

### Module map

| Module | Namespace | Public headers | Dependencies | Notes |
| ------ | --------- | -------------- | ------------ | ----- |
| Utility | `TK4CPP::Utility` | `TK4CPP/Utility/*.h, *.hpp` | Thread; Crypto (optional: when `TK4CPP_BUILD_CRYPTO` is ON, UUID random octets come from `randomBytes()` and `TK4CPP_UTILITY_WITH_CRYPTO` is defined) | `Properties.hpp` and `FolderEntry.hpp` are header-only; `wip/` is not built |
| Crypto | `TK4CPP::Crypto` | `TK4CPP/Crypto/{Crypto,Hash,Mac,Kdf,Random,Secure,Error}.h` | OpenSSL 3.0 (private) | SHA-256, HMAC-SHA256, HKDF-SHA256, random bytes, constant-time compare, secure wipe; no OpenSSL types in the public headers |
| DynLib | `TK4CPP::DynLib` | `TK4CPP/DynLib/{DynLib,Error}.h` | none (`dlopen` family on POSIX, `LoadLibraryW` on Windows) | framework-native; `open()` returns `Result<Library>`, `Binding::Now`/`Lazy` on POSIX (ignored on Windows), `symbol()` / `symbolAs<Fn>()`; the Library unloads in its destructor |
| JWT | `TK4CPP::JWT` | `TK4CPP/JWT/{JWTHandler,Token,Login}.h` | Crypto (module, public link); OpenSSL 3.0 (private, for jwt-cpp); jwt-cpp (vendored, private) | Two APIs. `JWTHandler.h`: HS256 only; writes `iat`, a random `jti` and `iss` (from `setIssuer()`, default `auth0`). `Token.h`: asymmetric `Signer`/`Verifier` (EdDSA, ES256, RS256, PS256; the algorithm is bound to each key), `RevocationList` (in memory), `OperatorLogin`. Interoperability with Python cryptography: `-DTK4CPP_JWT_INTEROP_TESTS=ON` |
| XML | `TK4CPP::XML` | `TK4CPP/XML/{XML,XmlLibxml2,doc}.h` | Utility; libxml2 (private) | `doc.h` is not installed; `old/` is not built |
| Encode | `TK4CPP::Encode` | `TK4CPP/Encode/{Base64,UrlEncoding,Io,Error}.h` | none | `StreamCodec<T>` CRTP base in `Io.h` |
| PropertiesFile | `TK4CPP::PropertiesFile` | `TK4CPP/PropertiesFile/{Document,Error}.h` | none | framework-native; Java-style `.properties`, layout preserved on save; `Document` is distinct from `Utility::Properties` |
| Sampling | `TK4CPP::Sampling` | `TK4CPP/Sampling/Sobol.h` | none | framework-native; Sobol sequence, 1 to 11 dimensions, `std::expected` errors |
| Logging | `TK4CPP::Logging` | `TK4CPP/Logging/*.h` | spdlog, Threads | `src/NotificationSink.{h,cpp}` is private; `LogLayer.h` is the umbrella header |
| Process | `TK4CPP::Process` | `TK4CPP/Process.hpp` | Threads | `ProcessPosix.cpp` / `ProcessWin32.cpp`; `TK4CPP_PROCESS_FORCE_FORK` selects the fork path in tests |
| Thread | `TK4CPP::TP` | `TK4CPP/ThreadPool/*.h` | Threads | CMake target is `TK4CPP::Thread`; macro is `TK4CPP_TP_API` |
| Zip | `Zip` | `ZipWrapper/{Zip,HighLevel,Export}.h` | libzip ≥ 1.11 |
| JSON | `TK4CPP::JSON` | `TK4CPP/JSON/{Json,Value,Error}.h` | none (jsoncpp, picojson or nlohmann/json, chosen by `TK4CPP_JSON_BACKEND`, private) | framework-native |
| CSV | `TK4CPP::CSV` | `TK4CPP/CSV/{Table,Error}.h` | none (rapidcsv for parsing, vendored in `3rdParty/rapidcsv`, private; writing is done by the module) | framework-native; header-only dependency compiled as a private backend |
| Scheduler | `TK4CPP::Scheduler` | `TK4CPP/Scheduler/*.h` | Thread; Crypto (optional: when `TK4CPP_BUILD_CRYPTO` is ON, the execution-id nonce comes from `randomBytes()` and `TK4CPP_SCHEDULER_WITH_CRYPTO` is defined); SQLite3 (system package) | framework-native; in the root build since 2026-12-06 | Core RAII layer plus high-level API; `docs/snippets` are built as tests |
| DB | `TK4CPP::DB` | `TK4CPP/DB/{DB,Connection,Value,Error}.h` | none at the API level for the core; the CSV, JSON and XML record formats are optional and compiled only when their module is built (XML also needs `TK4CPP_XML_BACKEND=LIBXML2`); Soci (vendored in `3rdParty/soci`, static, private) and SQLite3 (system) | framework-native; backend chosen with `TK4CPP_DB_BACKEND` (`SOCI`); PostgreSQL driver with `TK4CPP_DB_POSTGRESQL=ON` (libpq, system) |

Naming is not uniform. Watch for these: module `Thread` ↔ namespace `TK4CPP::TP` ↔ directory
`include/TK4CPP/ThreadPool/` ↔ README title "ThreadPool"; module `Zip` ↔ namespace `Zip` ↔ directory
`include/ZipWrapper/`; module `Process` has a single header at `include/TK4CPP/Process.hpp`.

## Conventions for code in this repo

- Namespace `TK4CPP::<Module>`; public headers in `include/TK4CPP/<Module>/`; private headers next to
  the sources in `src/`.
- Every public non-template class or free function in a shared-capable module must carry the module's
  export macro (`TK4CPP_<NAME>_EXPORT`, from the generated `TK4CPP/<Name>/Export.h`). Symbols are
  hidden by default, so a missing macro compiles fine and fails only when linking against the shared
  library on Linux.
- Do not leak third-party headers through public headers unless the module documents it
  (spdlog in Logging and libzip in Zip are the documented exceptions; jwt-cpp and libxml2 are not
  exposed).
- Prefer `std::expected<T, Error>` with an `enum class ErrorCode` for recoverable failures; keep
  exceptions for programming errors or where the module already documents them (`Value`,
  `Properties`, Zip's `Zip::Exception`, `LogManager::init`).
- Doxygen on every public symbol. Zip's doc build treats warnings as errors.
- Use `std::filesystem`, `std::jthread` / `std::stop_token`, and the standard library instead of
  Poco. Poco has been removed from Thread and Logging; `FolderHandler` was written to avoid it.
- Tests are GoogleTest, one executable per module (`TK4CPP_<Name>_tests`), except Process (plain
  executables with a helper program) and Zip (plain executables plus built documentation snippets).

## Known problems (re-verified 2026-11-19, commit `ccedb3d`, GCC 13.3, Linux)

Check each one again before working around it; fixing them is welcome and each fix should be verified
by building and running as described under *Working rules*.

1. **Fixed (re-verified 2026-11-19):** the Thread tests configure and build against `TK4CPP::Thread`;
   the static configuration with tests passes 88 of 88. Still open: `modules/Thread/examples/CMakeLists.txt`
   uses `TK4CPP::ThreadPool`, but the examples directory is not added by `tk4cpp_add_module`, so it is
   dead until wired up. `modules/Thread/ThreadConfig.cmake`, `modules/Thread/cmake/ThreadConfig.cmake{,.in}`
   and `TK4CPPThreadConfig.cmake.in` / `TK4CPP_ThreadConfig.cmake.in` are leftovers of the standalone
   project and are not used by the build.
2. **Fixed (re-verified 2026-11-19):** XML compiles with tests enabled and its tests pass 116 of 116
   (static, Zip off). The `FolderHandler::create` call at `modules/XML/include/TK4CPP/XML/XML.h` is
   resolved. Whether `FolderHandler` should offer a static helper is still an open API question.
3. **Fixed (verified 2026-10-28):** the Utility tests build and pass (Thread+Utility only, static+shared, 50 of 50 ctest entries
   including the new `Glob`, `Utf8`, `SizeFormat`, `TimeParse` and `FindTest` cases). The old stale-test note no longer applies.
4. **Fixed (re-verified 2026-11-19):** the shared-library build with tests configures, compiles and passes
   88 of 88 (Encode and Thread included). The earlier missing `TK4CPP_ENCODE_EXPORT` and `TK4CPP_TP_API`
   link failures do not reproduce on this tree. The export macros should still be reviewed on Windows,
   where they matter, since this has not been verified there.
5. **Fixed 2026-12-06 (Zip on branch `chore/open-points-zip-scheduler-deps`, Logging on `chore/module-status-logging-packaging`, Process 2026-11-24): aggregate package.** The text below is the original description, kept for history. Process now installs `TK4CPP_ProcessDeps.cmake` when it is built inside the framework; verified with a consumer project doing `find_package(TK4CPP REQUIRED COMPONENTS Process Encode)` on a static-only install, and with `process_tests`, `process_tests_forkpath` and `TK4CPP_Encode_tests` (3 of 3 pass, GCC 13.3). The text below still describes Logging and Zip. `TK4CPPConfig.cmake`
   includes `TK4CPP_<Module>Deps.cmake` and `TK4CPP_<Module>Targets.cmake`; these three modules install
   `TK4CPP_<Module>Config.cmake` instead, so `find_package(TK4CPP REQUIRED COMPONENTS Logging)`
   errors with "include could not find requested file TK4CPP_LoggingDeps.cmake". The per-module
   `find_package(TK4CPP_Logging)` also fails by default because the file sits in
   `lib/cmake/TK4CPP/`, not `lib/cmake/TK4CPP_Logging/`; setting `TK4CPP_Logging_DIR` (likewise
   `TK4CPP_Process_DIR`, `TK4CPP_Zip_DIR`) to `<prefix>/lib/cmake/TK4CPP` works (verified with a
   consumer project). `modules/Process` and `modules/Thread` also still ship duplicate `*Config.cmake.in`
   templates with different names; only one of each is used.
6. **Fixed (JWT key injection):** `JWTHandler::setSecretKey()` injects the HS256 key (at least 32 bytes, rejected
   with `std::expected<void, KeyError>` otherwise). No key literal remains in the module. Without a key,
   `create()` throws `std::logic_error` and `validate()` rejects every token. Key ids (`kid`) allow rotation
   (`addSigningKey` / `removeSigningKey`); keys are wiped with `TK4CPP::Crypto::secureWipe`; signatures are compared with
   `TK4CPP::Crypto::constantTimeEqual` through `src/ConstantTime.h`; `generateSecretKey` and `deriveSecretKey` (HKDF) use `TK4CPP::Crypto` (since 2026-12-10); keys
   can come from a `std::span` or an owner-private file (POSIX: owner and mode bits; Windows: owner and access list, see `src/KeyFile.cpp`). Each key sits in its own page mapping, locked with
   `mlock` and excluded from core dumps with `MADV_DONTDUMP` (Linux); `KeyMemoryPolicy::Require` rejects a key when
   either fails. A residue test scans the writable memory of the process (Linux) and checks that the key tail is gone
   after `clearSecretKey()`. Its sensitivity to the wipe is no longer proven: `munmap` removes the bytes too, so removing
   the wipe alone is not caught (mutation M4). A timing test (`TK4CPP_JWT_TIMING=1`) compares first-byte and last-byte
   mismatches with a Welch t-test: the constant-time comparison gives |t| 0.2 to 1.3, the naive positive control about
   2000, threshold 4.5. Verified (GCC 13.3, Linux): Debug `-Werror`, 46 of 46 run as root, with 4 skipped (2 timing,
   2 that need no `CAP_IPC_LOCK`); 48 of 48 as an unprivileged user (2 timing skipped), which exercises the
   `Require` failure path; timing on, 2 of 2; static-only build, 46 of 46; ASan + UBSan + LeakSanitizer, 45 of 45 with
   5 skipped. Under ASan the `VmLck` test is skipped: libasan intercepts `mlock()` and returns 0 without locking.
   Mutations: a naive comparison fails the timing test; no `mlock` and no `MADV_DONTDUMP` each fail their test.
   The HKDF output matches RFC 5869 test case 1, and tokens are accepted by jwt-cpp's HS256 verifier and vice versa.
   Consumers need C++23 and OpenSSL 3.0+. Not verified: Windows, macOS, Clang, C++20.
7. **Fixed 2026-12-06 (`chore/open-points-zip-scheduler-deps`):** `TK4CPP_MODULE_DEPENDS_UTILITY Thread` and `TK4CPP_MODULE_DEPENDS_SCHEDULER Thread` are declared, and Thread precedes Utility in `TK4CPP_KNOWN_MODULES`. Original description: `Utility → Thread` is missing from
   `TK4CPP_MODULE_DEPENDS_*` in the root `CMakeLists.txt`, which only declares `TK4CPP_MODULE_DEPENDS_XML`.
8. **Metadata placeholders (still open, re-verified 2026-11-19).** The root `project()` has
   `HOMEPAGE_URL "https://github.com/OWNER/TK4CPP"`; `THIRD_PARTY_NOTICES.md` now has spdlog and libzip (2026-12-09);
   the `OWNER` placeholder is still open. The version is now 1.7.0 (`project()` in the root `CMakeLists.txt`). The docs workflow publishes to
   `gh-pages`; GitHub Pages must be set to deploy from that branch once.
9. **Unverified:** Windows, macOS, `TK4CPP_CXX_STANDARD=20`, sanitizer builds
   (`TK4CPP_PROCESS_SANITIZE`), the Doxygen builds, the `msvc` and `debug-clang` presets, the `Logging` and `Process`
   standalone builds. Zip is verified on Linux only, with libzip 1.12.1 built from `3rdParty/libzip` (see the table below);
   other libzip versions are not verified.
10. **Fixed 2026-12-06 (`chore/open-points-zip-scheduler-deps`): Scheduler is in the root build** and passes its 47 GoogleTest cases with SQLite3 and Thread. Original description (found 2026-11-24): `modules/Scheduler` exists with its own CMake, but
    `Scheduler` is not in `TK4CPP_KNOWN_MODULES`, so `add_subdirectory` never reaches it and the installed
    `TK4CPPConfig.cmake` does not list it. Its README describes a Quartz-style scheduler with SQLite persistence
    (`SqliteJobStore`) and a ThreadPool executor; none of that was built or tested in this session.

11. **Open (2026-12-26): Windows Process does not classify OOM kills.** The job memory limit is applied (`enforced` is true), but `status.oom_killed` stays false. `oom_kill_is_classified_when_enforced` therefore skips on Windows with that reason. Closing it needs the `JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT` notification through a completion port. Not verified on Windows: the CPU cap test (`cpu_limit_is_enforced`), which now burns real CPU time in `busy-ms`.

### Last verified results

| Check | Result |
| ----- | ------ |
| Process, JSON, Scheduler, Thread: static, tests ON, Debug `-Werror`, GCC 13.3 (2026-12-23) | build OK; ctest 87 of 87 pass; `process_tests` 54 tests, 0 failed, 4 skipped (cgroup v2) |
| Static, tests ON, XML/Zip OFF (2026-11-19, `ccedb3d`) | build OK (67 of 67 steps); ctest 88 of 88 pass |
| Shared, tests ON, XML/Zip OFF (2026-11-19, `ccedb3d`) | build OK; ctest 88 of 88 pass |
| XML + static, tests ON, Zip OFF (2026-11-19, `ccedb3d`) | build OK, 0 errors; ctest 116 of 116 pass |
| Utility without `FileHandlerTest.cpp` | 21 of 21 pass (2026-10-23, not re-run) |
| JWT HS256 claims (branch `feature/jwt-claims-revocation`, 2027-01-01): Debug `-Werror`, GCC 13.3, Ninja, static | build OK, 0 warnings; `TK4CPP_JWT_tests` 96 of 96 pass, 4 skipped (the same 4 as before); 7 new cases for `iat`, `jti`, `setIssuer` and the accessors. Release build gives the same count. Not run: Python interop tests, Clang, Windows, sanitizers |
| DynLib (2026-12-31, `main`): shared and static, Debug `-Werror`, GCC 13.3, Ninja | build OK, 0 warnings; `TK4CPP_DynLib_tests` 15 of 15 in each variant; full baseline ctest with Logging, Thread, Crypto, DynLib, Utility, JWT, JSON, CSV, DB: 513 of 513 pass (5 skipped by the environment) |
| DynLib under Wine 9.0 (2026-12-31): MinGW-w64 GCC 13.2, Debug, static, `TK4CPP_DynLib_tests.exe` | 15 of 15 pass; the Windows `LoadLibraryW` / `GetProcAddress` path is run, not only compiled. Not run on real Windows |
| JWT key file, Windows branch (2026-12-31): standalone harness of `src/KeyFile.cpp` under Wine 9.0, MinGW-w64, `umask 077` | 12 of 12 checks pass: owner-only, owner plus Administrators, Everyone entry (rejected), NULL DACL (rejected), oversized (rejected), missing, directory, symbolic link. Wine's ACL emulation differs from NTFS (without `umask 077` it adds ACEs from the mode bits), so this is not a substitute for a Windows run |
| Utility with Crypto (branch `feature/utility-random-crypto`, 2026-12-10): shared+static Debug `-Werror`, GCC 13.3, Ninja | build OK, 0 warnings; flag `TK4CPP_UTILITY_WITH_CRYPTO` on both UUID objects; Utility gtest binary 49 of 49 pass; ctest 75 of 75 entries pass (Thread, Crypto, Utility built; JWT off; Crypto 25 + Utility 49 + Thread 1) |
| Scheduler with Crypto (branch `feature/utility-random-crypto`, 2026-12-10): shared+static Debug `-Werror`, GCC 13.3, Ninja | build OK, 0 warnings; flag `TK4CPP_SCHEDULER_WITH_CRYPTO` on both objects; ctest 73 of 73 pass (Scheduler 47, Crypto 25, Thread 1) |
| Scheduler without Crypto (`TK4CPP_BUILD_CRYPTO=OFF`), shared+static Debug `-Werror` | build OK; flag absent; ctest 48 of 48 pass (Scheduler 47, Thread 1) |
| Scheduler with Crypto, static only, Debug `-Werror` | build OK; ctest 73 of 73 pass |
| Scheduler installed (both, static-only, no Crypto) + consumer `find_package(TK4CPP COMPONENTS Scheduler)` | configures, links and constructs a `JobScheduler` in all three; `TK4CPP_SchedulerDeps.cmake` loads Crypto only when built with it |
| Utility without Crypto (`TK4CPP_BUILD_CRYPTO=OFF`), shared+static Debug `-Werror` | build OK; flag absent; `randomBytes` absent from the library; Utility gtest binary 49 of 49 pass |
| Utility with Crypto, static only, Debug `-Werror` | build OK; ctest 75 of 75 entries pass |
| Utility installed (both and static-only) + consumer `find_package(TK4CPP COMPONENTS Utility)` | configures, links and generates v4/v7 UUIDs in both variants; `TK4CPP_UtilityDeps.cmake` loads Crypto only when built with it |
| Zip against libzip 1.12.1 built from `3rdParty/libzip` (OpenSSL, GnuTLS, MbedTLS, bzip2, LZMA, zstd off), static, GCC 13.3 | build OK; ctest 11 of 11 pass (2026-11-24, `b162be4`) |
| Process + Encode, static, tests ON | `process_tests`, `process_tests_forkpath`, `TK4CPP_Encode_tests` pass, 3 of 3 (2026-11-24, `b162be4`) |
| Process + Encode installed (static only), consumer project | `find_package(TK4CPP REQUIRED COMPONENTS Process Encode)` configures, builds and links (2026-11-24, `b162be4`) |
| DB (branch `feature/db-module`, 2026-12-07): shared and static, tests ON, GCC 13.3, Ninja | build OK, 0 warnings; ctest 16 of 16 pass in each variant (static also with `-Werror`) |
| DB query builder (branch `feature/db-module`, 2026-12-07): shared, static with `-Werror`, and static with ASan + UBSan, GCC 13.3, Ninja | build OK, 0 warnings; ctest 47 of 47 pass in each variant (16 existing + 31 new) |
| DB query builder, aliases / aggregates / GROUP BY / HAVING / subqueries (branch `feature/db-module`, 2026-12-07): shared, static with `-Werror`, static with ASan + UBSan, GCC 13.3, Ninja | build OK, 0 warnings; ctest 60 of 60 pass in each variant (47 + 13 new) |
| DB, static, ASan + UBSan + LeakSanitizer (RelWithDebInfo) | build OK; 16 of 16 pass, no sanitizer report, no leak |
| DB, static install + external consumer (`find_package(TK4CPP COMPONENTS DB)`) | configures, links and runs against the installed package; SQLite3 is resolved through the export |
| JWT, shared Debug `-Werror`, static Debug `-Werror`, ASan+UBSan (2026-12-08, `main`) | 46/46 (root), 48/48 (unprivileged), 2/2 timing with `TK4CPP_JWT_TIMING=1`, 45/45 ASan; 0 sanitizer reports |
| JWT on `TK4CPP::Crypto` (branch `feature/jwt-use-crypto`, 2026-12-10): shared+static Debug `-Werror`, GCC 13.3, Ninja, root | build OK, 0 warnings; ctest 75 of 75 entries pass, 4 of them skipped (Crypto 25 run, JWT 46 run); timing 2/2 with `TK4CPP_JWT_TIMING=1` |
| JWT on `TK4CPP::Crypto`, static Debug `-Werror`, root / unprivileged (uid 65534) | ctest 75 of 75 entries pass (4 skipped); unprivileged binary 48 passed, 2 skipped (timing) |
| JWT on `TK4CPP::Crypto`, ASan+UBSan (RelWithDebInfo, static) | 45 of 45 JWT tests pass, 5 skipped, 0 sanitizer reports, 0 leaks |
| JWT on `TK4CPP::Crypto`, install (both and static-only) + consumer `find_package(TK4CPP COMPONENTS JWT)` | configures, links and produces a valid HS256 token in both variants |
| DB PostgreSQL (branch `feature/db-postgresql`, 2026-12-30): shared and static with `TK4CPP_DB_POSTGRESQL=ON`, Debug `-Werror`, GCC 13.3, Make; default build without it | shared 124 of 124 and static 124 of 124 with `TK4CPP_TEST_POSTGRESQL` set (PostgreSQL 16.16 on localhost); default 118 of 118 (6 PostgreSQL cases skipped by design) |
| DB 1.5.1 (branch `feature/db-io`, 2026-12-09): full configuration, Debug, `-Werror`, GCC 13.3, Ninja | ctest 364 of 364 pass; TinyXML2 344 of 344; CSV only 213 of 213; DB only 118 of 118; shared Logging + Process 32 of 32 |
| Full suite, Clang 20 + libstdc++ 14, Release, `-Werror`, tests ON (the CI Clang job, 2026-12-26) | build OK, 0 warnings; ctest 613 of 613 pass |
| Full suite, GCC 13.3, Release, `-Werror`, tests ON (the CI GCC job, 2026-12-26) | build OK; ctest 613 of 613 pass (some cases skipped by the environment, e.g. cgroup and `CAP_IPC_LOCK` checks) |
| Balanced profile (Release, `-O2`, sections GC), Clang 20, LTO off | build OK; ctest 613 of 613 pass. Clang with LTO does not link (see `release.yml`) |
| Process on non-Linux POSIX (macOS CI, 2026-12-26): `identity()`, `probe()` and `start_detached()` need `/proc`; their tests skip with that reason. Argument validation (empty executable) is InvalidArgument everywhere |
| Installed package + consumer project | `TK4CPP::Encode` via `find_package(TK4CPP COMPONENTS Utility Encode Thread)` builds and runs; Logging/Process/Zip need the `*_DIR` workaround (2026-10-23, not re-run) |

## Tips for common tasks

- **Adding a module:** follow `README.md` → *Adding a module*; copy `modules/JWT` or `modules/Encode`
  as a template; remember the export macro, the root module list, the test CMake and, if applicable,
  `TK4CPP_MODULE_DEPENDS_<NAME>`. Verify with a configure, a build of both variants, `ctest`, an
  install, and a throwaway consumer project that calls `find_package(TK4CPP COMPONENTS <Name>)`.
- **Changing a public header:** rebuild both the shared and the static variants; a missing export
  macro only shows up in the shared one.
- **Changing Process:** run both `process_tests` and `process_tests_forkpath`; the helper binary
  `process_test_helper` is passed to the tests on the command line.
- **Changing Thread:** event handlers run synchronously on worker threads; keep handlers short and
  thread-safe, never call `shutdown()` from a pool thread, and run the test suite several times
  (about 4 s here) to catch races.
- **Changing Logging:** it works standalone and inside the root; keep both configurations compiling.
  The bundled spdlog headers are public, so installed headers go to `include/tk4cpp/3rdParty`.
- **Changing Zip:** every snippet in `modules/Zip/docs/snippets/` is compiled and run as a test; the
  manual's code and the tests must stay in sync.
- **Changing XML's libxml2 selection logic:** exercise `AUTO`, `SYSTEM`, `VENDORED`, `ROOT`, `DIR` and
  the explicit include/library pair; combining any custom option with `VENDORED` must remain an error.
- **Reporting status:** state the compiler, configuration, and exact commands, plus counts of passed
  and failed tests, and list what was not run.
