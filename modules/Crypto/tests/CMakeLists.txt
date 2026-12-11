# One GoogleTest executable for the whole module: TK4CPP_Crypto_tests.
tk4cpp_add_tests(
    MODULE Crypto
    SOURCES CryptoTest.cpp SignatureTest.cpp PasswordTest.cpp
)
