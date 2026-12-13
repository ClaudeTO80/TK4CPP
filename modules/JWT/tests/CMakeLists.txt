tk4cpp_add_tests(
    MODULE  JWT
    SOURCES JWTHandlerTest.cpp JWTTimingTest.cpp TokenTest.cpp LoginTest.cpp
)

# The timing test includes the module's private ConstantTime.h, which lives in src/.
target_include_directories(TK4CPP_JWT_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
# The interoperability tests use jwt-cpp directly, so the test target needs its headers.
target_include_directories(TK4CPP_JWT_tests PRIVATE "${TK4CPP_THIRD_PARTY_FOLDER}/jwt-cpp/include")
target_include_directories(TK4CPP_JWT_tests PRIVATE "${TK4CPP_THIRD_PARTY_FOLDER}/nlohmann-json/include")
# jwt-cpp code inlined into the test calls OpenSSL directly, and the module links OpenSSL privately.
target_link_libraries(TK4CPP_JWT_tests PRIVATE OpenSSL::Crypto)

# Interoperability with Python cryptography, in both directions. Off by default: it needs a python3 interpreter
# with the `cryptography` package. Enable with -DTK4CPP_JWT_INTEROP_TESTS=ON.
option(TK4CPP_JWT_INTEROP_TESTS "Cross-check JWT signatures with Python cryptography (needs python3 + cryptography)" OFF)
if(TK4CPP_JWT_INTEROP_TESTS)
    find_package(Python3 COMPONENTS Interpreter)
    if(NOT Python3_Interpreter_FOUND)
        message(FATAL_ERROR "TK4CPP_JWT_INTEROP_TESTS needs a python3 interpreter")
    endif()
    execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import cryptography"
                    RESULT_VARIABLE _jwt_interop_py OUTPUT_QUIET ERROR_QUIET)
    if(NOT _jwt_interop_py EQUAL 0)
        message(FATAL_ERROR "TK4CPP_JWT_INTEROP_TESTS needs the python 'cryptography' package for ${Python3_EXECUTABLE}")
    endif()

    add_executable(TK4CPP_JWT_interop interop/interop.cpp)
    target_link_libraries(TK4CPP_JWT_interop PRIVATE TK4CPP::JWT TK4CPP::Crypto)
    target_compile_options(TK4CPP_JWT_interop PRIVATE -Wall -Wextra -Wpedantic)

    set(_jwt_interop_py_script "${CMAKE_CURRENT_SOURCE_DIR}/interop/interop.py")
    set(_jwt_interop_cpp_dir "${CMAKE_CURRENT_BINARY_DIR}/interop_cpp")
    set(_jwt_interop_py_dir "${CMAKE_CURRENT_BINARY_DIR}/interop_py")
    file(MAKE_DIRECTORY "${_jwt_interop_cpp_dir}" "${_jwt_interop_py_dir}")

    add_test(NAME JWTInterop_CppIssue
             COMMAND TK4CPP_JWT_interop issue "${_jwt_interop_cpp_dir}")
    add_test(NAME JWTInterop_PyVerifiesCpp
             COMMAND "${Python3_EXECUTABLE}" "${_jwt_interop_py_script}" py-verify-cpp "${_jwt_interop_cpp_dir}")
    add_test(NAME JWTInterop_PyIssue
             COMMAND "${Python3_EXECUTABLE}" "${_jwt_interop_py_script}" py-issue "${_jwt_interop_py_dir}")
    add_test(NAME JWTInterop_CppVerifiesPy
             COMMAND TK4CPP_JWT_interop verify "${_jwt_interop_py_dir}")

    set_tests_properties(JWTInterop_PyVerifiesCpp PROPERTIES DEPENDS JWTInterop_CppIssue)
    set_tests_properties(JWTInterop_CppVerifiesPy PROPERTIES DEPENDS JWTInterop_PyIssue)
endif()
