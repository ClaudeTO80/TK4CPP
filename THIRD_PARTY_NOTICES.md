# Third-party notices

TK4CPP itself is MIT licensed (see `LICENSE`). It bundles or uses the following third-party software.

## jwt-cpp 0.7.1 (vendored in `3rdParty/jwt-cpp`)

- Project: https://github.com/Thalhammer/jwt-cpp
- License: MIT, Copyright (c) 2018 Dominik Thalhammer (full text in `3rdParty/jwt-cpp/LICENSE`)
- Used by: `JWT` module (header-only, implementation detail)

## picojson (vendored in `3rdParty/picojson`; also bundled inside jwt-cpp)

- Project: https://github.com/kazuho/picojson
- License: BSD-2-Clause, Copyright 2009-2010 Cybozu Labs, Inc. / Copyright 2011-2014 Kazuho Oku (notice at the top of `3rdParty/picojson/picojson.h`)
- Used by: `JSON` module (selected with `TK4CPP_JSON_BACKEND=PICOJSON`, header-only, implementation detail); `JWT` module, through jwt-cpp

## spdlog (vendored in `3rdParty/spdlog`, used by the `Logging` module)

- Project: https://github.com/gabime/spdlog
- License: MIT, Copyright (c) 2016 - present, Gabi Melman and spdlog contributors (full text in `3rdParty/spdlog/LICENSE`)
- Used by: `Logging` module; its headers are public, so they are installed under `include/tk4cpp/3rdParty`

## libzip (vendored in `3rdParty/libzip`, used by the `Zip` module)

- Project: https://libzip.org
- License: BSD-3-Clause, Copyright (C) 1999-2026 Dieter Baron and Thomas Klausner (full text in `3rdParty/libzip/LICENSE`)
- Used by: `Zip` module; the vendored copy is built only when no suitable system libzip is found (`TK4CPP_LIBZIP_SOURCE`)

## jsoncpp 1.10.0 (vendored in `3rdParty/jsoncpp`)

- Project: https://github.com/open-source-parsers/jsoncpp
- License: dual, at the user's choice: Public Domain, or MIT (Copyright (c) 2007-2010 Baptiste Lepilleur and The JsonCpp Authors; full text in `3rdParty/jsoncpp/LICENSE`)
- Used by: `JSON` module (default backend, `TK4CPP_JSON_BACKEND=JSONCPP`). Its `src/lib_json` sources are compiled into the module; no jsoncpp header is part of the public API

## libxml2 2.16.0 (vendored in `3rdParty/libxml2`, used when no suitable system copy is found)

- Project: https://gitlab.gnome.org/GNOME/libxml2
- License: MIT, Copyright (C) 1998-2012 Daniel Veillard and contributors (full text in `3rdParty/libxml2/Copyright`)
- Used by: `XML` module (implementation detail, no libxml2 header is part of the public API)

## tinyxml2 11.0.0 (vendored in `3rdParty/tinyxml2`, used by the `XML` module when `TK4CPP_XML_BACKEND=TINYXML2` and no system copy is found)

- Project: https://github.com/leethomason/tinyxml2
- License: zlib (full text in `3rdParty/tinyxml2/LICENSE.txt`); original author Lee Thomason
- Used by: `XML` module (implementation detail, no tinyxml2 header is part of the public API)

## nlohmann/json 3.12.0 (vendored in `3rdParty/nlohmann-json`)

- Project: https://github.com/nlohmann/json
- License: MIT, Copyright (c) 2013-2026 Niels Lohmann (full text in `3rdParty/nlohmann-json/LICENSE.MIT`)
- Used by: `JSON` module (selected with `TK4CPP_JSON_BACKEND=NLOHMANN`, header-only, implementation detail)

## SOCI 4.1.4 (vendored in `3rdParty/soci`)

- Project: https://github.com/SOCI/soci
- License: Boost Software License 1.0 (full text in `3rdParty/soci/LICENSE_1_0.txt`)
- Used by: `DB` module (`TK4CPP_DB_BACKEND=SOCI`, with the SQLite3 driver). Linked statically and privately;
  no Soci header is part of the public API of `DB`

## libpq (system library, optional)

- Project: https://www.postgresql.org/docs/current/libpq.html
- License: PostgreSQL License (permissive, BSD-like)
- Used by: `DB` only when `TK4CPP_DB_POSTGRESQL=ON`, through the SOCI PostgreSQL driver. Not bundled: it is
  found on the system with `find_package(PostgreSQL)`.

## {fmt} 12.1.0 (bundled in `3rdParty/soci/3rdparty/fmt`, used by SOCI)

- Project: https://github.com/fmtlib/fmt
- License: MIT, Copyright (c) 2012 - present, Victor Zverovich and {fmt} contributors (full text in
  `3rdParty/soci/3rdparty/fmt/LICENSE`)
- Used by: SOCI, header-only: its code is compiled into the SOCI objects that `DB` links, and no fmt header
  is part of the public API

## rapidcsv 9.09 (vendored in `3rdParty/rapidcsv`, fork `ClaudeTO80/rapidcsv` of `d99kris/rapidcsv`)

- Project: https://github.com/d99kris/rapidcsv
- License: BSD-3-Clause, Copyright (c) 2017 Kristofer Berggren (full text in `3rdParty/rapidcsv/LICENSE`)
- Used by: `CSV` module (`src/backend/RapidCsvBackend.cpp`, implementation detail, no rapidcsv header is part of the public API)

## GoogleTest 1.15.2 (tests only, downloaded at configure time, not distributed)

- Project: https://github.com/google/googletest
- License: BSD-3-Clause
