# DB module: backend-independent database access (TK4CPP::DB::IConnection, ResultSet, named parameters)
# with one backend chosen at configure time:
#   TK4CPP_DB_BACKEND=SOCI   Soci (Boost Software License 1.0), taken from 3rdParty/soci and linked
#                            statically and privately; the SQLite3 driver is enabled, and the PostgreSQL
#                            driver too when TK4CPP_DB_POSTGRESQL=ON (needs libpq).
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

# PostgreSQL is optional. TK4CPP_DB_POSTGRESQL=ON adds the Soci PostgreSQL driver, linked against libpq.
# It is OFF by default, so a build without it needs no libpq. Connections then use the driver name "postgresql".
option(TK4CPP_DB_POSTGRESQL "Build the PostgreSQL driver of TK4CPP::DB (needs libpq)" OFF)
if(TK4CPP_DB_POSTGRESQL)
    find_package(PostgreSQL REQUIRED)
    set(_pg_target "PostgreSQL::PostgreSQL")
endif()

# Soci configuration, set before its add_subdirectory: SQLite3 (and PostgreSQL when requested) are built, against
# the system libraries (no built-in SQLite3 copy), without Boost and without its own tests or install rules.
foreach(_be DB2 Empty Firebird MySQL ODBC Oracle)
    set(SOCI_${_be} OFF CACHE STRING "Soci ${_be} backend (not used by TK4CPP::DB)")
endforeach()
set(SOCI_POSTGRESQL       ${TK4CPP_DB_POSTGRESQL} CACHE BOOL "Soci PostgreSQL backend (TK4CPP_DB_POSTGRESQL)" FORCE)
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
    # Soci enables LTO in Release when the compiler supports it. Clang then produces LLVM bitcode archives,
    # which the default system linker cannot read ("file format not recognized") when libTK4CPP_DB is linked.
    # GCC objects are unaffected. The DB module links soci statically and does not need its LTO.
    set(SOCI_LTO OFF CACHE BOOL "" FORCE)
    add_subdirectory("${_soci_dir}" "${CMAKE_CURRENT_BINARY_DIR}/soci" EXCLUDE_FROM_ALL)
endfunction()
_tk4cpp_add_vendored_soci()

# The real target names (Soci may decorate them) are needed for the install of the static-only targets.
get_target_property(_soci_core_target   SOCI::Core   ALIASED_TARGET)
get_target_property(_soci_sqlite_target SOCI::SQLite3 ALIASED_TARGET)
if(NOT _soci_core_target OR NOT _soci_sqlite_target)
    message(FATAL_ERROR "TK4CPP DB: Soci did not define SOCI::Core and SOCI::SQLite3")
endif()
set(_soci_install_targets ${_soci_core_target} ${_soci_sqlite_target})
set(_soci_pg_target_link "")
if(TK4CPP_DB_POSTGRESQL)
    get_target_property(_soci_pg_target SOCI::PostgreSQL ALIASED_TARGET)
    if(NOT _soci_pg_target)
        message(FATAL_ERROR "TK4CPP DB: Soci did not define SOCI::PostgreSQL although TK4CPP_DB_POSTGRESQL is ON")
    endif()
    list(APPEND _soci_install_targets ${_soci_pg_target})
    set(_soci_pg_target_link ${_soci_pg_target} ${_pg_target})
endif()

# A static TK4CPP::DB needs the static Soci libraries at link time, so they are installed into the same export
# set, together with their headers under include/TK4CPP/3rdParty (so that <soci/...> resolves). Soci's own install
# rules are off (SOCI_INSTALL=OFF). This runs before tk4cpp_add_module so the export set is complete when generated.
if(TK4CPP_INSTALL AND TK4CPP_BUILD_STATIC)
    install(TARGETS ${_soci_install_targets}
        EXPORT  TK4CPP_DBTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT TK4CPP_DB_Development
        FILE_SET headers DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/TK4CPP/3rdParty"
            COMPONENT TK4CPP_DB_Development)
endif()

# Record formats are optional. Each follows the build switch of its own module (TK4CPP_BUILD_CSV, _JSON, _XML), so a
# format is compiled, linked, installed and advertised only when its module is built. XML also needs the libxml2
# backend: with TK4CPP_XML_BACKEND=TINYXML2 the XML format is left out and the rest of the module still builds.
set(_db_format_modules "")   # modules the DB library links to (MODULE_DEPENDS)
set(_db_format_sources "")   # format sources compiled into the DB library
set(_db_format_headers "")   # format headers that are not installed
set(TK4CPP_DB_HAS_CSV  OFF)
set(TK4CPP_DB_HAS_JSON OFF)
set(TK4CPP_DB_HAS_XML  OFF)
set(TK4CPP_DB_HAS_POSTGRESQL ${TK4CPP_DB_POSTGRESQL})
set(_db_private_packages "SQLite3")
if(TK4CPP_DB_POSTGRESQL)
    list(APPEND _db_private_packages "PostgreSQL")
endif()

if(TK4CPP_BUILD_CSV)
    set(TK4CPP_DB_HAS_CSV ON)
    list(APPEND _db_format_modules CSV)
    list(APPEND _db_format_sources src/formats/CsvDocument.cpp)
else()
    list(APPEND _db_format_headers CsvDocument.h)
endif()

if(TK4CPP_BUILD_JSON)
    set(TK4CPP_DB_HAS_JSON ON)
    list(APPEND _db_format_modules JSON)
    list(APPEND _db_format_sources src/formats/JsonDocument.cpp)
else()
    list(APPEND _db_format_headers JsonDocument.h)
endif()

if(TK4CPP_BUILD_XML AND TK4CPP_XML_BACKEND STREQUAL "LIBXML2")
    set(TK4CPP_DB_HAS_XML ON)
    list(APPEND _db_format_modules XML)
    list(APPEND _db_format_sources src/formats/XmlDocument.cpp)
else()
    list(APPEND _db_format_headers XmlDocument.h)
    if(TK4CPP_BUILD_XML)
        message(STATUS "TK4CPP DB: XML format not built (TK4CPP_XML_BACKEND=${TK4CPP_XML_BACKEND}, needs LIBXML2)")
    endif()
endif()

message(STATUS "TK4CPP DB: formats CSV=${TK4CPP_DB_HAS_CSV} JSON=${TK4CPP_DB_HAS_JSON} XML=${TK4CPP_DB_HAS_XML}, PostgreSQL driver=${TK4CPP_DB_HAS_POSTGRESQL}")

# Features.h lets code (and consumers) tell which formats this build of TK4CPP::DB has. It is generated next to
# Export.h, so it is found through the same include directory.
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Features.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/include/TK4CPP/DB/Features.h")
if(TK4CPP_INSTALL)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/include/TK4CPP/DB/Features.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/TK4CPP/DB"
        COMPONENT TK4CPP_DB_Development)
endif()

tk4cpp_add_module(
    NAME                    DB
    DESCRIPTION             "Backend-independent database access (connections, named parameters, result sets) with a Soci backend, and record exchange with the CSV, JSON and XML formats that are built"
    SOURCES                 src/DB.cpp src/backend/SociBackend.cpp src/Expr.cpp src/Query.cpp src/Transaction.cpp src/Record.cpp src/FileIO.cpp src/Convert.cpp src/RecordDocument.cpp src/RecordIO.cpp ${_db_format_sources}
    MODULE_DEPENDS          ${_db_format_modules}
    EXCLUDE_HEADERS         ${_db_format_headers}
    PRIVATE_LINK            ${_soci_sqlite_target} ${_soci_core_target} ${_sqlite_target} ${_soci_pg_target_link}
    PRIVATE_PACKAGES        ${_db_private_packages}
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
