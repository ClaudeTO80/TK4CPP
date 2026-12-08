# TK4CPP::CSV — open items

Last update: 2026-12-08, branch `feature/csv-module` (checkboxes below marked `[x]` are implemented and tested; see the README for behaviour).

Status: last commit on `feature/csv-module` is `119a6b9`; the working tree was clean when this file was updated (2026-12-08).
Test count: 81 (GCC 13.3 and Clang 18 with libc++ 18, shared and static, all 81 of 81 pass; ASan + UBSan 81 of 81).
Expected file sizes: medium, so memory and throughput are not priorities. Items are grouped by area;
the first items in each group are the ones to do first.

## Priority 1 — platform coverage and data safety

- [x] Build and test the module with Clang (release.yml uses GCC and Clang on Ubuntu). Clang 18 with libc++ 18, Debug `-Werror`, shared and static: 81 of 81. Clang with libstdc++ 13 does not build (no `std::expected`).
- [ ] Build and test the module with MinGW-w64 on Windows (release.yml, MSYS2). Cross-compiled with MinGW-w64 13.2: library and test executable link (PE32+). Not run: the test executable cannot start under Wine 9.0 in this environment (`free(): invalid pointer` even for a hello-world program). The test discovery step fails for the same reason.
- [ ] Build and test on MSVC / Windows native (`msvc` preset), and on macOS.
- [ ] Confirm that the CI jobs in `ci.yml` and `release.yml` build and run `TK4CPP_CSV_tests`. Checked locally 2026-12-08: GCC 13.3 with `-Werror` builds and passes 81 of 81 (the CSV-only configuration). The `Linux Clang` job in `ci.yml` used libstdc++ and failed here (`no template named expected`, 6 errors). Changed 2026-12-08 to build with libc++ (`libc++-dev` installed in the job): CSV-only build with Clang and libc++, `-Werror`, 81 of 81 pass locally. The GitHub Actions run and the other modules under libc++ are not verified yet.
- [x] `load()`: read through a stream instead of copying the whole file into a string first. Partly: UTF-8 input is read from the file stream with no copy of the file; Windows-1252 input is still read into a string first, and rapidcsv still reads the whole input before the table is built, so the records are held in memory (no true streaming). Peak RSS on a 25 MB, 500,000-row file (generated, 5 columns, quoted note field): 305 MB before, 232 MB after (three runs each, GCC 13.3, -O2, Linux). The 813 MB figure recorded for a 38 MB file in the Storage item below was not reproduced: the test file here is 25 MB, so the two numbers are not comparable.
- [x] Regression: a bare carriage return after a quote in the middle of an unquoted cell was accepted silently. The check now follows rapidcsv's quoting state exactly; a regression test covers it.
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
- [x] Quote character option (default `"`). Any other quote uses the module's own reader (`QuoteParser.cpp`), checked against rapidcsv on 6,000 generated inputs; UTF-16 input is rejected with a ParseError in that mode. Writing quotes with the chosen character.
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
      (813 MB for a 38 MB input, measured on 500k rows, in an earlier measurement that was not reproduced; see the load item above). Only needed if file sizes grow.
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

- [x] Build the Doxygen documentation (`TK4CPP_BUILD_DOCS=ON`) and check for warnings in the CSV module. Checked 2026-12-08 with Doxygen 1.9.8: `docs` target builds; 60 generated pages reference CSV, and no warning in `doxygen-warnings.log` points at `modules/CSV`. The 91 warnings in the log come from other modules and the root README.
- [x] Module README with a short usage example (`parse`, `cell`, `save`); the example compiles and runs against the installed package.
- [x] Installation example in the repository, next to the consumer project used for verification. `examples/csv-consumer/` (CMakeLists.txt + main.cpp). Checked 2026-12-08: GCC build installed to a prefix, then the example configured with `find_package(TK4CPP REQUIRED COMPONENTS CSV)`, built with no warnings, and ran with exit 0, writing the expected `stock.csv`.

## External — rapidcsv fork (`3rdParty/rapidcsv`, submodule)

- [ ] Remove `src/rapidCsv.h` from the fork. It is an 8.84 copy that differs only in case from
      `src/rapidcsv.h` (9.09); on case-insensitive filesystems this conflicts at checkout.
      Do not edit `3rdParty/` from this repo: the change goes to the fork, then the submodule is updated.
- [ ] Propose the fork's changes upstream (`d99kris/rapidcsv`): rejection of unterminated quoted
      fields (upstream accepts them silently) and the performance work (read and insert are faster
      than upstream 9.09).
- [ ] Report to upstream that a bare carriage return outside quotes is dropped silently. The module
      rejects it today, so this is a bug report, not a blocker.
