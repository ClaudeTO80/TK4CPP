# DB module: backend-independent database access (TK4CPP::DB::IConnection, ResultSet, named parameters)
# with one backend chosen at configure time:
#   TK4CPP_DB_BACKEND=SOCI   Soci (Boost Software License 1.0), taken from 3rdParty/soci and linked
#                            statically and privately; the SQLite3 driver is enabled.
# Only the chosen backend is compiled. Soci is a private implementation detail: no Soci header is part of
# the public API, and the consumers of the shared library do not need Soci at all.
set(TK4CPP_DB_BACKEND "SOCI" CACHE STRING "Database backend behind TK4CPP::DB: SOCI")
set_property(CACHE TK4CPP_DB_BACKEND PROPERTY STRINGS SOCI)
if(NOT TK4CPP_DB_BACKEND STREQUAL "SOCI")
    message(FATAL_ERROR "TK4CPP DB: TK4CPP_DB_BACKEND must be SOCI, got '${TK4CPP_DB_BACKEND}'")
endif()

set(_soci_dir "${TK4CPP_THIRD_PARTY_FOLDER}/soci")
if(NOT EXISTS "${_soci_dir}/CMakeLists.txt")
    message(FATAL_ERROR "TK4CPP DB: vendored Soci not found in ${_soci_dir} "
                        "(run: git submodule update --init 3rdParty/soci)")
endif()

# SQLite3 is needed at link time by the static Soci libraries. It is linked here explicitly (not only through
# Soci) so that it appears in the export: a static consumer of TK4CPP::DB must be able to link it too.
find_package(SQLite3 REQUIRED)
set(_sqlite_target "SQLite::SQLite3")
if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.3)
    set(_sqlite_target "SQLite3::SQLite3")   # CMake 4.3 renamed the imported target
endif()

# Soci configuration, set before its add_subdirectory: only SQLite3 is built, against the system SQLite3
# (no built-in copy), without Boost and without its own tests or install rules.
foreach(_be DB2 Empty Firebird MySQL ODBC Oracle PostgreSQL)
    set(SOCI_${_be} OFF CACHE STRING "Soci ${_be} backend (not used by TK4CPP::DB)")
endforeach()
set(SOCI_SQLITE3          ON    CACHE STRING "Soci SQLite3 backend (used by TK4CPP::DB)")
set(SOCI_SQLITE3_BUILTIN  OFF   CACHE STRING "Use the system SQLite3, not Soci's copy")
set(SOCI_SHARED           OFF   CACHE BOOL   "Build Soci as a static library" FORCE)
set(SOCI_TESTS            OFF   CACHE BOOL   "Build Soci tests" FORCE)
set(SOCI_INSTALL          OFF   CACHE BOOL   "Install Soci with TK4CPP" FORCE)
set(WITH_BOOST            OFF   CACHE BOOL   "Soci Boost support" FORCE)

# Scoped in a function so that the settings below do not leak into the rest of the project. PIC is needed
# because the static Soci libraries are linked into the shared TK4CPP::DB library.
function(_tk4cpp_add_vendored_soci)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_subdirectory("${_soci_dir}" "${CMAKE_CURRENT_BINARY_DIR}/soci" EXCLUDE_FROM_ALL)
endfunction()
_tk4cpp_add_vendored_soci()

# The real target names (Soci may decorate them) are needed for the install of the static-only targets.
get_target_property(_soci_core_target   SOCI::Core   ALIASED_TARGET)
get_target_property(_soci_sqlite_target SOCI::SQLite3 ALIASED_TARGET)
if(NOT _soci_core_target OR NOT _soci_sqlite_target)
    message(FATAL_ERROR "TK4CPP DB: Soci did not define SOCI::Core and SOCI::SQLite3")
endif()

# A static TK4CPP::DB needs the static Soci libraries at link time, so they are installed into the same export
# set, together with their headers under include/TK4CPP/3rdParty (so that <soci/...> resolves). Soci's own install
# rules are off (SOCI_INSTALL=OFF). This runs before tk4cpp_add_module so the export set is complete when generated.
if(TK4CPP_INSTALL AND TK4CPP_BUILD_STATIC)
    install(TARGETS ${_soci_core_target} ${_soci_sqlite_target}
        EXPORT  TK4CPP_DBTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT TK4CPP_DB_Development
        FILE_SET headers DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/TK4CPP/3rdParty"
            COMPONENT TK4CPP_DB_Development)
endif()

# XmlDocument uses the libxml2 document class of the XML module. With TK4CPP_XML_BACKEND=TINYXML2 the module
# still builds (CSV, JSON, RecordIO), and the XML format is left out: its source is not compiled and its
# header is not installed.
set(_db_xml_sources "")
set(_db_xml_excluded "")
if(TK4CPP_XML_BACKEND STREQUAL "LIBXML2")
    set(_db_xml_sources src/formats/XmlDocument.cpp)
else()
    set(_db_xml_excluded XmlDocument.h)
    message(STATUS "TK4CPP DB: XmlDocument not built (TK4CPP_XML_BACKEND=${TK4CPP_XML_BACKEND}, needs LIBXML2)")
endif()

tk4cpp_add_module(
    NAME                    DB
    DESCRIPTION             "Backend-independent database access (connections, named parameters, result sets) with a Soci backend, and record exchange with CSV, JSON and XML (XML with the libxml2 backend)"
    SOURCES                 src/DB.cpp src/backend/SociBackend.cpp src/Expr.cpp src/Query.cpp src/Transaction.cpp src/Record.cpp src/FileIO.cpp src/Convert.cpp src/RecordDocument.cpp src/formats/CsvDocument.cpp src/formats/JsonDocument.cpp ${_db_xml_sources} src/RecordIO.cpp
    MODULE_DEPENDS          CSV JSON XML
    EXCLUDE_HEADERS         ${_db_xml_excluded}
    PRIVATE_LINK            ${_soci_sqlite_target} ${_soci_core_target} ${_sqlite_target}
    PRIVATE_PACKAGES        "SQLite3"
    PRIVATE_SYSTEM_INCLUDES "${_soci_dir}/include"
)

# The static Soci libraries are linked into the shared TK4CPP::DB: keep their symbols private so they can
# never clash with another copy of Soci loaded into the same process.
if(TK4CPP_BUILD_SHARED AND TARGET TK4CPP_DB AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    get_target_property(_db_type TK4CPP_DB TYPE)
    if(_db_type STREQUAL "SHARED_LIBRARY")
        target_link_options(TK4CPP_DB PRIVATE "LINKER:--exclude-libs,ALL")
    endif()
endif()

# Benchmark executable (off by default): see bench/CMakeLists.txt.
option(TK4CPP_DB_BUILD_BENCH "Build the TK4CPP::DB insert benchmark" OFF)
if(TK4CPP_DB_BUILD_BENCH)
    add_subdirectory(bench)
endif()
