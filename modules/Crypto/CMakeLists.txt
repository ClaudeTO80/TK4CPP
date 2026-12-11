# Crypto module: SHA-256 (one-shot and streaming), HMAC-SHA256, HKDF-SHA256, random bytes,
# constant-time comparison and secure wipe.
#
# OpenSSL 3.0 is required (EVP_MAC and EVP_KDF). It is a private dependency: no OpenSSL type
# appears in the public headers, so consumers do not need OpenSSL headers to compile against
# this module. The static library still needs OpenSSL at link time (PRIVATE_PACKAGES).
find_package(OpenSSL 3.0 REQUIRED)

tk4cpp_add_module(
    NAME             Crypto
    DESCRIPTION      "Cryptographic primitives: SHA-256, HMAC-SHA256, HKDF-SHA256, random bytes, constant-time comparison, secure wipe, Ed25519/ECDSA P-256/RSA signatures and PBKDF2 password hashing (OpenSSL 3, private)"
    SOURCES          src/Error.cpp src/Hash.cpp src/Mac.cpp src/Kdf.cpp src/Random.cpp src/Secure.cpp src/Signature.cpp src/Password.cpp
    PRIVATE_LINK     OpenSSL::Crypto
    PRIVATE_PACKAGES OpenSSL
)
