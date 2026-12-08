# TK4CPP::CSV — open items

Last update: 2026-12-08, branch `feature/csv-module` (checkboxes below marked `[x]` are implemented and tested; see the README for behaviour).

Status at commit `be0c9a6` (branch `feature/csv-module`). Expected file sizes: medium, so memory
and throughput are not priorities. Items are grouped by area; the first items in each group are
the ones to do first.

## Priority 1 — platform coverage and data safety

- [x] Build and test the module with Clang (release.yml uses GCC and Clang on Ubuntu). Clang 18 with libc++ 18, Debug `-Werror`, shared and static: 68 of 68. Clang with libstdc++ 13 does not build (no `std::expected`).
- [ ] Build and test the module with MinGW-w64 on Windows (release.yml, MSYS2).
- [ ] Build and test on MSVC / Windows native (`msvc` preset), and on macOS.
- [ ] Confirm that the CI jobs in `ci.yml` and `release.yml` build and run `TK4CPP_CSV_tests`.
- [ ] `load()`: read through a stream instead of copying the whole file into a string first.
- [x] `save()`: write to a temporary file and rename it, so a failed write does not leave a partial file.
- [x] Test: `save()` failing leaves the previous file intact. Covered by a blocked temporary file, not by a failure in the middle of a write (not reproducible without fault injection).

## Priority 2 — typed access and column operations

- [x] Typed access `as<T>(row, column)` using `std::from_chars` (integers) and an istream with the classic locale (floating point), returning `Result<T>` (ConversionError
      or a new ErrorCode when the conversion fails).
- [x] `column(name)` returning all cells of one column (also `column(index)`).
- [x] `addColumn`, `removeColumn`, `renameColumn`.
- [x] `insertRow(index)`; today only `appendRow` and `removeRow` exist.
- [x] `setColumnNames` for tables without header; validation of duplicate and empty header names (`validateHeader()`, `InvalidHeader`, `DuplicateColumn`).
- [x] Test: duplicate column names are reported, and the first match is used by name lookups.

## Priority 3 — formatting options

- [x] Line ending option: LF (current) or CRLF, for Windows spreadsheet tools (line breaks inside quoted fields stay LF).
- [ ] Quote character option (default `"`).
- [x] Ragged-row policy: keep (current), pad with empty cells, or report ParseError (`RaggedRows`).
- [x] Output encoding option: Windows-1252 as well as UTF-8; unrepresentable characters are a WriteError.
- [x] Optional UTF-8 BOM on output, for spreadsheet tools that need it (`writeBom`).

## Priority 4 — encodings

- [x] Transcode input in Windows-1252 / Latin-1. Today these bytes are read as-is, and the result
      is wrong without any error.
- [x] Test: a Windows-1252 file loads with the correct accented characters.

## Priority 5 — API ergonomics and memory

- [x] `row(i)` without copying the cells: `rowView(i)` returns a `std::span` (`row(i)` still copies, to keep its API).
- [x] Iterator or `forEachRow(callback)` for streaming access over many rows.
- [ ] Storage: replace `vector<vector<string>>` with a flat arena and offsets. Reduces peak memory
      (813 MB for a 38 MB input, measured on 500k rows). Only needed if file sizes grow.
- [x] `toString()`: write directly from the table rows, without copying them into a `Records`.

## Priority 6 — robustness and helpers

- [ ] Rows with zero cells do not survive a round trip (written as an empty line, skipped on parse).
      Documented; decide whether to write them differently.
- [x] Optional helper that protects cells starting with `=`, `+`, `-`, `@` against spreadsheet
      formula injection. Policy choice, not a default.

## Priority 7 — tests

- [x] Property test: random tables survive `toString` then `parse` (300 seeded tables).
- [x] Performance regression test with a time threshold, on a fixed-size generated file (50,000 rows, 10 s bound, a smoke guard rather than a benchmark).
- [x] Malformed-input corpus (unbalanced quotes, stray quotes, mixed line endings).

## Priority 8 — documentation and packaging

- [ ] Build the Doxygen documentation (`TK4CPP_BUILD_DOCS=ON`) and check for warnings in the CSV module.
- [x] Module README with a short usage example (`parse`, `cell`, `save`); the example compiles and runs against the installed package.
- [ ] Installation example in the repository, next to the consumer project used for verification.

## External — rapidcsv fork (`3rdParty/rapidcsv`, submodule)

- [ ] Remove `src/rapidCsv.h` from the fork. It is an 8.84 copy that differs only in case from
      `src/rapidcsv.h` (9.09); on case-insensitive filesystems this conflicts at checkout.
      Do not edit `3rdParty/` from this repo: the change goes to the fork, then the submodule is updated.
- [ ] Propose the fork's changes upstream (`d99kris/rapidcsv`): rejection of unterminated quoted
      fields (upstream accepts them silently) and the performance work (read and insert are faster
      than upstream 9.09).
- [ ] Report to upstream that a bare carriage return outside quotes is dropped silently. The module
      rejects it today, so this is a bug report, not a blocker.
