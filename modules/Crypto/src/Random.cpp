/**
 * @file Random.cpp
 * @brief Implementation of secure random bytes with OpenSSL RAND_bytes.
 *
 * @see include/TK4CPP/Crypto/Random.h
 * @see https://docs.openssl.org/3.0/man3/RAND_bytes/
 */
#include "TK4CPP/Crypto/Random.h"

#include <openssl/rand.h>

#include <cstddef>
#include <expected>
#include <vector>

namespace TK4CPP::Crypto {

/**
 * @details
 * Rejects counts above kRandomBytesMaxCount before allocating, so the `int` conversion required
 * by RAND_bytes cannot truncate. A zero count returns without calling OpenSSL.
 */
Result<std::vector<std::byte>> randomBytes(std::size_t count) {
    if (count > kRandomBytesMaxCount) {
        return std::unexpected(Error{ErrorCode::InvalidLength, "random request exceeds INT_MAX bytes"});
    }
    std::vector<std::byte> out(count);
    if (count == 0) {
        return out;
    }
    if (RAND_bytes(reinterpret_cast<unsigned char*>(out.data()), static_cast<int>(count)) != 1) {
        return std::unexpected(Error{ErrorCode::OpenSslFailure, "RAND_bytes failed"});
    }
    return out;
}

} // namespace TK4CPP::Crypto
