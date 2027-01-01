# Changelog

All notable changes to TK4CPP are recorded here, newest first. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); version numbers follow
[Semantic Versioning](https://semver.org/spec/v2.0.0.html) and are declared in `VERSION` of `project()`
in the root `CMakeLists.txt`.

## [Unreleased]

### Added

- **JWT (HS256 `JWTHandler`): issue time, token identifier and configurable issuer.** `create()` now writes an `iat`
  claim and a random 128-bit `jti` (32 hexadecimal characters). `setIssuer()` and `issuer()` set the `iss` value,
  which stays `auth0` by default, so existing callers get the same issuer. `tokenId()` and `issuedAt()` read the two
  claims without checking the signature. Tests: 7 new cases in `JWTHandlerTest.cpp`; the JWT suite passes 96 of 96
  (4 skipped, as before), GCC 13.3, Release and Debug `-Werror`. Not verified: Clang, Windows, the interop tests
  with Python.
- **DB: PostgreSQL driver (option `TK4CPP_DB_POSTGRESQL`, off by default):** the SOCI PostgreSQL driver, linked
  against libpq, used with the driver name `"postgresql"`. Named placeholders are checked against the SQL text
  when the driver has no SQLite handle. Tests in `DbPostgresqlTest.cpp`, run when `TK4CPP_TEST_POSTGRESQL` holds
  a connection string. Verified 2026-12-30, GCC 13.3, Debug `-Werror`, PostgreSQL 16.16 on localhost: shared and
  static with the driver 124 of 124; default build 118 of 118. Not verified: Clang, Windows, macOS, BLOB columns.
- **PropertiesFile (new module):** reads, edits, merges and writes Java-style `.properties` files
  (`TK4CPP::PropertiesFile::Document`). Comments, blank lines and untouched entries are written back unchanged;
  typed access through `as<T>`; atomic save through a temporary file. Option `TK4CPP_BUILD_PROPERTIESFILE`.
  Verified 2026-12-29, GCC 13.3, Debug `-Werror`: 34 of 34 tests pass; same under ASan + UBSan (34 of 34);
  installed package consumed by an external project through `find_package(TK4CPP COMPONENTS PropertiesFile)`.
  Not verified: Clang, Windows, MSVC, cross-check against `java.util.Properties` output.
- **JWT:** interoperability tests with Python cryptography, in both directions for EdDSA, ES256, RS256 and PS256
  (`modules/JWT/tests/interop/`). Off by default: enable with `-DTK4CPP_JWT_INTEROP_TESTS=ON` (needs python3 with
  `cryptography`). Verified 2026-12-12, GCC 13.3, Debug: 4 of 4 `JWTInterop_*` entries pass.
- **JWT:** test `RevocationSurvivesARestartOnlyWhenReplayed`: the revocation list is in memory, and a caller's record
  replayed after a restart restores the revocation.
- **JWT:** the Python interop check also refuses a token with one altered signature byte, for each algorithm.

### Verified

- **JWT, Crypto:** ctest under AddressSanitizer and UndefinedBehaviorSanitizer passes 148 of 148 entries (GCC 13.3, Debug,
  `-Werror`); 5 skipped (memory-lock as root, timing tests without `TK4CPP_JWT_TIMING=1`).
- **Process, JSON, Scheduler (evaluation, 2026-12-23):** GCC 13.3, Debug, `-Werror`, static, tests ON, other modules OFF.
  Configure and build pass; ctest 87 of 87 pass (Thread, JSON, Process, Scheduler). `process_tests` and
  `process_tests_forkpath`: 54 tests, 0 failed checks, 4 skipped (cgroup v2 not available on this host).
  JSON round-trip of finite doubles (`Value{d}` → `serialize` → `parse`, 1,999,562 values): JSONCPP and NLOHMANN are
  bit-exact; PICOJSON turns `-0.0` into `0`. Default backend stays JSONCPP. Scheduler is not needed for the Phase 3
  process pool: its jobs have no execution timeout (see `modules/Scheduler/README.md`).

## [1.7.0] - 2026-12-10

### Added

- **Process 0.5.0 (Windows):** `Process::start_detached()` is implemented. The child starts with `DETACHED_PROCESS`, has no Job Object of the caller's making, and inherits only the handles it is given. Its identity is read from the process handle before the call returns.
- **Process 0.3.0, 0.4.0 (Linux):** `Options::measure_tree_memory`, `ResourceUsage::tree_peak_memory_bytes` (`memory.peak` of the child's cgroup v2), `ExitStatus::oom_killed`, and `start_detached()` with a double fork and a new session.
- **Process 0.5.0 (Windows):** `ResourceUsage::tree_peak_memory_bytes` from the Job Object's `PeakJobMemoryUsed`, when `measure_tree_memory` is set and the tree is owned.

### Changed

- **Process 0.3.0, 0.4.0 (ABI changed):** `Options` and `ExitStatus` gained members, with defaults. Relink dependent code. Source compatibility is kept.
- **Process 0.5.0:** no ABI change over 0.4.0. Documentation of the tree-memory options now describes both platforms.

### Verified

- **Process 0.5.0, Windows:** MinGW-w64 cross-build, Debug, `-Werror`, shared and static. 0 errors, 0 warnings. **Not run:** Wine aborts on this host, so no Windows test has executed.
- **Process 0.5.0, Linux:** GCC 13.3, Debug, `-Werror`, shared and static. `process_tests` and `process_tests_forkpath`: 52 checks, 0 failed, 4 skipped (cgroup v2 tests) in each.
- **Not verified:** cgroup v2 paths (tree peak, OOM classification), Clang, MSVC, C++20.

## [1.6.0] - 2026-12-09

### Added

- **Process 0.2.0:** `ExitStatus::killed_by_request` tells a kill requested by `kill()` or by `terminate()` escalation apart from the child's own end.
- **Process:** `identity()` (pid and start time) and `probe_identity()` in `TK4CPP/ProcessAttach.hpp`. The probe is read-only and reports Alive, Gone, Reused or Unknown, so a recycled pid is not mistaken for the child.
- **Process:** `resource_usage()` and `Result::resources`: CPU time and peak memory of the direct child.
- **Process:** `Options::limits` caps memory and CPU of the whole process tree. Each cap reports whether it is enforced, or why not. Linux uses cgroup v2; Windows uses Job Object limits.
- **Process:** `child_exited()`, true once the direct child is reaped, before its output is drained.

### Changed

- **Process 0.2.0 (ABI changed):** `ExitStatus`, `Result` and `Options` gained members. Relink dependent code. The module version is independent of the repository version.
- **Process:** `Options` rejects a memory cap of 0 and a CPU cap of 0 or less with `InvalidArgument`.

### Fixed

- **Process:** the destructor's documentation no longer refers to `shutdown()`, which does not exist.
- **Process:** the tree sweep after the child exits no longer overwrites the record of how the child was terminated.
- **Process:** the test helper compiles without warnings on Windows.

## [1.5.1] - 2026-12-09

### Added

- **DB:** the CSV, JSON and XML formats are optional. A format is built when its module is built (`TK4CPP_BUILD_CSV`, `_JSON`, `_XML`; XML also needs the libxml2 backend). `TK4CPP/DB/Features.h` defines `TK4CPP_DB_HAS_CSV`, `_JSON` and `_XML` (1 or 0). DB alone, without any format, is a valid build.
- **DB:** `XmlDocument` (`TK4CPP/DB/Formats/XmlDocument.h`), the XML record document. It takes `ImportOptions` and the root and row names at construction, and copies records to and from any other document. Built only with the libxml2 backend.
- **DB:** `JsonDocument` (`TK4CPP/DB/Formats/JsonDocument.h`), the JSON record document. It derives from `RecordDocument`, takes `JSON::SerializeOptions` at construction, and copies records to and from any other document, such as CSV.
- **DB:** record exchange with CSV, JSON and XML through record documents. `RecordDocument` is the base class: a format-neutral record list with `readFromText`/`writeToText`, `readFromFile`/`writeToFile` (atomic write), and `readFrom`/`writeTo` that copy records between documents of any format (reference and `shared_ptr` overloads). `CsvDocument` (`TK4CPP/DB/Formats/CsvDocument.h`) is the first format. Per-column type hints (`ColumnType`, `ImportOptions`) apply to CSV and XML text. `RecordIO.h` keeps the JSON and XML conversions, `insertRecords` (one transaction, rolled back on failure) and `selectRecords`. New error codes: `IoError`, `FormatError`, `ConversionError`. The module still depends on `CSV`, `JSON` and `XML`; XML needs the libxml2 backend.

### Changed

- **DB:** `RecordIO.h` no longer has the JSON and XML functions (`recordsFromJson`, `recordsToJson`, `loadJsonFile`, `saveJsonFile`, `recordsFromXml`, `recordsToXml`, `loadXmlFile`, `saveXmlFile`); use `JsonDocument` and `XmlDocument` instead. `RecordIO.h` keeps `insertRecords` and `selectRecords`. These functions were added earlier in this unreleased cycle and were not part of a release.
- **DB:** with `TK4CPP_XML_BACKEND=TINYXML2` the module configures and builds again; before, it stopped at configure time. In that case the XML format is left out.
- **DB:** the root `CMakeLists.txt` no longer lists CSV, JSON and XML as hard dependencies of DB.

### Fixed

- **Build:** shared libraries of the installed package find their sibling modules without `LD_LIBRARY_PATH`. Shared targets now carry the install RUNPATH `$ORIGIN` (`@loader_path` on macOS). Before, a consumer of the shared install failed to start with "cannot open shared object file" (for example `libTK4CPP_CSV.so.1` for DB).
- **DB:** `XmlDocument` writing with an invalid root name returns FormatError. The libxml2 document class throws for it, and the error check that followed was never reached.

## [1.5.0] - 2026-12-08

### Added

- **CSV:** new module `TK4CPP::CSV`. `Table` holds CSV records with an optional header; it parses and writes text or files (`parse`, `load`, `toString`, `save`), reads and changes cells by index or by column name, and appends or removes rows. Errors are returned as `std::expected<T, Error>`. Parsing and writing use rapidcsv (BSD-3-Clause, `3rdParty/rapidcsv`) as a private backend.
- **CSV:** `ParseOptions::quote` sets a quote character other than `"`. Such input is read by the module's own reader, which follows the same quoting rules as rapidcsv; UTF-16 input is then a `ParseError`.

### Changed

- **CSV:** `load()` reads UTF-8 files from the file stream without copying them into a string first. On a generated 25 MB, 500,000-row file the peak memory fell from 305 MB to 232 MB. Windows-1252 input is still read into memory first.

### Fixed

- **CSV:** a bare carriage return after a quote in the middle of an unquoted cell was accepted silently. It is now a `ParseError`, like any other bare carriage return outside quotes.

## [1.4.0] - 2026-12-08

### Fixed

- **DB:** after a schema change by another connection, `SELECT *` could miss a column that was added. The schema is now reloaded before the next statement is prepared.
- **DB:** a cached SELECT returned values with the column types of the schema it was prepared under. After a schema change (also made by another connection to the same file) a TEXT value could come back as `0`. The cache is now emptied when `PRAGMA schema_version` changes, and cell types follow the storage class SQLite reports.
- **DB:** a placeholder with no value was silently bound as NULL. It is now a `QueryFailed` error that names the parameter, and nothing is run.

### Changed

- **DB:** `Value` has a new alternative, `Blob` (`std::vector<std::byte>`), for BLOB columns and parameters. Code
  that calls `std::visit` on a `Value` must handle it; code that uses `std::get_if` or `holds_alternative` is not
  affected.

### Added

- **DB:** `Update::values(record)` sets one assignment per column of a record, like `Insert::values`.
- **DB:** `Record`: named values of one row. `set()` takes integers, bool, floating point, text, `Blob`, `Value`,
  or an optional of these (empty = NULL). `get<T>(column)` returns `Result<T>` and reports a NULL, a type mismatch
  or an out-of-range integer as an Error, without converting silently.
- **DB:** `toRecords(const ResultSet&)` splits a result into records that share one column list. `Insert::values(record)`
  inserts a record.
- **DB:** BLOB support: BLOB columns and `Blob` parameters are read and written as bytes.
- **DB:** `Transaction` RAII guard (`Transaction::begin(conn)`). It rolls back on destruction unless committed, and it is move-only. `commit()` and `rollback()` return `Result<void>`.
- **DB:** `transaction(conn, work)` helper: commits when `work` returns success, rolls back on error or exception.

## [1.3.0] - 2026-12-08

### Added

- **JWT:** key rotation with key ids. `addSigningKey(kid, key)` makes a new signing key current, and the
  previous keys still validate until `removeSigningKey(kid)`. `create()` writes the `kid` header. Tokens
  with no `kid` use the legacy key set by `setSecretKey()` (empty id).
- **JWT:** `generateSecretKey(bytes)` (OpenSSL `RAND_bytes`) and `deriveSecretKey(master, salt, info, length)`
  (HKDF-SHA256, RFC 5869, OpenSSL `EVP_KDF`).
- **JWT:** `KeyError` values `InvalidKeyId`, `InvalidLength`, `RandomFailure` and `KdfFailure`.
- **JWT:** overloads of `setSecretKey` and `addSigningKey` that take `std::span<const std::byte>`, so the key
  does not need a `std::string` copy in the caller.
- **JWT:** `setSecretKeyFromFile(path)` and `addSigningKeyFromFile(kid, path)` (POSIX only). The file must be a
  regular file owned by the effective user, with no group or other permissions, and no symbolic link. Maximum
  size 4096 bytes. The read buffer is wiped after use. On other platforms they return `KeyError::Unsupported`.
- **JWT:** `KeyError` values `FileError`, `InsecureFile` and `Unsupported`.
- **JWT:** each signing key lives in its own anonymous page mapping on POSIX systems. The mapping is locked in
  RAM with `mlock` and excluded from core dumps with `MADV_DONTDUMP` (Linux), when the policy allows it.
- **JWT:** `KeyMemoryPolicy` (`BestEffort`, the default, or `Require`), set with `setKeyMemoryPolicy()` and read with
  `keyMemoryPolicy()`. Under `Require` a key whose lock or dump exclusion fails is rejected. `isSigningKeyLocked()`
  reports the state of the current key. `KeyError::MemoryLockFailed` is the rejection reason.
- **JWT:** a dudect-style timing test of the signature comparison (Welch t-test, positive control with a naive
  comparison). It runs only when `TK4CPP_JWT_TIMING=1` is set, because timing is sensitive to machine load.

### Changed

- **JWT:** the signature is computed with OpenSSL `EVP_MAC` and compared with `CRYPTO_memcmp`, instead of the
  jwt-cpp comparison loop. Tokens are accepted by jwt-cpp's HS256 verifier and vice versa (tested in both directions).
- **JWT:** key bytes are wiped with `OPENSSL_cleanse` when a key is replaced or removed, once no copy remains.
- **JWT:** requires OpenSSL 3.0 or newer (`find_package(OpenSSL 3.0)`).
- **JWT:** the signature comparison is in `src/ConstantTime.h` (`detail::constantTimeEqual`), a private header, so the
  timing test measures the code that `verify()` runs.
- **JWT:** the `std::string` overloads of `setSecretKey()` and `addSigningKey()` wipe the key text on every return path,
  including the rejection paths. Before, a key rejected for its length was not wiped.
- **JWT:** the residue test scans /proc/self/maps again on every check, because the key page is mapped after the scanner
  is built.
- **JWT:** `validate()` now rethrows `std::bad_alloc` instead of returning `false`.

## [1.2.1] - 2026-12-07

### Changed

- **JWT:** the HS256 signing key is no longer a literal in `JWTHandler.cpp`. Inject it with
  `JWTHandler::setSecretKey()` (at least 32 bytes; `std::expected<void, KeyError>` on rejection).
  `create()` now throws `std::logic_error` when no key is set, and `validate()` rejects every token.
  Tokens signed with the old key `"HiAll"` are rejected by the new build.
- **JWT:** added `hasSecretKey()`, `clearSecretKey()` and `minSecretKeyBytes`.

## [1.2.0] - 2026-12-07

### Added

- `DB` module (`TK4CPP::DB`): backend-independent database access with `IConnection`, named parameters
  (`:name`), `ResultSet` and transactions, all reported through `std::expected`. The backend is chosen with
  `TK4CPP_DB_BACKEND` (`SOCI`, which uses the SQLite3 driver). Soci 4.1.4 is vendored in `3rdParty/soci`
  (Boost Software License 1.0) and linked privately, so no Soci header is part of the public API.
  Requires the SQLite3 development files. Built as shared and static; the static install carries Soci.
- Query builder in `TK4CPP::DB` (`Table`, `Select`, `Insert`, `Update`, `Delete`, `Expr`, `Column`):
  conditions are written with C++ operators (`col >= 18 && !(name == "Bob")`), every value is bound as a
  parameter, `col == Value{}` becomes `IS NULL`, and UPDATE/DELETE without WHERE are rejected unless
  `all()` is called. `execute()` and `query()` run a builder or a `Statement` on any `IConnection`.
- Query builder, second step: table and column aliases (`Table::as`, `Column::as`), aggregates
  (`Column::count/countDistinct/sum/avg/min/max`), `GROUP BY` and `HAVING`, subqueries in `IN`/`NOT IN`,
  `EXISTS`, scalar comparisons and as derived tables (`Select::fromSubquery`), and `JOIN` on aliased tables
  or subqueries. Subquery parameters share the numbering of the outer statement.
- Prepared-statement cache in the Soci backend of `TK4CPP::DB`: a statement is kept per connection (up to 64)
  and reused for the same SQL and parameter names and types. In one transaction, 2.000 inserts take
  about 40% less time (6.6–6.9 ms before, 3.8–4.1 ms after, same machine); autocommit is unchanged.

### Fixed

- `TK4CPP::DB` (Soci backend): cells of columns without a declared type and of expressions, such as
  `COUNT(*)` or `SELECT 1`, are returned as integers and reals, as SQLite stores them, instead of text.

## [1.1.1] - 2026-12-07

### Added

- `Scheduler` is part of the root build: listed in `TK4CPP_KNOWN_MODULES` with
  `TK4CPP_MODULE_DEPENDS_SCHEDULER Thread`. Its 47 GoogleTest cases pass from the root build (static and
  shared) and it installs with the package. Requires the SQLite3 development files.

### Fixed

- `find_package(TK4CPP COMPONENTS Zip)` loads: Zip installs `TK4CPP_ZipDeps.cmake` when built inside the
  framework. With a vendored libzip, `zip.h` and `zipconf.h` are installed too, so `ZipWrapper/Zip.h`
  compiles for consumers.
- `find_package(TK4CPP COMPONENTS Logging)` loads: Logging installs `TK4CPP_LoggingDeps.cmake`.
- Configuration with `TK4CPP_BUILD_THREAD=OFF` and `TK4CPP_BUILD_UTILITY=ON` fails with a clear message.
  The root declares `TK4CPP_MODULE_DEPENDS_UTILITY Thread`, and Thread precedes Utility in the module list.
- Removed the unbuilt Poco-based `modules/Utility/wip/` drafts. No Poco include remains outside `3rdParty/`.

### Changed

- README: build status with verified counts (184 of 184 tests with a vendored or an installed libzip 1.12.1),
  JSON module guide, Scheduler module entry, Zip packaging note.
- TODO, CLAUDE.md and CHANGELOG reflect the verified state: items 1, 3, 5 and 7 are closed.

## [1.1.0] - 2026-12-06

### Added

- **JSON module** (`TK4CPP::JSON`): a backend-independent JSON value, parser and serializer. The backend
  is chosen with `TK4CPP_JSON_BACKEND`: `JSONCPP` (default), `PICOJSON` or `NLOHMANN` (nlohmann/json).
- **tinyxml2 backend for the XML module**: `TinyXml2Document`, `TinyXml2Element` and `TinyXml2Attribute`
  in `TK4CPP/XML/XmlTinyXml2.h`, selected with `TK4CPP_XML_BACKEND=TINYXML2`. tinyxml2 11.0.0 comes from
  the system package or from the new submodule `3rdParty/tinyxml2`, controlled by
  `TK4CPP_TINYXML2_SOURCE` (`AUTO`, `SYSTEM` or `VENDORED`).
- Third-party notice for tinyxml2 in `THIRD_PARTY_NOTICES.md`.
- `CHANGELOG.md`, and a *Releases* section in the README.

### Changed

- The XML module compiles exactly one backend. `TK4CPP_XML_BACKEND` defaults to `LIBXML2`, so existing
  configurations build the same libxml2 implementation as before.
- The CI matrix no longer includes MSVC. Linux (GCC, Clang), Windows (MinGW-w64) and macOS (AppleClang)
  remain.
- The release workflow builds GCC, Clang and MinGW-w64 in four build types. The `balanced` build type is
  Release with `-O2`, link-time optimisation and unused sections removed. The workflow publishes a GitHub
  release when the version of `project()` changes on `main`.

### Fixed

- The version shown in the README badge and status line (`0.1.0`) and in the documentation main page
  (`1.0.0`) now matches the version declared by the project.

## [1.0.0]

The first versioned release (commit `c2ac2fa`, which also added the Doxygen documentation and the GitHub
Pages workflow). It contains the modules listed in the README: `Utility`, `JWT`, `XML` (libxml2),
`Encode`, `Logging`, `Process`, `Thread` and `Zip`. No earlier version is tagged.
