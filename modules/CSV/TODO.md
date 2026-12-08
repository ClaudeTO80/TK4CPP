# TK4CPP::CSV — open items

Status at commit `be0c9a6` (branch `feature/csv-module`). Expected file sizes: medium, so memory
and throughput are not priorities. Items are grouped by area; the first items in each group are
the ones to do first.

## Priority 1 — platform coverage and data safety

- [ ] Build and test the module with Clang (release.yml uses GCC and Clang on Ubuntu).
- [ ] Build and test the module with MinGW-w64 on Windows (release.yml, MSYS2).
- [ ] Build and test on MSVC / Windows native (`msvc` preset), and on macOS.
- [ ] Confirm that the CI jobs in `ci.yml` and `release.yml` build and run `TK4CPP_CSV_tests`.
- [ ] `load()`: read through a stream instead of copying the whole file into a string first.
- [ ] `save()`: write to a temporary file and rename it, so a failed write does not leave a partial file.
- [ ] Test: `save()` failing in the middle of a write leaves the previous file intact.

## Priority 2 — typed access and column operations

- [ ] Typed access `as<T>(row, column)` using `std::from_chars`, returning `Result<T>` (ParseError
      or a new ErrorCode when the conversion fails).
- [ ] `column(name)` returning all cells of one column.
- [ ] `addColumn`, `removeColumn`, `renameColumn`.
- [ ] `insertRow(index)`; today only `appendRow` and `removeRow` exist.
- [ ] `setColumnNames` for tables without header; validation of duplicate and empty header names.
- [ ] Test: duplicate column names are reported, and the first match is used by name lookups.

## Priority 3 — formatting options

- [ ] Line ending option: LF (current) or CRLF, for Windows spreadsheet tools.
- [ ] Quote character option (default `"`).
- [ ] Ragged-row policy: keep (current), pad with empty cells, or report ParseError.
- [ ] Output encoding option (UTF-8 only today).
- [ ] Optional UTF-8 BOM on output, for spreadsheet tools that need it.

## Priority 4 — encodings

- [ ] Transcode input in Windows-1252 / Latin-1. Today these bytes are read as-is, and the result
      is wrong without any error.
- [ ] Test: a Windows-1252 file loads with the correct accented characters.

## Priority 5 — API ergonomics and memory

- [ ] `row(i)` without copying the cells: return a `std::span` or a view.
- [ ] Iterator or `forEachRow(callback)` for streaming access over many rows.
- [ ] Storage: replace `vector<vector<string>>` with a flat arena and offsets. Reduces peak memory
      (813 MB for a 38 MB input, measured on 500k rows). Only needed if file sizes grow.
- [ ] `toString()`: write directly from the table rows, without copying them into a `Records`.

## Priority 6 — robustness and helpers

- [ ] Rows with zero cells do not survive a round trip (written as an empty line, skipped on parse).
      Documented; decide whether to write them differently.
- [ ] Optional helper that protects cells starting with `=`, `+`, `-`, `@` against spreadsheet
      formula injection. Policy choice, not a default.

## Priority 7 — tests

- [ ] Property test: random tables survive `toString` then `parse`.
- [ ] Performance regression test with a time threshold, on a fixed-size generated file.
- [ ] Malformed-input corpus (unbalanced quotes, stray quotes, mixed line endings).

## Priority 8 — documentation and packaging

- [ ] Build the Doxygen documentation (`TK4CPP_BUILD_DOCS=ON`) and check for warnings in the CSV module.
- [ ] Module README with a short usage example (`parse`, `cell`, `save`).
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
