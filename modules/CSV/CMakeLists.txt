# CSV module: one backend-independent API (TK4CPP::CSV::Table) and one parser/writer backend,
# rapidcsv (BSD-3-Clause), taken from 3rdParty/rapidcsv and compiled into this module.
# The backend is private: no rapidcsv header is part of the public interface.

set(_rapidcsv_dir "${TK4CPP_THIRD_PARTY_FOLDER}/rapidcsv")
if(NOT EXISTS "${_rapidcsv_dir}/src/rapidcsv.h")
    message(FATAL_ERROR "TK4CPP CSV: vendored rapidcsv not found in ${_rapidcsv_dir} "
                        "(run: git submodule update --init 3rdParty/rapidcsv)")
endif()

tk4cpp_add_module(
    NAME                    CSV
    DESCRIPTION             "Table of CSV records with parsing, writing and cell access (rapidcsv backend)"
    SOURCES                 src/Table.cpp src/Encoding.cpp src/Writer.cpp src/backend/RapidCsvBackend.cpp src/backend/QuoteParser.cpp
    PRIVATE_SYSTEM_INCLUDES "${_rapidcsv_dir}/src"
)
