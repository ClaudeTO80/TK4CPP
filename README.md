# TK4CPP — Toolkit 4 C++

[![CI](https://github.com/ClaudeTO80/TK4CPP/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/ClaudeTO80/TK4CPP/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/github/license/ClaudeTO80/TK4CPP)](LICENSE)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C?logo=c%2B%2B&logoColor=white)](https://en.cppreference.com/w/cpp/23)
[![CMake ≥ 3.23](https://img.shields.io/badge/CMake-%E2%89%A5%203.23-064F8C?logo=cmake&logoColor=white)](https://cmake.org)
[![Platforms](https://img.shields.io/badge/platforms-Linux%20%7C%20Windows%20%7C%20macOS-lightgrey)](#build)
[![Version](https://img.shields.io/badge/version-1.7.0-blue)](CMakeLists.txt)
[![Status](https://img.shields.io/badge/status-early%20development-orange)](#build-status)
[![Last commit](https://img.shields.io/github/last-commit/ClaudeTO80/TK4CPP)](https://github.com/ClaudeTO80/TK4CPP/commits/main)

TK4CPP is a modular, cross-compiler C++ framework. It offers high-level, easy-to-use APIs on top of
optimised low-level implementations. Some modules are written from scratch, others are consistent,
modern-C++ wrappers around well-known third-party libraries (spdlog, libxml2, libzip, jwt-cpp).

Every module is a separate CMake component with its own namespace, can be enabled or disabled
independently, and is built as a shared library, a static library, or both.

> **Status: early development (1.7.0).** APIs may still change. See [Build status](#build-status)
> for what has actually been verified.

- Language: C++23 (`std::expected`, `std::jthread`, ...)
- Build system: CMake ≥ 3.23, with `find_package(TK4CPP)` support
- License: MIT (see [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md))

## Contents

- [Modules](#modules)
- [Getting the sources](#getting-the-sources)
- [Build](#build)
- [Build status](#build-status)
- [Using TK4CPP in your project](#using-tk4cpp-in-your-project)
- [Module guide](#module-guide)
- [Repository layout](#repository-layout)
- [Adding a module](#adding-a-module)
- [Conventions](#conventions)
- [Third-party software](#third-party-software)
- [License](#license)

## Modules

| Module    | CMake option             | Namespace          | Purpose |
| --------- | ------------------------ | ------------------ | ------- |
| `Utility` | `TK4CPP_BUILD_UTILITY`   | `TK4CPP::Utility`  | Typed `Value` / `Properties`, file and folder helpers, `Version`, UUID v4/v6/v7 (random octets from `Crypto` when it is built, otherwise `std::random_device`), system information |
| `JSON`    | `TK4CPP_BUILD_JSON`      | `TK4CPP::JSON`     | Backend-independent JSON value, parser and serializer; backend chosen with `TK4CPP_JSON_BACKEND` (`JSONCPP` default, `PICOJSON` or `NLOHMANN`) |
| `CSV`     | `TK4CPP_BUILD_CSV`       | `TK4CPP::CSV`      | CSV table with optional header: parse, write, cell access by index or column name; parsing by rapidcsv (`3rdParty/rapidcsv`), writing by the module |
| `JWT`     | `TK4CPP_BUILD_JWT`       | `TK4CPP::JWT`      | JSON Web Tokens on top of jwt-cpp: HS256 (`JWTHandler`, shared secret); asymmetric EdDSA, ES256, RS256 and PS256 with key ids, rotation and revocation (`Signer`, `Verifier`, `RevocationList`); operator login with username and password (`OperatorDirectory`, `OperatorLogin`) |
| `Crypto`  | `TK4CPP_BUILD_CRYPTO`    | `TK4CPP::Crypto`   | SHA-256 (one-shot and streaming), HMAC-SHA256, HKDF-SHA256, random bytes, constant-time comparison and secure wipe; signatures with Ed25519, ECDSA P-256 and RSA 2048 bits or more (PKCS#1 v1.5 and PSS, SHA-256); PBKDF2-SHA256 password hashing; OpenSSL 3 is not exposed in the headers |
| `XML`     | `TK4CPP_BUILD_XML`       | `TK4CPP::XML`      | XML documents: abstract interfaces plus a backend chosen with `TK4CPP_XML_BACKEND` (`LIBXML2` default or `TINYXML2`) |
| `Encode`  | `TK4CPP_BUILD_ENCODE`    | `TK4CPP::Encode`   | Base64 and URL percent-encoding codecs with incremental, stream, file and folder support |
| `PropertiesFile` | `TK4CPP_BUILD_PROPERTIESFILE` | `TK4CPP::PropertiesFile` | Java-style `.properties` files: parse, read typed values, edit, merge and save, preserving comments and layout |
| `Sampling` | `TK4CPP_BUILD_SAMPLING` | `TK4CPP::Sampling` | Sobol low-discrepancy sequence in 1 to 11 dimensions (Gray-code construction, Joe-Kuo style direction numbers); no dependencies |
| `DB`      | `TK4CPP_BUILD_DB`        | `TK4CPP::DB`       | Backend-independent database access: connections, named parameters, result sets and transactions; record exchange with CSV, JSON and XML: `RecordDocument` (base, text, files and copy between formats), `CsvDocument` (`Formats/CsvDocument.h`), `JsonDocument` (`Formats/JsonDocument.h`), `XmlDocument` (`Formats/XmlDocument.h`, needs the libxml2 backend of XML); each format is built only when its module is built (`TK4CPP_BUILD_CSV`, `_JSON`, `_XML`), and `TK4CPP/DB/Features.h` reports which ones are present; the insert and select helpers in `RecordIO.h` need no format; backend chosen with `TK4CPP_DB_BACKEND` (`SOCI`, SQLite3 driver, and the PostgreSQL driver with `TK4CPP_DB_POSTGRESQL=ON`, which needs libpq) |
| `Logging` | `TK4CPP_BUILD_LOGGING`   | `TK4CPP::Logging`  | spdlog-based logging with observers and notifications |
| `Process` | `TK4CPP_BUILD_PROCESS`   | `TK4CPP::Process`  | Cross-platform child-process execution (no shell), output capture, process-tree ownership |
| `Thread`  | `TK4CPP_BUILD_THREAD`    | `TK4CPP::TP`       | Prioritised, dynamically scaling thread pool with typed events (headers under `TK4CPP/ThreadPool/`) |
| `Zip`     | `TK4CPP_BUILD_ZIP`       | `Zip`              | C++23 RAII wrapper around libzip with a high-level one-call API (headers under `ZipWrapper/`) |
| `Scheduler` | `TK4CPP_BUILD_SCHEDULER` | `TK4CPP::Scheduler` | Quartz-style job scheduler (cron, interval and one-shot triggers, UTC) with SQLite persistence and a ThreadPool executor; execution-id nonce from `Crypto` when it is built |

Reserved but **not present in the tree yet**: `DataLayer`, `Chart`, `ArgsParse`, `Lua` (off by
default when it arrives). They are already listed in the root `CMakeLists.txt`; a module is
only configured when its directory exists under `modules/`.

Hard dependencies between modules (declared in the root `CMakeLists.txt`; configuration fails with a
message when a required module is disabled):

| Module | Requires |
| ------ | -------- |
| `Utility` | `Thread`; `Crypto` (optional, when `TK4CPP_BUILD_CRYPTO` is ON) |
| `XML` | `Utility` |
| `Scheduler` | `Thread`; `Crypto` (optional, when `TK4CPP_BUILD_CRYPTO` is ON) |

## Getting the sources

Third-party libraries are Git submodules in `3rdParty/`:

```sh
git clone --recurse-submodules https://github.com/ClaudeTO80/TK4CPP.git
# or, in an existing clone:
git submodule update --init --recursive
```

| Submodule             | Used by   | Needed |
| --------------------- | --------- | ------ |
| `3rdParty/jwt-cpp`    | `JWT`     | always when `JWT` is built (header-only) |
| `3rdParty/nlohmann-json` | `JWT`  | always when `JWT` is built (header-only): the JSON traits that jwt-cpp uses in this module |
| `3rdParty/spdlog`     | `Logging` | unless `TK4CPP_LOGGING_USE_SYSTEM_SPDLOG=ON` (header-only) |
| `3rdParty/libxml2`    | `XML`     | only when no suitable system libxml2 ≥ 2.9 is found (see [XML](#xml)) |
| `3rdParty/tinyxml2`   | `XML`     | only with `TK4CPP_XML_BACKEND=TINYXML2`, when no system tinyxml2 is found (see [XML](#xml)) |
| `3rdParty/libzip`     | `Zip`     | only when no suitable installed libzip ≥ 1.11 is found (see [Zip](#zip)) |

Without the submodules the configure step fails (for example `Logging: bundled spdlog not found`).

## Build

Requirements:

- CMake ≥ 3.23 and Ninja (the presets use Ninja)
- A C++23 compiler with a standard library that ships `<expected>` and `std::stop_token`
  (verified: GCC 13.3; GCC 13+, MSVC 2022 and Clang with a recent libc++ are the intended targets)
- OpenSSL development files (`JWT`)

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
```

Equivalent without presets:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Presets (`CMakePresets.json`): `debug` (warnings as errors), `release`, `debug-clang`, `static`
(static libraries only), `docs`, `msvc` (Visual Studio 2022, Windows only).

### Options

| Option | Default | Meaning |
| ------ | ------- | ------- |
| `TK4CPP_BUILD_SHARED` | `ON` (follows `BUILD_SHARED_LIBS` when set) | Build shared libraries |
| `TK4CPP_BUILD_STATIC` | `ON` (follows `BUILD_SHARED_LIBS` when set) | Build static libraries |
| `TK4CPP_BUILD_<MODULE>` | `ON` (`Lua`: `OFF`) | Enable one module, e.g. `TK4CPP_BUILD_JWT=OFF` |
| `TK4CPP_BUILD_TESTS` | `ON` when top-level | GoogleTest suites (system package, otherwise v1.15.2 is downloaded) |
| `TK4CPP_BUILD_DOCS` | `OFF` | Doxygen target `docs` (defined in `docs/CMakeLists.txt`; needs Doxygen and Graphviz) |
| `TK4CPP_INSTALL` | `ON` when top-level | Generate install rules and the CMake package |
| `TK4CPP_CXX_STANDARD` | `23` | `20` or `23` (only `23` has been exercised) |
| `TK4CPP_WARNINGS_AS_ERRORS` | `OFF` | `-Werror` / `/WX` |
| `TK4CPP_THIRD_PARTY_FOLDER` | `<source>/3rdParty` | Where bundled third-party sources live |

Library naming when both variants are built: the shared library is `TK4CPP::<Module>`, the static
one `TK4CPP::<Module>_static`. When only one variant is built it owns the plain name.

Module-specific options:

| Option | Module | Meaning |
| ------ | ------ | ------- |
| `TK4CPP_XML_BACKEND` = `LIBXML2` \| `TINYXML2` | XML | Parser behind `TK4CPP::XML` (default `LIBXML2`); only the chosen one is compiled |
| `TK4CPP_TINYXML2_SOURCE` = `AUTO` \| `SYSTEM` \| `VENDORED` | XML | Where tinyxml2 comes from with the `TINYXML2` backend (default `AUTO`) |
| `TK4CPP_LIBXML2_SOURCE` = `AUTO` \| `SYSTEM` \| `VENDORED` | XML | Where libxml2 comes from (default `AUTO`) |
| `TK4CPP_LIBXML2_ROOT`, `_DIR`, `_INCLUDE_DIR`, `_LIBRARY`, `_STATIC_LIB`, `_EXTRA_LIBS` | XML | Use a pre-installed libxml2, see [XML](#xml) |
| `TK4CPP_LIBZIP_SOURCE` = `AUTO` \| `SYSTEM` \| `VENDORED` | Zip | Where libzip comes from (default `AUTO`) |
| `TK4CPP_LIBZIP_ROOT`, `_DIR`, `_INCLUDE_DIR`, `_LIBRARY`, `_EXTRA_LIBS` | Zip | Use a pre-installed libzip, see [Zip](#zip) |
| `TK4CPP_LOGGING_USE_SYSTEM_SPDLOG` | Logging | Use `find_package(spdlog)` instead of the bundled copy |
| `TK4CPP_LOGGING_BUILD_TESTS`, `_BUILD_EXAMPLES`, `_INSTALL` | Logging | Per-module switches |
| `TK4CPP_PROCESS_SANITIZE` | Process | e.g. `address;undefined` or `thread` (GCC/Clang) |
| `TK4CPP_PROCESS_BUILD_TESTS`, `_BUILD_EXAMPLES`, `_INSTALL` | Process | Per-module switches |
| `TK4CPP_ZIP_BUILD_STATIC`, `_BUILD_SHARED`, `_BUILD_TESTS`, `_BUILD_EXAMPLES`, `_BUILD_DOCS`, `_INSTALL` | Zip | Per-module switches |

## Build status

Continuous integration (`.github/workflows/ci.yml`) builds and tests every push to `main` and every
pull request on Linux (GCC, Clang), Windows (MinGW-w64) and macOS (AppleClang), with
`TK4CPP_WARNINGS_AS_ERRORS=ON`. The badge at the top shows the current result.

The blocks below are dated and refer to earlier branches. They are kept as history; they are not a
statement about `main` today. The most recent run is listed first.

Verified locally on **2026-12-09** (branch `feature/db-io`, release 1.5.1, Ubuntu 24.04, GCC 13.3,
Debug, `-Werror`, Ninja): full configuration with tests, **364 of 364 ctest tests pass**. Further runs
of the same day cover TinyXML2 (344 of 344), CSV only (213 of 213), DB only (118 of 118) and a shared
Logging + Process build (32 of 32). A shared install was checked from a consumer without
`LD_LIBRARY_PATH`. Not verified: Clang, MSVC, Windows, macOS, sanitizers and the Doxygen build.

Verified locally on **2026-12-06** (branch `chore/module-status-logging-packaging`, based on `dbe6ef7`):
Ubuntu 24.04, GCC 13.3, CMake 3.28.3, Ninja 1.11.1, Release, static libraries only, tests on,
`TK4CPP_BUILD_XML=OFF`, `TK4CPP_BUILD_ZIP=OFF`. Initialised submodules: `spdlog`, `jsoncpp`, `picojson`,
`nlohmann-json`, `tinyxml2`, `jwt-cpp`. Not initialised: `libxml2` and `libzip`.

Verified locally on **2026-12-06**: Ubuntu 24.04, GCC 13.3, CMake 3.28.3, Ninja 1.11.1, Release,
`TK4CPP_BUILD_XML=OFF`, shared and static libraries, tests on. Modules configured:
`Logging;Thread;Utility;JWT;Encode;JSON;Process;Zip;Scheduler`.

| Step | Result |
| ---- | ------ |
| Build, libzip vendored (`3rdParty/libzip`, `TK4CPP_LIBZIP_SOURCE=AUTO` with nothing installed) | all steps built, 0 errors |
| Build, libzip 1.12.1 installed (`TK4CPP_LIBZIP_SOURCE=AUTO` finds it) | all steps built, 0 errors |
| `ctest` | **184 of 184 tests pass** in each of the two libzip configurations |
| Installed package, consumer projects | `find_package(TK4CPP REQUIRED COMPONENTS Logging Process JSON Encode)` and `COMPONENTS Scheduler Zip` configure and build; a `Zip` consumer links `TK4CPP::Zip_static` and `TK4CPP::Zip_shared`, runs and writes an archive |
| JSON backends | `PICOJSON` and `NLOHMANN`: 35 of 36 JSON tests pass, the 36th is skipped by design (`DeepNestingLimitIsBackendDependent`); checked earlier on the static, XML- and Zip-off configuration |
| Dependency check | `TK4CPP_BUILD_THREAD=OFF` with `TK4CPP_BUILD_UTILITY=ON` fails at configure time with a message naming the missing module |

Not verified: `TK4CPP_BUILD_XML=ON` in this run, `TK4CPP_LOGGING_USE_SYSTEM_SPDLOG=ON`, a
`find_package(TK4CPP COMPONENTS Scheduler)` consumer on a shared-only install, sanitizers, Windows,
macOS and Clang. The full run from 2026-10-27 (commit `34069e8`) is not repeated here.

XML module, re-verified on **2026-12-06** (commit `cb16464`, GCC 13.3, CMake 3.28.3, Ninja, Linux):
`TK4CPP_XML_tests` runs 28 GoogleTest cases, and all of them pass with the `TINYXML2` backend (static,
shared, with the system tinyxml2 11.0.0, and in a Debug build with AddressSanitizer and UBSan, with no
reports) and with the default `LIBXML2` backend (static). An external project built against the installed
package with `find_package(TK4CPP COMPONENTS XML)` compiles and runs. These are GoogleTest cases, not ctest entries.

**Not verified locally:** Windows, macOS, Clang (Clang 18 with libstdc++ 13 cannot compile the Thread
module, which lacks `std::expected`; see [TODO](TODO.md)), `TK4CPP_CXX_STANDARD=20`, sanitizer builds, the
Doxygen build, and the CMake presets other than the plain configuration above.

Known limitations:

- Through the aggregate package, `Zip` provides `TK4CPP::Zip_static` and `TK4CPP::Zip_shared` only; the
  `TK4CPP::Zip` alias is created by `TK4CPP_ZipConfig.cmake`, which the aggregate does not load.
- The vendored libzip is built without any crypto backend (`ENABLE_OPENSSL=OFF`), so AES-protected
  archives need an installed libzip built with OpenSSL, see [Zip](#zip).
- The `docs` target is defined in `docs/CMakeLists.txt` and needs Doxygen and Graphviz. The Doxygen
  build has not been run in the verification described above, so it is unverified.
- `JWT` (HS256, `JWTHandler`) needs a signing key set with `JWTHandler::setSecretKey()` before use; without one,
  tokens cannot be created or validated. The asymmetric API (`Token.h`, `Login.h`) needs no shared secret. It is
  verified on Linux with GCC 13.3 only, see [JWT](#jwt) and [Crypto](#crypto).
- The `TINYXML2` backend writes UTF-8 only; `setEncoding()` changes the encoding name in the XML
  declaration and nothing else.

## Using TK4CPP in your project

### Installed package

```sh
cmake --install build --prefix /opt/tk4cpp
```

```cmake
find_package(TK4CPP REQUIRED COMPONENTS Utility Encode Thread)
target_link_libraries(app PRIVATE TK4CPP::Utility TK4CPP::Encode)   # *_static for the static variant
```

Without `COMPONENTS`, every installed module is loaded. `TK4CPP::<Module>` is the shared library
when both variants were built, and `TK4CPP::<Module>_static` the static one.

The modules are loaded through the aggregate package, and the consumer projects checked in
[Build status](#build-status) cover `Logging`, `Process`, `JSON`, `Encode`, `Scheduler` and `Zip`.
With `Zip`, use `TK4CPP::Zip_static` or `TK4CPP::Zip_shared`, because the `TK4CPP::Zip` alias is only
created by the package config of `Zip` itself:

```cmake
find_package(TK4CPP REQUIRED COMPONENTS Zip)
target_link_libraries(app PRIVATE TK4CPP::Zip_static)
```

Installed `Zip` needs libzip ≥ 1.11 found by `find_package(libzip)` when it was built against an
installed libzip; with the vendored copy the only dependencies are its own (ZLIB, BZip2, LibLZMA).

### In-tree

```cmake
add_subdirectory(TK4CPP)        # or FetchContent_Declare / FetchContent_MakeAvailable
target_link_libraries(app PRIVATE TK4CPP::Utility TK4CPP::Process)
```

The same `TK4CPP::<Module>` aliases exist in-tree.

## Module guide

### Utility

Namespace `TK4CPP::Utility`, headers in `TK4CPP/Utility/`.

- `Value`, `Properties`, `Property`, `Serializable`: typed, variant-based values and property sets
  (`Value.hpp`, `Properties.hpp`), with `TypeError` / `ConversionError` / `FileError` exceptions
  and `FileArtifact` for file-backed values.
- `FileHandler`: file operations with write and copy behaviours (`WriteBehavior`, `CopyBehavior`).
- `FolderHandler`: folder operations with `FolderFilter`, `CopyOptions`, `FolderStats`, `FolderDiff`.
  `FolderFilter` also selects by several name globs, exclusions, substring, case folding, kind, size range and
  modification/creation date range; `find(path, filter, std::stop_token, maxResults)` is a cancellable, capped search
  that never follows symbolic links.
- Search helpers: `globMatch`/`containsText` (`Glob.hpp`, `?` is one UTF-8 code point, linear-time), `formatSize`/`parseSize`
  (`SizeFormat.hpp`, binary, decimal and IEC units), `parseTimestamp` (`TimeParse.hpp`, `7d` or `YYYY-MM-DD[THH:MM[:SS]]`),
  `probeFile` (`FileStat.hpp`, one lstat plus creation time via `statx` on Linux and `st_birthtime` on macOS; unavailable on
  Windows), UTF-8 helpers (`Utf8.hpp`).
- `UUIDHandler`: `Generate_V4()`, `Generate_V6()`, `Generate_V7()`.
- `Version`: four-component version (`create(major, minor, patch, tweak)`, comparison).
- `System`: `freeMemory()`, `physicalCores()`, `logicalCores()`.

```cpp
#include <TK4CPP/Utility/UUIDHandler.h>
#include <TK4CPP/Utility/Version.h>

auto id = TK4CPP::Utility::UUIDHandler::Generate_V7();
auto v  = TK4CPP::Utility::Version::create(1, 2, 3, 0);   // std::shared_ptr<Version>
```

`modules/Utility/wip/` holds work-in-progress files that are not part of the build.

### JWT

Namespace `TK4CPP::JWT`, header `TK4CPP/JWT/JWTHandler.h`. A static-only `JWTHandler` creates and
validates HS256 tokens: `setSecretKey(key)`, `hasSecretKey()`, `clearSecretKey()`,
`create(user, roles[, duration])`, `validate(token[, issuer][, claims])`, `getUser(token)`,
`setTokenDuration(...)`, `setIssuer(issuer)`, `issuer()`, `tokenId(token)`, `issuedAt(token)`.

Every token written by `create()` carries `iat` (issue time, whole seconds), `nbf` and `exp`, a random 128-bit `jti`
(32 hexadecimal characters) and `iss`. The issuer is `auth0` until `setIssuer()` changes it; it must be non-empty and at
most 256 characters, and `setIssuer()` returns `false` otherwise. `validate(token, issuer)` checks `iss` only when an
issuer is passed. `tokenId()` and `issuedAt()` read the claims without checking the signature: call `validate()` first
when the values decide anything. Tokens created before `iat` and `jti` were added have neither claim.

The module builds jwt-cpp with the nlohmann-json traits and `JWT_DISABLE_PICOJSON`, so it does not include
picojson. Before 2026-12-13 it included jwt-cpp's picojson, which defines `PICOJSON_USE_INT64`; a program that
also used the picojson backend of `TK4CPP::JSON` then had two incompatible definitions of `picojson::value`,
and `Signer::issue` threw `std::runtime_error` (`"0"`). The fix is in `main` (commit `6304d81`).

```cpp
#include <TK4CPP/JWT/JWTHandler.h>
using TK4CPP::JWT::JWTHandler;

// The key comes from outside the program (secret store, environment, protected file).
// It must be at least JWTHandler::minSecretKeyBytes (32) bytes long.
if (auto r = JWTHandler::setSecretKey(secretFromYourStore); !r)
    { /* r.error() is KeyError::Empty or KeyError::TooShort */ }

auto token = JWTHandler::create("alice", {"admin", "dev"}, std::chrono::minutes(15));
if (JWTHandler::validate(token)) { auto user = JWTHandler::getUser(token); }
```

Key rotation with key ids (`kid`), keeping old keys valid until they are removed:

```cpp
JWTHandler::addSigningKey("2026-12", newSecret);   // new tokens carry kid "2026-12"
JWTHandler::removeSigningKey("2026-06");           // tokens signed with the old key stop validating

auto key = JWTHandler::generateSecretKey();        // OpenSSL CSPRNG, 32 bytes by default
auto sub = JWTHandler::deriveSecretKey(master, salt, "tk4cpp-jwt-v1", 32);   // HKDF-SHA256

// Key from a file readable only by its owner (POSIX; mode 0600, not a symbolic link, at most 4096 bytes).
JWTHandler::setSecretKeyFromFile("/etc/myapp/jwt.key");

// Memory of the key: locked in RAM and excluded from core dumps (Linux). Require rejects a key that cannot be protected.
JWTHandler::setKeyMemoryPolicy(TK4CPP::JWT::KeyMemoryPolicy::Require);
auto r = JWTHandler::setSecretKey(secretFromYourStore);
if (!r && r.error() == TK4CPP::JWT::KeyError::MemoryLockFailed)
{
    // Raise RLIMIT_MEMLOCK or grant CAP_IPC_LOCK, then retry.
}
bool locked = JWTHandler::isSigningKeyLocked();
```

> **Security notes:** the module never embeds a key. The keys are wiped from memory when they are
> replaced or removed, once no copy remains. On POSIX systems each key sits in its own page, locked in RAM
> with `mlock` and excluded from core dumps with `MADV_DONTDUMP` (Linux) under the default `BestEffort`
> policy; `KeyMemoryPolicy::Require` makes either failure a rejection. Locking is limited by `RLIMIT_MEMLOCK`
> for processes without `CAP_IPC_LOCK`. Signatures are compared in constant time (`CRYPTO_memcmp`).
> Changing the key invalidates every token signed with the previous one. `create()` throws
> `std::logic_error` when no key is set, and `validate()` rejects every token in that state. The
> legacy key from `setSecretKey()` has the empty id: tokens it signs have no `kid` header, and it stays
> valid until `removeSigningKey("")` is called. The key can also come from a file that only its owner can read (POSIX). The module needs OpenSSL 3.0 or newer and C++23.

#### Asymmetric tokens and operator login

Headers `TK4CPP/JWT/Token.h` and `TK4CPP/JWT/Login.h`. The issuer holds the private key. Each service that checks
tokens holds only the public key, so it cannot issue them. The algorithm is bound to each key when the key is
registered: a token whose `alg` header names another algorithm is refused, including `none` and HS256 with a
public key as the secret. Every token carries `iss`, `sub`, `aud`, `jti`, `iat`, `nbf`, `exp` and `roles`;
`Verifier` requires all of them and checks the issuer, the audience and the times, with a clock skew of at most
300 s. The longest lifetime is 24 h.

```cpp
#include <TK4CPP/JWT/Token.h>
#include <TK4CPP/Crypto/Crypto.h>
namespace jwt = TK4CPP::JWT;
namespace crypto = TK4CPP::Crypto;

// Issuer: error handling omitted; every call returns std::expected.
auto priv   = crypto::generatePrivateKey(crypto::KeyType::EcP256).value();
auto signer = jwt::Signer::create("https://auth.example.com").value();
signer.addKey("2026-12", priv, jwt::Algorithm::ES256);
signer.setActiveKey("2026-12");

jwt::Claims claims;
claims.subject  = "alice";
claims.audience = {"peacock-agent"};
claims.roles    = {"operator"};
auto token = signer.issue(claims, std::chrono::minutes(15), std::chrono::system_clock::now()).value();

// Service: public key only.
jwt::VerifierOptions opts;
opts.issuer   = "https://auth.example.com";
opts.audience = "peacock-agent";
auto verifier = jwt::Verifier::create(opts).value();
verifier.addKey("2026-12", priv.publicKey().value(), jwt::Algorithm::ES256);
auto checked = verifier.verify(token, std::chrono::system_clock::now());   // Claims on success
```

Revocation: `RevocationList::revoke(jti, exp)` marks one token until its expiry, and
`Verifier::setRevocationList()` makes `verify()` refuse it. The list is shared and thread-safe.

Operator login exchanges a username and a password for a token. Passwords are stored as PBKDF2-SHA256 hashes
(600 000 iterations by default), in the PHC string format. An unknown user and a wrong password give the same
error, and the time spent is the same, because a decoy hash is checked for unknown names.

```cpp
auto dir = std::make_shared<jwt::OperatorDirectory>();
dir->addOperator("alice", "correct horse battery", {"operator"});   // error when the name is invalid or taken

jwt::LoginPolicy policy;            // 15-minute tokens; 5 failures lock the name out for 15 minutes
policy.audience = "peacock-agent";
auto login = jwt::OperatorLogin::create(dir, signer, policy).value();
auto token2 = login->login("alice", "correct horse battery", std::chrono::system_clock::now());
```

`OperatorDirectory::serialize()` and `OperatorDirectory::parse()` read and write the account list as text. The
lockout is per username, including names that do not exist. Tracked names are capped at 10 000; past that limit
the oldest unlocked entries are evicted, so the cap is not strict.

jwt-cpp is an implementation detail: none of its headers is part of the public API.

### Crypto

Namespace `TK4CPP::Crypto`, headers `TK4CPP/Crypto/Signature.h` (signatures and keys) and
`TK4CPP/Crypto/Password.h` (password hashing); `TK4CPP/Crypto/Crypto.h` includes both and the earlier hashing
and random-byte functions. Every function returns `Result<T>`, which is `std::expected<T, Error>`.

- Keys: `generatePrivateKey(KeyType, rsaBits)`, `loadPrivateKeyPem()`, `loadPublicKeyPem()`,
  `PrivateKey::publicKey()`. PEM files with a passphrase are refused; RSA below 2048 bits and EC curves other
  than P-256 are refused.
- Signatures: `sign(scheme, key, data)` and `verify(scheme, key, data, signature)`. ECDSA signatures are the
  raw `r || s` form of 64 bytes, as JOSE requires; `verify()` returns `false` for a signature of the wrong
  length. A scheme that does not match the key type returns `InvalidKey`.
- Passwords: `hashPassword()`, `verifyPassword()` and `passwordNeedsRehash()` use PBKDF2-SHA256 in the PHC
  string format `$pbkdf2-sha256$i=<n>$<salt>$<hash>`.

```cpp
#include <TK4CPP/Crypto/Crypto.h>
#include <vector>
namespace crypto = TK4CPP::Crypto;

std::vector<std::byte> data{std::byte{'h'}, std::byte{'i'}};   // any bytes
auto key = crypto::generatePrivateKey(crypto::KeyType::Ed25519).value();
auto sig = crypto::sign(crypto::SignatureScheme::Ed25519, key, data).value();
bool ok  = crypto::verify(crypto::SignatureScheme::Ed25519, key.publicKey().value(), data, sig).value();

auto hash  = crypto::hashPassword("secret").value();   // 600 000 iterations by default
bool match = crypto::verifyPassword("secret", hash).value();
```

### XML

Namespace `TK4CPP::XML`, headers in `TK4CPP/XML/`. Abstract interfaces (`IXmlDocument`,
`IXmlElement`, `IXmlAttribute`) and an `XMLManager` helper. Two backends implement the interfaces, and
exactly one is compiled, chosen at configure time with `TK4CPP_XML_BACKEND`:

| `TK4CPP_XML_BACKEND` | Classes | Header | Options |
| -------------------- | ------- | ------ | ------- |
| `LIBXML2` (default) | `LibXml2Document`, `LibXml2Element`, `LibXml2Attribute` | `TK4CPP/XML/XmlLibxml2.h` | `TK4CPP_LIBXML2_*`, see below |
| `TINYXML2` | `TinyXml2Document`, `TinyXml2Element`, `TinyXml2Attribute` | `TK4CPP/XML/XmlTinyXml2.h` | `TK4CPP_TINYXML2_SOURCE` |

Neither libxml2 nor tinyxml2 is part of the public API: no header of either library is installed or
included by the public headers. Both backends ignore external entities and never load them over the
network.

```sh
cmake -S . -B build -DTK4CPP_XML_BACKEND=TINYXML2
```

```cpp
#include <TK4CPP/XML/XmlTinyXml2.h>

auto doc = TK4CPP::XML::TinyXml2Document::create("People");
doc->root()->appendChild("Person")->setAttribute("name", "Alice");
std::string xml = doc->saveToString();
```

The two backends differ in these points:

- `TINYXML2` writes UTF-8 only. `setEncoding()` changes the name in the declaration and nothing else;
  libxml2 transcodes the output to the declared encoding.
- `TINYXML2` checks names with a built-in, ASCII-based check of the XML Name production. libxml2 uses
  its own validation.

tinyxml2 selection (`TK4CPP_TINYXML2_SOURCE`, `TINYXML2` backend only):

| Value | Behaviour |
| ----- | --------- |
| `AUTO` (default) | system tinyxml2 if `find_package(tinyxml2 CONFIG)` finds it, otherwise `3rdParty/tinyxml2` |
| `SYSTEM` | system package only, error if missing |
| `VENDORED` | always the bundled copy (built statically, symbols kept private on Linux) |

libxml2 selection (`TK4CPP_LIBXML2_SOURCE`, `LIBXML2` backend):

| Value | Behaviour |
| ----- | --------- |
| `AUTO` (default) | system libxml2 ≥ 2.9 if found, otherwise `3rdParty/libxml2` |
| `SYSTEM` | system package only, error if missing |
| `VENDORED` | always the bundled copy (built statically, symbols kept private on Linux) |

Using a libxml2 you built and installed yourself (never falls back to the system or vendored copy):

| Option | Meaning |
| ------ | ------- |
| `TK4CPP_LIBXML2_ROOT` | Installation prefix. Uses the CMake package files in it; if there are none, looks for `libxml/xmlversion.h` and the library below that prefix only |
| `TK4CPP_LIBXML2_DIR` | Directory containing `libxml2-config.cmake` (same as `-DLibXml2_DIR=...`) |
| `TK4CPP_LIBXML2_INCLUDE_DIR` + `TK4CPP_LIBXML2_LIBRARY` | Explicit include directory (the one containing `libxml/`) and library file; must be given together, no package file is used |
| `TK4CPP_LIBXML2_STATIC_LIB` | With the explicit pair: the library is static (defines `LIBXML_STATIC`) |
| `TK4CPP_LIBXML2_EXTRA_LIBS` | With the explicit pair: extra libraries a static libxml2 needs (`z;iconv;lzma`, ...) |

```sh
cmake -S . -B build -DTK4CPP_LIBXML2_ROOT=/opt/libxml2
cmake -S . -B build -DTK4CPP_LIBXML2_INCLUDE_DIR=/opt/libxml2/include/libxml2 \
                    -DTK4CPP_LIBXML2_LIBRARY=/opt/libxml2/lib/libxml2.so
```

Combining these options with `TK4CPP_LIBXML2_SOURCE=VENDORED` is an error. A consumer of the *static*
XML library has to find the same parser again (`CMAKE_PREFIX_PATH`, `LibXml2_DIR`, `tinyxml2_DIR`, ...).
`modules/XML/old/` holds code from before the current backends; it is not built.

### Encode

Namespace `TK4CPP::Encode`, headers `Base64.h`, `UrlEncoding.h`, `Io.h`, `Error.h`.

- `Base64`: standard and URL-safe alphabets, `Padding::{Required, Optional, None}`, `Base64::urlSafe()`
  preset (JWT style), one-shot and incremental `Encoder` / `Decoder`.
- `UrlEncoding`: percent-encoding with `Mode::Component` and `Mode::Form`, incremental
  `Encoder` / `Decoder`.
- `Io.h`: the `StreamCodec` base adds stream, file and folder processing (`FileOptions`,
  `FolderOptions`, `FolderReport`).
- Errors are returned through `std::expected<T, Error>` with a typed `ErrorCode`.

```cpp
#include <TK4CPP/Encode/Base64.h>
#include <TK4CPP/Encode/UrlEncoding.h>
using namespace TK4CPP::Encode;

std::string enc = Base64::encodeDefault("Hello, TK4CPP!");     // "SGVsbG8sIFRLNENQUCE="
if (auto dec = Base64{}.decodeToString(enc)) { /* *dec == "Hello, TK4CPP!" */ }

auto q = UrlEncoding::encode("a b&c", UrlEncoding::Mode::Component);   // "a%20b%26c"
```

A complete example is in `modules/Encode/examples/main.cpp`.

### JSON

Namespace `TK4CPP::JSON`, headers in `TK4CPP/JSON/`: `Json.h` for `parse` and `serialize`, `Value.h`
for the value type, `Error.h` for `ErrorCode`. Exactly one parser backend is compiled into the module,
chosen at configure time with `TK4CPP_JSON_BACKEND`:

- `JSONCPP` (default): jsoncpp, compiled from `3rdParty/jsoncpp`.
- `PICOJSON`: header-only, from `3rdParty/picojson`.
- `NLOHMANN`: header-only, from `3rdParty/nlohmann-json`.

All backends accept strict RFC 8259 JSON. Where they differ, `Json.h` says so: jsoncpp rejects
documents nested more than 1000 levels and the other two do not, and the precision of very large
integers depends on the backend. Backend headers are private and not installed.

```cpp
#include <TK4CPP/JSON/Json.h>

auto doc = TK4CPP::JSON::parse(R"({"name":"tk4cpp"})");
if (doc) {
    std::string text = TK4CPP::JSON::serialize(*doc, {.pretty = true});
}
```

### Logging

Namespace `TK4CPP::Logging`, headers in `TK4CPP/Logging/` (include `LogLayer.h` for everything).
A thread-safe `LogManager` singleton on top of spdlog:

- `LogConfig` describes sinks and levels (`LogConfig::consoleOnly(level)`), `SinkConfig::Type` selects
  the sink kind; asynchronous mode is supported.
- `init(config)` throws on failure; `tryInit(config)` returns `std::expected<void, LogError>`.
  If `getLogger()` is called first, the manager initialises itself with `consoleOnly()`.
- `getLogger(name)` returns a `std::shared_ptr<spdlog::logger>`; `setLevel`, `setGlobalLevel`,
  `flushAll`, `shutdown`.
- Observers: `makeObserver()` / `subscribeLog()` deliver `LogNotification` records to callbacks
  (filtered by level and logger name); `subscribeSystem()` reports lifecycle events.
- `ScopedLogContext` and the `LL_GET_LOGGER` / `LL_LOG` macro family for source-located logging.
- `spdlog` is exposed in the public headers. The bundled copy is installed under a private prefix
  (`include/tk4cpp/3rdParty`) so it never collides with a system spdlog.

```cpp
#include <TK4CPP/Logging/LogLayer.h>
using namespace TK4CPP::Logging;

LogManager::instance().init(LogConfig::consoleOnly());
LL_GET_LOGGER("app")->info("hello {}", 42);
LogManager::instance().shutdown();
```

The module also builds standalone (it honours the `TK4CPP_*` variables when defined and has its own
defaults otherwise) and installs a `tk4cpp_Logging.pc` pkg-config file.

### Process

Namespace `TK4CPP::Process`, header `TK4CPP/Process.hpp`. Cross-platform child-process execution for
C++23, no third-party dependencies, no shell. See [modules/Process/README.md](modules/Process/README.md)
for the full behaviour notes and [modules/Process/CHANGELOG.md](modules/Process/CHANGELOG.md).

| Platform | Spawn | Tree ownership | Graceful stop |
| -------- | ----- | -------------- | ------------- |
| Linux / macOS / BSD | `posix_spawn` (fork/exec fallback) | process group | `SIGTERM` → `SIGKILL` |
| Windows | `CreateProcessW` + explicit handle list | Job Object | `WM_CLOSE` → `TerminateJobObject` |

Highlights: `std::expected` API with typed `ErrorCode` (a non-zero exit is not an error), thread-safe
lifecycle (`start`, `wait`, `wait_for`, `terminate`, `kill`), concurrent stdout/stderr draining with
callback / file / bounded in-memory sinks, `StdinMode::{Null, Inherit, Pipe}`, `run_sync()` with
timeout and `std::stop_token` cancellation, optional sanitizer builds.

```cpp
#include <TK4CPP/Process.hpp>
using namespace TK4CPP::Process;

Options opt;
opt.on_stdout = [](std::string_view chunk) { /* stream */ };
auto r = Process::run_sync("git", {"status", "--short"}, std::chrono::seconds(10), opt);
if (!r)                 { /* could not launch: r.error().code / .message */ }
else if (r->timed_out)  { /* killed after 10 s */ }
else if (!r->success()) { /* r->status.code or r->status.signal */ }
```

### Thread

Namespace `TK4CPP::TP`, headers in `TK4CPP/ThreadPool/`, CMake target `TK4CPP::Thread`. A prioritised,
dynamically scaling thread pool with typed event notifications and no third-party dependencies. See
[modules/Thread/README.md](modules/Thread/README.md) for the migration notes from the former Poco
based version.

- Priorities (`Low/Normal/High`), strict FIFO among equal priorities.
- Dynamic scaling between `minThreads` and `maxThreads`; idle workers retire after `idleTimeout`.
- `std::expected<..., SubmitError>` submission (`submit`, `submitWithFuture`), bounded queue with
  `OverflowPolicy::Reject` or `Block`.
- Cancellation via `ITask::cancel()`, `std::stop_token` and `shutdownNow()`.
- Per-pool `EventBus` (RAII `Connection`) with task, worker and pool events, plus the observers
  `PoolLogger`, `MetricsCollector`, `RetryHandler` and `FileLogger`.

```cpp
#include <TK4CPP/ThreadPool/ThreadPool.h>
using namespace TK4CPP::TP;

ThreadPool pool(ThreadPoolConfig::cpuBound());
pool.start();
if (auto f = pool.submitWithFuture([] { return 42; }, "answer", Priority::High)) { int v = f->get(); }
pool.shutdown();
```

Event handlers run synchronously on the emitting thread and may run concurrently; do not call
`shutdown()` from a pool thread. The Windows export path (`TK4CPP_TP_API`) is covered by CI only.

### Scheduler

Namespace `TK4CPP::Scheduler`, headers in `TK4CPP/Scheduler/`. Quartz-style job scheduling in UTC:
cron, interval and one-shot triggers (`CronExpression`, `Trigger`), a `JobScheduler` that runs jobs on
the `Thread` module's pool through `ThreadPoolAdapter`, and two job stores: `RamJobStore` (in memory)
and `SqliteJobStore` (persistent across restarts and crashes). Building it needs the SQLite3 development
files (`find_package(SQLite3)`). Usage, persistence semantics and the test list are in
[modules/Scheduler/README.md](modules/Scheduler/README.md).

### Zip

Namespace `Zip`, headers `ZipWrapper/Zip.h` (core RAII layer: `Archive`, `Entry`, `File`, `Source`) and
`ZipWrapper/HighLevel.h` (one call per task). CMake targets: `TK4CPP::Zip` (default flavour),
`TK4CPP::Zip_static`, `TK4CPP::Zip_shared`, plus the legacy alias `ZipWrapper::ZipWrapper`.
The full manual lives in `modules/Zip/docs/` (Doxygen) and the module README
[modules/Zip/README.md](modules/Zip/README.md).

- Recursive archiving with include/exclude patterns, deterministic output, progress and cancellation,
  optional verification before the result replaces anything.
- Transparent AES password protection with no silent downgrade; password-free listing.
- Safe extraction: absolute paths, `..` components and symlink escapes are refused.
- Capabilities are detectable at run time because they depend on how libzip was built.

libzip ≥ 1.11 comes from one of two places (`TK4CPP_LIBZIP_SOURCE`):

| Value | Behaviour |
| ----- | --------- |
| `AUTO` (default) | an installed libzip when found, otherwise `3rdParty/libzip` |
| `SYSTEM` | an installed libzip only, error if missing |
| `VENDORED` | always the bundled copy (built statically, without any crypto backend) |

To use an installed libzip, pass `-DCMAKE_PREFIX_PATH=<prefix>` or one of `TK4CPP_LIBZIP_ROOT`,
`TK4CPP_LIBZIP_DIR`, or `TK4CPP_LIBZIP_INCLUDE_DIR` + `TK4CPP_LIBZIP_LIBRARY`
(+ `TK4CPP_LIBZIP_EXTRA_LIBS`). Combining these with `VENDORED` is an error.

AES encryption needs a libzip built with OpenSSL (or another crypto backend), which the vendored copy
does not have. Build and install your own and point the module at it:

```sh
cmake -S 3rdParty/libzip -B build-libzip -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
      -DENABLE_OPENSSL=ON -DBUILD_TOOLS=OFF -DBUILD_REGRESS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_DOC=OFF \
      -DCMAKE_INSTALL_PREFIX=/opt/libzip
cmake --build build-libzip && cmake --install build-libzip
cmake -S . -B build -DTK4CPP_LIBZIP_SOURCE=SYSTEM -DTK4CPP_LIBZIP_ROOT=/opt/libzip
```

ZIP encryption protects contents only (names, sizes and dates stay visible) and the library has not
been security-audited; read `modules/Zip/docs/security.md` before relying on it.

## Releases

A push to `main` that changes the `VERSION` of `project()` in the root `CMakeLists.txt` starts the
release workflow (`.github/workflows/release.yml`) when that version has no `vX.Y.Z` tag yet. The
workflow builds and tests every compiler and build type, then publishes the GitHub release `vX.Y.Z`
with the archives and release notes generated from the git log since the previous tag. `CHANGELOG.md`
is written by hand and is not the source of those notes.

## Repository layout

```
.github/workflows/        ci.yml (build + test matrix), docs.yml (Doxygen to GitHub Pages)
CMakeLists.txt            root: options, module list, install and package config
CMakePresets.json         debug, release, debug-clang, static, docs, msvc
cmake/
  TK4CPPModule.cmake      tk4cpp_add_module(), tk4cpp_add_tests(), tk4cpp_target_defaults()
  TK4CPPConfig.cmake.in   aggregate find_package(TK4CPP) config
modules/<Name>/           one directory per module
  CMakeLists.txt
  include/TK4CPP/<Name>/  public headers
  src/                    implementation and private headers
  tests/                  GoogleTest suites (some modules: test/)
  examples/               optional examples
3rdParty/                 submodules: jwt-cpp, libxml2, libzip, spdlog, tinyxml2
LICENSE
THIRD_PARTY_NOTICES.md
```

Deviations from the pattern: `Thread` keeps its headers under `include/TK4CPP/ThreadPool/`,
`Process` has a single header `include/TK4CPP/Process.hpp`, and `Zip` uses `include/ZipWrapper/`.

## Adding a module

1. Create `modules/<Name>/` with `include/TK4CPP/<Name>/`, `src/` and, optionally, `tests/`.
2. Write `modules/<Name>/CMakeLists.txt` calling `tk4cpp_add_module(NAME <Name> SOURCES ...)`
   (see `modules/JWT` for a small one, `modules/XML` for one with a private dependency). It builds the
   shared and/or static libraries, the `TK4CPP::<Name>` aliases, the install rules, the package
   `Deps` file, and generates `TK4CPP/<Name>/Export.h` with the `TK4CPP_<NAME>_EXPORT` macro.
3. Add `<Name>` to `TK4CPP_KNOWN_MODULES` in the root `CMakeLists.txt` (the order is the dependency
   order) and, if it needs other modules, set `TK4CPP_MODULE_DEPENDS_<NAME>`.
4. Decorate every public non-template class and function with `TK4CPP_<NAME>_EXPORT`. Symbols are
   hidden by default (`-fvisibility=hidden`), so an undecorated class cannot be used from the shared
   library on Linux.
5. For tests, create `tests/CMakeLists.txt` that calls `tk4cpp_add_tests(MODULE <Name> SOURCES ...)`
   and link only against targets that exist (`TK4CPP::<Name>`).

## Conventions

- Source comments are in English, Doxygen style (`@file`, `@brief`, `@param`, `@return`, `@throws`).
- Public headers live under `include/TK4CPP/<Module>/`; the namespace is `TK4CPP::<Module>`.
- Prefer `std::expected<T, Error>` for recoverable errors in new code; exceptions are used where the
  module documents them.
- Warnings: `-Wall -Wextra -Wpedantic` (`/W4 /permissive- /utf-8` on MSVC).

## Third-party software

| Library | Used by | License |
| ------- | ------- | ------- |
| [jwt-cpp](https://github.com/Thalhammer/jwt-cpp) (+ picojson) | `JWT` | MIT (picojson: BSD-2-Clause) |
| [jsoncpp](https://github.com/open-source-parsers/jsoncpp) | `JSON` (default backend) | Public Domain or MIT |
| [picojson](https://github.com/kazuho/picojson) | `JSON` (`PICOJSON` backend) | BSD-2-Clause |
| [nlohmann/json](https://github.com/nlohmann/json) | `JSON` (`NLOHMANN` backend) | MIT |
| [libxml2](https://gitlab.gnome.org/GNOME/libxml2) | `XML` (default backend) | MIT |
| [tinyxml2](https://github.com/leethomason/tinyxml2) | `XML` (`TINYXML2` backend) | zlib |
| [spdlog](https://github.com/gabime/spdlog) | `Logging` | MIT |
| [libzip](https://libzip.org) | `Zip` | BSD-3-Clause |
| [SOCI](https://github.com/SOCI/soci) 4.1.4 (+ bundled [fmt](https://github.com/fmtlib/fmt)) | `DB` (`SOCI` backend) | Boost Software License 1.0 (fmt: MIT) |
| [libpq](https://www.postgresql.org/docs/current/libpq.html) (system) | `DB` (`TK4CPP_DB_POSTGRESQL=ON` only) | PostgreSQL License |
| [GoogleTest](https://github.com/google/googletest) 1.15.2 | tests only | BSD-3-Clause |

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), which lists every bundled or linked library.

## License

MIT — see [LICENSE](LICENSE).

## Documentation

The API reference, the algorithm descriptions and the development manual are generated with
Doxygen. Build them locally with `cmake -S . -B build -DTK4CPP_BUILD_DOCS=ON` followed by
`cmake --build build --target docs`; see [`docs/README.md`](docs/README.md) for the details. The
published site is produced by `.github/workflows/docs.yml` on the `gh-pages` branch.

Open items and their closing criteria are listed in [`TODO.md`](TODO.md).
