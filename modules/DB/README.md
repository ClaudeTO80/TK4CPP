# TK4CPP::DB

Relational database access for TK4CPP: connections, transactions, values, queries and record import/export.
The public API is in `include/TK4CPP/DB/`; the namespace is `TK4CPP::DB`.

**Status: early development (1.7.0).** APIs may still change.

## Backend

The default backend is SOCI (`TK4CPP_DB_BACKEND=SOCI`), vendored in `3rdParty/soci` and linked statically and
privately. SQLite3 is taken from the system. Third-party headers are not part of the public API.

### PostgreSQL driver (optional)

`-DTK4CPP_DB_POSTGRESQL=ON` adds the SOCI PostgreSQL driver. It needs libpq (development files, found with
`find_package(PostgreSQL)`) and is off by default, so a build without it needs no libpq. The driver name in
`ConnectionSettings` is `"postgresql"`, and the connection string is the libpq one, for example
`host=localhost dbname=app user=app password=...`. `Features.h` defines `TK4CPP_DB_HAS_POSTGRESQL`.

Differences from the SQLite3 driver:

- Named placeholders `:name` are checked against the SQL text, not against the statement: a placeholder
  without a value fails before the statement runs, and text inside quotes and `::` casts is not a placeholder.
- The SQLite schema-version check is not used. After a schema change, a cached statement that fails is discarded.
- BLOB columns are not tested with PostgreSQL.

## Record formats (optional)

Import and export of tabular records go through `RecordDocument` subclasses in `include/TK4CPP/DB/Formats/`.
Each format is compiled only when the module it depends on is built, and `Features.h` (generated at configure
time) reports which ones are present.

| Format | Header | Requires |
| ------ | ------ | -------- |
| CSV | `Formats/CsvDocument.h` | `TK4CPP_BUILD_CSV=ON` |
| JSON | `Formats/JsonDocument.h` | `TK4CPP_BUILD_JSON=ON` |
| XML | `Formats/XmlDocument.h` | `TK4CPP_BUILD_XML=ON` and `TK4CPP_XML_BACKEND=LIBXML2` |

With `TK4CPP_XML_BACKEND=TINYXML2` the XML format is left out and the rest of the module still builds.
`Features.h` defines `TK4CPP_DB_HAS_CSV`, `TK4CPP_DB_HAS_JSON` and `TK4CPP_DB_HAS_XML` as 0 or 1.

## Tests

`TK4CPP_DB_tests` is a GoogleTest executable. Its format cases are added only for the formats that are built.
Verified on 2026-12-09 (GCC 13.3, Debug, `-Werror`): 364 of 364 in the full configuration, 213 of 213 with
CSV only, 118 of 118 with the DB module alone. Clang, MSVC, Windows and macOS are not verified; see the
root [TODO](../../TODO.md).

The PostgreSQL suite `DbPostgresqlTest.cpp` is built with the PostgreSQL driver. It runs only when the environment
variable `TK4CPP_TEST_POSTGRESQL` holds a connection string; otherwise its 6 cases are skipped. Verified on
2026-12-30 (GCC 13.3, Debug, `-Werror`, PostgreSQL 16.16 on localhost): shared and static builds with the
driver, 124 of 124 pass; the default build without it, 118 of 118 pass.

## Benchmark

`TK4CPP_DB_BUILD_BENCH=ON` builds the insert benchmark in `bench/`. It is off by default.
