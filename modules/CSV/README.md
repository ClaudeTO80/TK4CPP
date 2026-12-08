# TK4CPP::CSV

In-memory table of CSV records with parsing, writing, typed cell access and column operations.
Parsing uses rapidcsv (vendored in `3rdParty/rapidcsv`, compiled privately); writing and the
encoding conversions are done by the module. All fallible operations return `std::expected`.

## Usage

```cpp
#include "TK4CPP/CSV/Table.h"
#include <cstdio>

namespace csv = TK4CPP::CSV;

int main() {
    auto table = csv::Table::parse("name,qty,price\nbolt,4,0.25\n");
    if (!table) {
        std::puts(table.error().message.c_str());
        return 1;
    }

    auto qty = table->as<int>(0, "qty");          // 4
    auto price = table->as<double>(0, "price");   // 0.25
    table->addColumn("total", "0");               // new column, filled with "0"
    table->renameColumn(0, "item");

    if (auto saved = table->save("stock.csv"); !saved) {  // written through a temporary file
        std::puts(saved.error().message.c_str());
        return 2;
    }
    return qty && price ? 0 : 3;
}
```

## Parsing and writing options

`csv::ParseOptions` controls both directions:

| Option | Default | Meaning |
| ------ | ------- | ------- |
| `separator` | `,` | Field separator. |
| `quote` | `"` | Quote character. Any other value uses the module's own reader; UTF-16 input is then a `ParseError`. |
| `hasHeader` | `true` | First record holds column names. |
| `trimSpaces` | `false` | Trim spaces around unquoted fields when parsing. |
| `raggedRows` | `Keep` | `Pad` widens short rows, `Reject` fails with `ParseError` on a row of another width. |
| `encoding` | `Utf8` | `Windows1252` converts input and output; a character with no Windows-1252 code is a `WriteError`. |
| `lineEnding` | `Lf` | `CrLf` for records; line breaks inside quoted fields stay LF. |
| `writeBom` | `false` | Writes a UTF-8 byte order mark (ignored for Windows-1252). |

## Error handling

Every failure is a `csv::Error` with an `ErrorCode` (`IoError`, `ParseError`, `WriteError`,
`RowOutOfRange`, `ColumnOutOfRange`, `NoHeader`, `ColumnNotFound`, `ConversionError`,
`DuplicateColumn`, `InvalidHeader`, `ColumnCountMismatch`). Messages are for people; match codes.

## Behaviour to know about

- Empty lines are skipped. A row with no cells does not survive a round trip; a row with one empty
  cell is written as `""`.
- A bare carriage return outside quotes is a `ParseError`.
- `as<T>()` accepts plain decimal notation only: no leading spaces, no leading `+`, no `inf` or `nan`.
- Duplicate header names are accepted by parsing; `validateHeader()` reports them. Name lookups use the first match.
- `save()` writes `<path>.tmp` and renames it over `path`; two saves to the same path at the same
  time are not coordinated.
- `neutralizeFormula()` prefixes risky cells with an apostrophe. It is a policy for untrusted data,
  not a default: it also changes legitimate values such as `-5`.
- `load()` does not copy the file into a string for UTF-8 input; the parser reads the stream directly.
  Windows-1252 input is still read into a string first. The parsed records stay in memory either way.
- A carriage return outside quotes is checked before parsing; with the default quote the check is
  done in 64 KiB chunks.

## Not implemented

- Streaming reads of very large files: the parser reads the whole input before the table is built.
- Flat cell storage. Only needed if files grow large.
