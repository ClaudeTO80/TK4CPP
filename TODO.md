# TODO

Open items for TK4CPP **1.0.0**. Derived from the *Known problems* section of `CLAUDE.md`
and from `docs/project/ROADMAP.md`. Each item states its closing criterion. Re-check an item
before working on it: some entries were verified on earlier commits.

## High priority

1. **Dependency `Utility → Thread` in the root CMake.** Declare `TK4CPP_MODULE_DEPENDS_UTILITY Thread`
   in `CMakeLists.txt`. *Closing criterion:* with `TK4CPP_BUILD_THREAD=OFF` and
   `TK4CPP_BUILD_UTILITY=ON`, configuration fails with a clear message instead of a link error.
2. **Injectable JWT signing key.** `JWTHandler` signs and verifies with the literal `"HiAll"`
   (`modules/JWT/src/JWTHandler.cpp`) and has no key setter. *Closing criterion:* no secret in
   the source; signature and verification tests pass with an external key.
3. **Scheduler in the root build.** `modules/Scheduler` is documented but not listed in
   `TK4CPP_KNOWN_MODULES`, so it is neither built nor installed. Build and test it with SQLite
   persistence. *Closing criterion:* `ctest` runs its tests from the root build.

## Medium priority

4. **Metadata placeholders.** Replace `OWNER` in `HOMEPAGE_URL` (root `CMakeLists.txt`) with the
   real owner, and add spdlog and libzip to `THIRD_PARTY_NOTICES.md`.
5. **Aggregate package for Logging, Process and Zip.** `find_package(TK4CPP REQUIRED COMPONENTS
   Logging)` fails because these modules install `TK4CPP_<Module>Config.cmake` instead of the
   `Deps`/`Targets` pair. *Closing criterion:* the aggregate lookup works without setting `*_DIR`.
6. **Verify Zip with the documented libzip version.** Install libzip 1.11 or newer and run
   `zip_tests` and `zip_highlevel_tests`.
7. **FolderHandler integration.** `FolderHandler` in Utility was excluded for its Poco dependency
   and must be integrated (`modules/Utility/include/TK4CPP/Utility/FolderHandler.hpp`).
8. **Thread examples.** `modules/Thread/examples/CMakeLists.txt` references `TK4CPP::ThreadPool`
   but the directory is never added to the build.
9. **Leftover standalone CMake files.** Remove or unify the duplicate `*Config.cmake.in`
   templates in `modules/Thread` and `modules/Process`.

## Low priority

10. **Verification matrix.** Clang, C++20 (`TK4CPP_CXX_STANDARD=20`), sanitizer builds
    (`TK4CPP_PROCESS_SANITIZE`), the `msvc` and `debug-clang` presets, and Windows/macOS have not
    been run.
11. **Documentation coverage.** Every public symbol must carry Doxygen comments; the documentation
    build must report zero `not documented` warnings. Track the count in the Doxygen log
    (`build/docs/doxygen-warnings.log`).
12. **Zip documentation build.** `modules/Zip/docs` has its own Doxyfile; keep it consistent with
    the root documentation or retire it.
