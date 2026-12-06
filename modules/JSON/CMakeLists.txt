# JSON module: one backend-independent API (TK4CPP::JSON::Value, parse, serialize) and one parser backend
# chosen at configure time:
#   TK4CPP_JSON_BACKEND=JSONCPP   jsoncpp (MIT), taken from 3rdParty/jsoncpp and compiled into this module
#   TK4CPP_JSON_BACKEND=PICOJSON  picojson (BSD-2-Clause), header-only, taken from 3rdParty/picojson
#   TK4CPP_JSON_BACKEND=NLOHMANN  nlohmann/json (MIT), header-only, taken from 3rdParty/nlohmann-json
# All backends are private: no third-party header is part of the public interface, and only one of them
# is compiled into a given build.
set(TK4CPP_JSON_BACKEND "JSONCPP" CACHE STRING "Parser backend behind TK4CPP::JSON: JSONCPP, PICOJSON or NLOHMANN")
set_property(CACHE TK4CPP_JSON_BACKEND PROPERTY STRINGS JSONCPP PICOJSON NLOHMANN)
if(NOT TK4CPP_JSON_BACKEND MATCHES "^(JSONCPP|PICOJSON|NLOHMANN)$")
    message(FATAL_ERROR "TK4CPP JSON: TK4CPP_JSON_BACKEND must be JSONCPP, PICOJSON or NLOHMANN, got '${TK4CPP_JSON_BACKEND}'")
endif()

set(_sources
    src/Value.cpp
    src/Json.cpp
)
set(_private_includes)

if(TK4CPP_JSON_BACKEND STREQUAL "JSONCPP")
    set(_jsoncpp_dir "${TK4CPP_THIRD_PARTY_FOLDER}/jsoncpp")
    if(NOT EXISTS "${_jsoncpp_dir}/include/json/json.h")
        message(FATAL_ERROR "TK4CPP JSON: vendored jsoncpp not found in ${_jsoncpp_dir} "
                            "(run: git submodule update --init 3rdParty/jsoncpp)")
    endif()
    set(_jsoncpp_sources
        "${_jsoncpp_dir}/src/lib_json/json_reader.cpp"
        "${_jsoncpp_dir}/src/lib_json/json_value.cpp"
        "${_jsoncpp_dir}/src/lib_json/json_writer.cpp"
    )
    # Third-party sources: their warnings are not ours to fix, so they are compiled silently.
    if(MSVC)
        set(_quiet /w)
    else()
        set(_quiet -w)
    endif()
    set_source_files_properties(${_jsoncpp_sources} PROPERTIES COMPILE_OPTIONS "${_quiet}")
    list(APPEND _sources src/backend/JsonCppBackend.cpp ${_jsoncpp_sources})
    set(_private_includes "${_jsoncpp_dir}/include")
elseif(TK4CPP_JSON_BACKEND STREQUAL "PICOJSON")
    set(_picojson_dir "${TK4CPP_THIRD_PARTY_FOLDER}/picojson")
    if(NOT EXISTS "${_picojson_dir}/picojson.h")
        message(FATAL_ERROR "TK4CPP JSON: vendored picojson not found in ${_picojson_dir} "
                            "(run: git submodule update --init 3rdParty/picojson)")
    endif()
    list(APPEND _sources src/backend/PicoJsonBackend.cpp)
    set(_private_includes "${_picojson_dir}")
else()
    set(_nlohmann_dir "${TK4CPP_THIRD_PARTY_FOLDER}/nlohmann-json")
    if(NOT EXISTS "${_nlohmann_dir}/include/nlohmann/json.hpp")
        message(FATAL_ERROR "TK4CPP JSON: vendored nlohmann/json not found in ${_nlohmann_dir} "
                            "(run: git submodule update --init 3rdParty/nlohmann-json)")
    endif()
    list(APPEND _sources src/backend/NlohmannBackend.cpp)
    set(_private_includes "${_nlohmann_dir}/include")
endif()

tk4cpp_add_module(
    NAME                    JSON
    DESCRIPTION             "Backend-independent JSON value, parser and serializer (jsoncpp, picojson or nlohmann/json backend)"
    SOURCES                 ${_sources}
    PRIVATE_SYSTEM_INCLUDES ${_private_includes}
)
