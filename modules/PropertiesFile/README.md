# TK4CPP::PropertiesFile

Reads, edits, manipulates and writes Java-style `.properties` files. The module is header-public in
`TK4CPP/PropertiesFile/Document.h` and `Error.h`, namespace `TK4CPP::PropertiesFile`, with no third-party
dependency. CMake option: `TK4CPP_BUILD_PROPERTIESFILE`.

## Example

```cpp
#include "TK4CPP/PropertiesFile/Document.h"
namespace pf = TK4CPP::PropertiesFile;

auto doc = pf::Document::load("app.properties");   // Result<Document>
if (!doc) { /* doc.error().code, doc.error().message */ }

int port = doc->as<int>("port").value_or(8080);    // Result<int>: value_or is std::expected's
doc->set("debug", "true");                        // Result<void>, InvalidKey on empty key
doc->remove("legacy.option");
doc->save("app.properties");                       // writes app.properties.tmp, then renames
```

## Format

The syntax is that of `java.util.Properties`: `key=value`, `key:value`, `key value`; `#` and `!` comments;
backslash continuations; escapes `\t \n \r \f \\ \uXXXX`. Details are in the header documentation of `Document.h`.

## Layout

Comments, blank lines, the line ending in use (LF, CRLF or CR) and the original text of every untouched entry
are written back byte for byte. A changed value is rewritten in place as `key=value`, a new key is appended, and
a removed key loses its line. A leading UTF-8 byte order mark is dropped on save.

## Behaviour to know

- Duplicate keys: the last occurrence wins (as in Java). `set` changes the last one; `remove` deletes all.
- `as<T>` accepts `std::string`, `bool` (`true/yes/on/1`, `false/no/off/0`, case-insensitive) and arithmetic
  types parsed by `std::from_chars`.
- Text is handled as bytes. `\u` escapes produce UTF-8. Latin-1 files (the Java default) are not converted.
- `save` needs the parent directory to exist.
- Not thread-safe; concurrent reads are safe.

## Tests

`tests/PropertiesFileTest.cpp`: 34 GoogleTest cases covering parsing, continuations, escapes and surrogate pairs,
layout preservation, editing, typed access and file I/O.
