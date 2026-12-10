/**
 * @file Secure.cpp
 * @brief Implementation of the constant-time comparison and the secure wipe.
 *
 * @details
 * Both functions delegate to OpenSSL: CRYPTO_memcmp reads every byte of both ranges, and
 * OPENSSL_cleanse is written so the compiler cannot drop the zeroing as a dead store.
 *
 * @see include/TK4CPP/Crypto/Secure.h
 */
#include "TK4CPP/Crypto/Secure.h"

#include <openssl/crypto.h>

#include <cstddef>

namespace TK4CPP::Crypto {

/**
 * @details
 * The lengths are compared first. Only when they match is the byte comparison run, so the
 * comparison time depends on the length of the inputs and not on their contents.
 */
bool constantTimeEqual(std::span<const std::byte> a, std::span<const std::byte> b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    if (a.empty()) {
        return true;
    }
    return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

/**
 * @details
 * An empty span is skipped, so OPENSSL_cleanse is never called with a null pointer.
 */
void secureWipe(std::span<std::byte> data) noexcept {
    if (!data.empty()) {
        OPENSSL_cleanse(data.data(), data.size());
    }
}

} // namespace TK4CPP::Crypto
