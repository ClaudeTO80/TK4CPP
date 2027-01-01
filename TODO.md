# TODO

Open items for TK4CPP **1.7.0**. Derived from the *Known problems* section of `CLAUDE.md`
and from `docs/project/ROADMAP.md`. Each item states its closing criterion. Re-check an item
before working on it: some entries were verified on earlier commits.

## High priority

1. ~~**Dependency `Utility → Thread` in the root CMake.**~~ Closed: `TK4CPP_MODULE_DEPENDS_UTILITY Thread`
   is declared in `CMakeLists.txt`, and `Thread` now precedes `Utility` in `TK4CPP_KNOWN_MODULES`. With
   `TK4CPP_BUILD_THREAD=OFF` and `TK4CPP_BUILD_UTILITY=ON`, configuration fails with
   "module Utility requires module Thread" (checked 2026-12-06).
2. ~~**Injectable JWT signing key.**~~ Closed: `JWTHandler::setSecretKey()` injects the key (min. 32 bytes,
   `std::expected` error on rejection); `create()` throws `std::logic_error` and `validate()` rejects tokens when no
   key is set. No key literal remains in the module. Since 1.3.0 each key is locked in RAM and excluded from
   core dumps under `KeyMemoryPolicy` (Linux). The JWT suite passes 46 of 46 as root and 48 of 48 unprivileged
   in Debug with `-Werror`, shared and static, plus 2 of 2 timing tests with `TK4CPP_JWT_TIMING=1`, and
   45 of 45 under ASan + UBSan (GCC 13.3, Linux).
3. ~~**Scheduler in the root build.**~~ Closed: `Scheduler` is listed in `TK4CPP_KNOWN_MODULES` with
   `TK4CPP_MODULE_DEPENDS_SCHEDULER Thread`. Its 47 GoogleTest cases (SQLite persistence and crash
   recovery included) pass in `ctest` from the root build, repeated five times with no failure, and it
   installs with the package. Not run: a shared-only install.

## Medium priority

4. **Metadata placeholders.** Replace `OWNER` in `HOMEPAGE_URL` (root `CMakeLists.txt`) with the
   real owner. Still open. ~~Add spdlog and libzip to `THIRD_PARTY_NOTICES.md`.~~ Done 2026-12-09 (MIT and BSD-3-Clause, checked against the license files in `3rdParty/`).
5. ~~**Aggregate package for Zip.**~~ Closed: Zip installs `TK4CPP_ZipDeps.cmake` inside the framework, so
   `find_package(TK4CPP COMPONENTS Zip)` works without `TK4CPP_Zip_DIR`, with a vendored libzip and with
   libzip 1.12.1 installed (checked 2026-12-06, consumer links `TK4CPP::Zip_static` and `TK4CPP::Zip_shared`).
   Through the aggregate only the `_static` and `_shared` targets exist; the `TK4CPP::Zip` alias comes
   from `TK4CPP_ZipConfig.cmake`. Logging and Process load through the aggregate as well.
   Fixed on the way: the vendored libzip headers `zip.h` and `zipconf.h` were not installed.
6. **Verify Zip with the documented libzip version.** Install libzip 1.11 or newer and run
   `zip_tests` and `zip_highlevel_tests`.
7. ~~**FolderHandler integration.**~~ Closed: `FolderHandler` is compiled into Utility
   (`modules/Utility/CMakeLists.txt`) and covered by `FileHandlerTest.cpp` and `SearchSupportTest.cpp`;
   it has no Poco dependency. The Poco-based `modules/Utility/wip/` drafts were removed.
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
13. **TINYXML2 backend in CI.** The `TK4CPP_XML_BACKEND=TINYXML2` configuration is built only by hand.
    It passes with GCC 13.3 and `TK4CPP_WARNINGS_AS_ERRORS=ON`, but it is not in `ci.yml` and has not
    been built on Windows (MinGW-w64) or macOS. *Closing criterion:* a CI job configures, builds and
    tests it on the platforms where the default backend runs.
14. **Clang builds.** Clang 18 with libstdc++ 13 cannot compile the Thread module (`std::expected`
    is missing; `ThreadPool.h`), so Clang builds of XML and Utility cannot be checked locally. CI
    uses the default `clang++` of the runner; confirm that the Clang job passes and record which
    Clang version it uses.
15. **TINYXML2 output encoding.** The backend writes UTF-8 only and `setEncoding()` changes only the
    declaration. *Closing criterion:* either transcode the output as libxml2 does, or reject encoding
    names other than UTF-8 and US-ASCII.

16. **JWT key memory outside Linux.** `KeyMemoryPolicy::Require` fails on macOS, which has `mlock` but no
    `MADV_DONTDUMP`, and no Windows protection (`VirtualLock`, dump exclusion) is implemented. *Closing criterion:*
    a platform protection for each OS, or documented `BestEffort`-only behaviour there, verified on that OS.
17. **JWT wipe not covered by a test.** Removing `OPENSSL_cleanse` from the key destructor is not caught
    (mutation M4), because `munmap` also removes the bytes. *Closing criterion:* a test-only hook that
    observes the key buffer before release, with a mutation test that fails when the wipe is removed.

## DB record documents (branch `feature/db-io`)

The DB module exchanges records with CSV, JSON and XML through record documents. Done so far:
`RecordDocument` (base, file and text access, copy transfer between formats) and `CsvDocument`.
Still open:

18. ~~**JsonDocument (step 3).**~~ Closed: `JsonDocument` (`Formats/JsonDocument.h`) derives from `RecordDocument` with
    `JSON::SerializeOptions` as configuration; the typed JSON functions and `loadJsonFile`/`saveJsonFile` are removed from
    `RecordIO`. JSON tests live in `DbJsonDocumentTest.cpp` (17 cases), and CSV ↔ JSON copies are tested in both directions
    (checked 2026-12-09: 352 of 352 ctest entries pass, Debug, `-Werror`, shared and static, GCC 13.3).
19. ~~**XmlDocument (step 4).**~~ Closed: `XmlDocument` (`Formats/XmlDocument.h`) derives from `RecordDocument` with
    `ImportOptions` and the root and row names as configuration; the typed XML functions and `loadXmlFile`/`saveXmlFile`
    are removed from `RecordIO`. XML tests live in `DbXmlDocumentTest.cpp` (24 cases). With `TK4CPP_XML_BACKEND=TINYXML2`
    the DB module configures and builds without XML: the source is not compiled and `XmlDocument.h` is not installed
    (checked 2026-12-09: LIBXML2 build 364 of 364 ctest entries pass; TINYXML2 build 344 of 344; Debug, `-Werror`, GCC 13.3).
    Found on the way: an invalid root name made libxml2 throw instead of returning an error; `XmlDocument` now reports
    FormatError.

20. ~~**Optional formats (step 5).**~~ Closed: the CSV, JSON and XML formats of DB follow `TK4CPP_BUILD_CSV`, `_JSON` and
    `_XML` (XML also needs the libxml2 backend). The hard `MODULE_DEPENDS` of DB is gone from the root `CMakeLists.txt`.
    `TK4CPP_DB_HAS_CSV`, `_JSON` and `_XML` are generated in `TK4CPP/DB/Features.h` and installed with the package.
    Checked 2026-12-09 with four configurations, Debug, `-Werror`, GCC 13.3: all formats 364 of 364 ctest entries; TINYXML2
    344 of 344; CSV only 213 of 213; DB alone 118 of 118. The installed packages match their builds, and an external
    consumer of the DB-alone install builds, links and runs with `find_package(TK4CPP COMPONENTS DB)`.

21. ~~**Shared install without RUNPATH between modules.**~~ Closed: shared targets get `INSTALL_RPATH` `$ORIGIN` (`@loader_path` on
    macOS), in the helper `cmake/TK4CPPModule.cmake` for every framework-native module, and in the standalone-style
    Logging, Process and Zip. Before, a consumer of the shared install failed with error 127 unless `LD_LIBRARY_PATH` was set.
    Checked 2026-12-09 on Linux: a consumer of the shared install of all modules builds and runs with `LD_LIBRARY_PATH` unset.
    Each shared library has RUNPATH `[$ORIGIN]`. Retested: all formats 364 of 364, TINYXML2 344 of 344, CSV 213 of 213,
    DB alone 118 of 118; Logging + Process shared 32 of 32; Zip shared builds. macOS not verified.

22. **RecordIO and documents outside GCC/Linux.** Clang with libc++, MSVC, Windows and macOS have not
    run the DB record tests. *Closing criterion:* the DB suite passes on at least one non-GCC configuration.

## DB PostgreSQL driver (branch `feature/db-postgresql`)

30. ~~**PostgreSQL driver as an option.**~~ Closed: `TK4CPP_DB_POSTGRESQL` (default OFF) adds the SOCI PostgreSQL driver
    linked against libpq; the driver name is `"postgresql"`. Named placeholders are checked against the SQL text, since
    only the SQLite handle exposes them. Checked 2026-12-30, GCC 13.3, Debug, `-Werror`, PostgreSQL 16.16 on localhost:
    shared and static with the driver 124 of 124; default build 118 of 118.
31. **PostgreSQL BLOB columns.** Not tested; the cell conversion reads them as text. *Closing criterion:* a test that
    writes and reads a `bytea` value and compares its bytes.
32. **PostgreSQL outside GCC/Linux.** Clang, Windows and macOS are not verified with libpq. *Closing criterion:* the
    `DbPostgresqlTest` suite passes on one of them.

## Asymmetric JWT and operator login

23. **Asymmetric signatures, operator login and password hashing.** Added to `Crypto`: Ed25519, ECDSA P-256 and RSA
    2048 bits or more (PKCS#1 v1.5 and PSS, SHA-256), and PBKDF2-SHA256 password hashing. Added to `JWT`: `Signer` and
    `Verifier` for EdDSA, ES256, RS256 and PS256, `RevocationList`, and `OperatorLogin` with `OperatorDirectory`.
    The algorithm is bound to each key, so the header `alg` cannot select the verifier.
    Checked 2026-12-11: GCC 13.3, Debug, `-Werror`, static, `ctest` 139 of 143 entries pass and 4 are skipped (the
    memory-lock and timing tests, which skip as root and were skipped before too). The Crypto suite alone is 54 of 54
    and the JWT suite 85 of 89, with 4 skipped. The README examples were compiled and run against the built libraries.
    Open, each with its closing criterion:
    - ~~*Interoperability:* tokens issued by `Signer` checked by Python `cryptography`, and the reverse.~~ Closed 2026-12-12:
      `ctest -R JWTInterop` (option `TK4CPP_JWT_INTEROP_TESTS=ON`, Python 3 with `cryptography` 50.0.1) passes 4 of 4 on
      GCC 13.3, Debug, `-Werror`. Both directions pass for EdDSA, ES256, RS256 and PS256. A token with one altered
      signature byte is refused on both sides (the Python side from 2026-12-12).
    - ~~*Sanitizers:* no ASan or UBSan run on the new code.~~ Closed 2026-12-12: `ctest` under ASan + UBSan (GCC 13.3,
      Debug, `-Werror`, static) passes 148 of 148 entries, 5 of them skipped: 3 memory-lock tests (they skip as root) and
      2 timing tests (they need `TK4CPP_JWT_TIMING=1`). Those 5 were not run under sanitizers.
    - *Other configurations:* shared-library builds, Clang, MSVC, Windows, macOS and a `find_package` install check of
      `Crypto` and `JWT` have not been run.
    - *Lockout bound:* `OperatorLogin` tracks at most 10 000 usernames and then evicts unlocked entries, so the bound
      is not strict. *Closing:* a strict bound, or a documented decision to keep this one.
    - *Peacock:* its design document (`docs/Peacock-riepilogo-decisioni.md`, section 2) still describes HS256 only.
      Update it when Peacock moves to this TK4CPP version.
    - *RevocationList persistence (Peacock):* the list is in memory by design (`Token.h`). It has no way to enumerate
      its entries, so a caller that needs revocations across restarts must keep its own record and replay `revoke()`.
      ~~Not tested.~~ Closed 2026-12-12: `TokenSuite.RevocationSurvivesARestartOnlyWhenReplayed` writes a record,
      restarts the verifier and list, shows the token is accepted without replay and refused after it. No export API added.

## Process: cgroup v2 measurement (Peacock)

24. **Tree peak memory, OOM classification and memory caps on cgroup v2.** `Options::measure_tree_memory`,
    `ResourceUsage::tree_peak_memory_bytes`, `ExitStatus::oom_killed` and `Options::limits` (Process 0.3.0 to 0.4.0)
    need cgroup v2 with the `memory` and `cpu` controllers, and Linux 5.19 or later. *Closing criterion:* on such a host,
    tests show the tree peak equals the child's `memory.peak`, a child over `memory_max_bytes` is classified `oom_killed`,
    and the `LimitsStatus` reports `enforced` for both caps. Status 2026-12-12: the host has a cgroup v2 hierarchy at
    `/sys/fs/cgroup/unified`, but its only controller is `hugetlb`. `memory` and `cpu` are bound to cgroup v1, so
    `process_tests` runs 52 checks, 0 failed, and skips the 4 cgroup tests. Still open: run them on a host where
    `memory` and `cpu` are on cgroup v2.

## JWT, JSON and Process fixes (2026-12-13)

25. ~~**Program using `TK4CPP::JSON` (picojson) and `TK4CPP::JWT` threw on token issue.**~~ Closed in `main` (`6304d81`):
    `jwt.h` defined `PICOJSON_USE_INT64` before its copy of picojson, while the picojson backend of `TK4CPP::JSON`
    does not, so the two definitions of `picojson::value` differed (ODR violation). The module now defines
    `JWT_DISABLE_PICOJSON` and uses the nlohmann-json traits; the test target uses the same traits. Verified: JWT suite
    89 passed, 4 skipped, 0 failed (Debug, GCC 13.3, Ninja); `ctest` over JWT, Crypto, JSON and Thread 102 of 102;
    a program that parses JSON and signs and verifies a token in the same binary now works (Peacock `ctest` 17 of 17).
    The earlier hypothesis (an empty `roles` claim) was checked and rejected.
26. ~~**`start_detached` SIGPIPE on the go write.**~~ Closed in `main` (merge commit `b0393e2`, branch
    `fix/start-detached-sigpipe-guard`, commit `5acd609`): the caller no longer dies with SIGPIPE when the child exits
    before the go byte is written, and the test pair `detached_child_exits_when_caller_dies_before_go` and
    `detached_caller_survives_child_death_before_go` pass. Verified: `process_tests` and `process_tests_forkpath`,
    54 tests with 0 failed checks each (4 skipped: cgroup and absolute-helper tests), Debug, GCC 13.3. The mutation with
    the drain removed makes the caller test fail.
27. **Regression test for JWT with the picojson JSON backend.** Item 24 has no permanent test: the reproduction is in
    a scratch program outside the repository, and the JWT test binary does not link `TK4CPP::JSON`. *Closing criterion:*
    a test executable in the JWT or cross-module tests that links `TK4CPP::JSON` with `TK4CPP_JSON_BACKEND=PICOJSON`
    and signs and verifies a token; it must fail when `JWT_DISABLE_PICOJSON` is removed from `Token.cpp`.
28. **`PICOJSON_USE_INT64` consistency.** The picojson backend of `TK4CPP::JSON` does not define `PICOJSON_USE_INT64`,
    while jwt-cpp's picojson does (it is defined by `jwt.h`). The module no longer includes it, so no conflict is known
    today, but any other program that includes jwt-cpp's picojson together with the JSON backend has the same hazard.
    *Closing criterion:* either a single picojson definition shared by both, or a documented rule and a check in CMake.

## Integrazione con Opti++ (Fase 10, 2026-12-26)

Origine: voci 126–131 di `doc/status/TODO.md` di Opti++. Verificato sul branch `feat/opti-external-integration`, GCC 13.3 Debug, `-Werror`, static.

24. ~~**Process: directory e ambiente per esecuzioni concorrenti.**~~ Closed: 8 thread × 20 processi, ciascuno nella propria `working_directory` con una variabile d'ambiente propria, senza scambi di output (`concurrent_runs_keep_working_directory_and_environment_apart`).
25. ~~**Process: output su file senza cattura in RAM.**~~ Closed: 32 MB su `stdout_filepath` con `max_capture_bytes = 0` (`large_stdout_goes_to_file_without_ram_capture`).
26. ~~**Process: albero di processi al timeout.**~~ Closed, with a fix. Found: un discendente che chiama `setsid()` esce dal process group e `killpg()` non lo raggiunge; sopravviveva al timeout. Fix (`ProcessPosix.cpp`, Linux): prima di SIGTERM/SIGKILL si legge l'albero dei discendenti da `/proc/<pid>/stat` e si segnalano anche quelli. Test `timeout_kills_descendant_that_left_the_group`: senza il fix fallisce, con il fix passa.
    - *Limite residuo:* un discendente il cui genitore è già uscito è stato riadottato da init (o da un subreaper) e non si trova dall'albero. Su Linux con cgroup v2 la rimozione è affidabile (`cgroup.kill`), ma questo host non ha cgroup v2 unificato, quindi non verificato qui. Su macOS e Windows il fix non c'è.
27. ~~**Process: sanitizer.**~~ Closed for Linux: `process_tests` con ASan + UBSan, Debug, GCC 13.3: nessun report.
28. ~~**Utility: directory temporanea RAII.**~~ Closed: `TK4CPP::Utility::TempDirectory` (`Utility/TempDirectory.hpp`), creazione atomica con nome casuale, rimozione senza seguire i link simbolici, `keep()` per conservare le directory dei campioni falliti. Test `TempDirectory.*` (5 casi, incluso creazione concorrente di 1000 directory). Header-only.
29. ⬜ **Thread: task che ignora `stop_token`.** `shutdownNow()` attende i task in esecuzione: un task non cooperativo blocca il pool. Verificato solo il caso cooperativo (`shutdown_now_discards_queue_and_stops_running`). *Criterio di chiusura:* decidere se `shutdownNow()` deve avere un limite di attesa, oppure documentare il contratto e lasciare la responsabilità a chi chiama. Opti++ non dipende da questo perché i programmi esterni usano il timeout di `Process`.

## JWT claims: `iat`, `jti`, configurable issuer (branch `feature/jwt-claims-revocation`)

30. ~~**HS256 tokens without issue time, identifier, or configurable issuer.**~~ Closed: `JWTHandler::create()` writes
    `iat` and a random 128-bit `jti`; `setIssuer()` / `issuer()` replace the fixed `auth0` (which stays the default);
    `tokenId()` and `issuedAt()` read the claims. Verified: `TK4CPP_JWT_tests` 96 of 96 pass, 4 skipped, GCC 13.3, Debug `-Werror`.
    *Closing criterion met:* the RWS server checks `iat` and `iss` on every token and refuses tokens of a revoked user
    (see the RWS `TODO.md`, section 3.4).
31. ⬜ **Revocation of single tokens in the HS256 module.** The module keeps no record of issued tokens, so it cannot
    refuse one token before it expires; `jti` is available for a caller that keeps its own list. *Closing criterion:*
    either a revocation list for HS256 tokens, with an expiry per entry, or a documented decision that the caller
    owns the list.
32. ⬜ **Interoperability of the new claims with Python.** `modules/JWT/tests/interop/interop.py` was not run after
    `iat` and `jti` were added. *Closing criterion:* `ctest -R JWTInterop` passes with `TK4CPP_JWT_INTEROP_TESTS=ON`.
