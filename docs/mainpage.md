# TK4CPP — Toolkit 4 C++ {#mainpage}

TK4CPP is an open source (MIT) C++ framework whose goal is to make everyday C++ development
pleasant at a high level, while providing optimised implementations underneath. Some parts are
written from scratch, others are thin, consistent wrappers around well-established third-party
libraries so that you do not have to learn each library's quirks.

* **Cross-compiler** — built and tested with GCC, Clang, MinGW-w64 and AppleClang.
* **Modular** — every module is an independent library, built as a static library, a shared
  library, or both.
* **CMake first** — configurable with CMake options, consumable with `find_package()`.

Current version: **1.5.0**.

## Modules

| Module | Description |
| ------ | ----------- |
| `Utility` | Typed values and property bags, file helpers, versions, UUIDs, system information |
| `Thread` | Thread pool with tasks, events and observers (`TK4CPP::TP`) |
| `Encode` | Base64 and URL encoding codecs with a streaming base class |
| `Logging` | Logging on top of spdlog, with observers and notifications |
| `Process` | Launching and controlling external processes on POSIX and Windows |
| `JSON` | Backend-independent JSON value, parser and serializer (jsoncpp or picojson) |
| `JWT` | JSON Web Token creation and validation (HS256) |
| `XML` | XML documents: abstract interfaces with a libxml2 or tinyxml2 implementation |
| `Zip` | RAII and high-level C++ API over libzip |
| `Scheduler` | Quartz-style job scheduling with cron triggers and SQLite persistence (not yet in the root build) |

## Documentation map

- \subpage md_README — project overview, build options and CMake usage.
- \subpage md_TODO — open items and their closing criteria.
- \subpage md_docs_2project_2STATUS — current verification status.
- \subpage md_docs_2project_2ROADMAP — prioritised next steps.
- \subpage md_docs_2project_2DECISIONS — architecture decision records.

## Building

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix /path/to/install
```

The API documentation is generated with Doxygen and Graphviz:

```sh
cmake -S . -B build -DTK4CPP_BUILD_DOCS=ON
cmake --build build --target docs      # output: build/docs/html/index.html
```

Useful options:

| Option | Default | Meaning |
| ------ | ------- | ------- |
| `TK4CPP_BUILD_SHARED` | `ON` | Build shared libraries |
| `TK4CPP_BUILD_STATIC` | `ON` | Build static libraries |
| `TK4CPP_BUILD_TESTS`  | `ON` when top-level | Build the unit tests |
| `TK4CPP_BUILD_<MODULE>` | `ON` | Enable one module, e.g. `TK4CPP_BUILD_JWT` |
| `TK4CPP_CXX_STANDARD` | `23` | C++ standard (`20` or `23`) |

## Using TK4CPP from CMake

```cmake
find_package(TK4CPP REQUIRED COMPONENTS Utility JWT XML)
target_link_libraries(my_app PRIVATE TK4CPP::Utility TK4CPP::JWT)
```

When both variants were built, `TK4CPP::<Module>` is the shared library and
`TK4CPP::<Module>_static` the static one.

Or as a subdirectory / `FetchContent` dependency:

```cmake
add_subdirectory(external/TK4CPP)
target_link_libraries(my_app PRIVATE TK4CPP::Utility)
```

## License

TK4CPP is released under the MIT license; see the `LICENSE` file in the repository.
