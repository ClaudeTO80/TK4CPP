# nlohmann-json (MIT) is the JSON library behind the jwt-cpp traits, so picojson is not used here.
# jwt-cpp (header-only, MIT) is vendored in ${TK4CPP_THIRD_PARTY_FOLDER}/jwt-cpp and only used by the implementation,
# so it never shows up in the public interface of this module. It needs OpenSSL.
set(_jwtcpp_include "${TK4CPP_THIRD_PARTY_FOLDER}/jwt-cpp/include")
if(NOT EXISTS "${_jwtcpp_include}/jwt-cpp/jwt.h")
    message(FATAL_ERROR "TK4CPP JWT: vendored jwt-cpp not found in ${_jwtcpp_include}")
endif()

# The cryptographic primitives (HMAC-SHA256, HKDF-SHA256, random bytes, constant-time compare, wipe) come from
# the TK4CPP Crypto module. OpenSSL 3.0 is still needed directly because jwt-cpp includes its headers.
find_package(OpenSSL 3.0 REQUIRED)

# The key-file loader uses the Windows security API on Windows (owner and access list checks).
set(_jwt_platform_libs)
if(WIN32)
    set(_jwt_platform_libs advapi32)
endif()

tk4cpp_add_module(
    NAME            JWT
    DESCRIPTION     "JSON Web Token creation and validation"
    SOURCES         src/JWTHandler.cpp src/KeyFile.cpp src/Token.cpp src/Login.cpp
    MODULE_DEPENDS  Crypto
    PRIVATE_LINK    OpenSSL::Crypto ${_jwt_platform_libs}
    PRIVATE_PACKAGES OpenSSL
    PRIVATE_SYSTEM_INCLUDES "${_jwtcpp_include};${TK4CPP_THIRD_PARTY_FOLDER}/nlohmann-json/include"
)
