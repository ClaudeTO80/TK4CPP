tk4cpp_add_tests(
    MODULE  JWT
    SOURCES JWTHandlerTest.cpp
)

# The interoperability tests use jwt-cpp directly, so the test target needs its headers.
target_include_directories(TK4CPP_JWT_tests PRIVATE "${TK4CPP_THIRD_PARTY_FOLDER}/jwt-cpp/include")
# jwt-cpp code inlined into the test calls OpenSSL directly, and the module links OpenSSL privately.
target_link_libraries(TK4CPP_JWT_tests PRIVATE OpenSSL::Crypto)
