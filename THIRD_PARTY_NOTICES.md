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

## GoogleTest 1.15.2 (tests only, downloaded at configure time, not distributed)

- Project: https://github.com/google/googletest
- License: BSD-3-Clause
