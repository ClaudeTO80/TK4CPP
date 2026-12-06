# Changelog

All notable changes to TK4CPP are recorded here, newest first. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); version numbers follow
[Semantic Versioning](https://semver.org/spec/v2.0.0.html) and are declared in `VERSION` of `project()`
in the root `CMakeLists.txt`.

## [1.1.0] - 2026-12-06

### Added

- **JSON module** (`TK4CPP::JSON`): a backend-independent JSON value, parser and serializer. The backend
  is chosen with `TK4CPP_JSON_BACKEND`: `JSONCPP` (default), `PICOJSON` or `NLOHMANN` (nlohmann/json).
- **tinyxml2 backend for the XML module**: `TinyXml2Document`, `TinyXml2Element` and `TinyXml2Attribute`
  in `TK4CPP/XML/XmlTinyXml2.h`, selected with `TK4CPP_XML_BACKEND=TINYXML2`. tinyxml2 11.0.0 comes from
  the system package or from the new submodule `3rdParty/tinyxml2`, controlled by
  `TK4CPP_TINYXML2_SOURCE` (`AUTO`, `SYSTEM` or `VENDORED`).
- Third-party notice for tinyxml2 in `THIRD_PARTY_NOTICES.md`.
- `CHANGELOG.md`, and a *Releases* section in the README.

### Changed

- The XML module compiles exactly one backend. `TK4CPP_XML_BACKEND` defaults to `LIBXML2`, so existing
  configurations build the same libxml2 implementation as before.
- The CI matrix no longer includes MSVC. Linux (GCC, Clang), Windows (MinGW-w64) and macOS (AppleClang)
  remain.
- The release workflow builds GCC, Clang and MinGW-w64 in four build types. The `balanced` build type is
  Release with `-O2`, link-time optimisation and unused sections removed. The workflow publishes a GitHub
  release when the version of `project()` changes on `main`.

### Fixed

- The version shown in the README badge and status line (`0.1.0`) and in the documentation main page
  (`1.0.0`) now matches the version declared by the project.

## [1.0.0]

The first versioned release (commit `c2ac2fa`, which also added the Doxygen documentation and the GitHub
Pages workflow). It contains the modules listed in the README: `Utility`, `JWT`, `XML` (libxml2),
`Encode`, `Logging`, `Process`, `Thread` and `Zip`. No earlier version is tagged.
