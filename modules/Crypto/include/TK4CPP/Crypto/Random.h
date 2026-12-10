/**
 * @file Random.h
 * @brief Cryptographically secure random bytes.
 *
 * @details
 * Bytes come from the OpenSSL random generator (`RAND_bytes`), which is seeded from the
 * operating system. Use them for keys, nonces and identifiers that must not be predictable.
 * Never use `std::rand` or `std::mt19937` for these purposes.
 *
 * @par References
 *  - [OpenSSL RAND_bytes(3)](https://docs.openssl.org/3.0/man3/RAND_bytes/)
 *  - [NIST SP 800-90A, random bit generators](https://csrc.nist.gov/pubs/sp/800/90/a/r1/final)
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "TK4CPP/Crypto/Error.h"
#include "TK4CPP/Crypto/Export.h"

namespace TK4CPP::Crypto {

/**
 * @brief Largest number of bytes one call can return.
 *
 * @details
 * `RAND_bytes` takes an `int` length, so requests above `INT_MAX` bytes are rejected with
 * InvalidLength instead of being truncated.
 */
inline constexpr std::size_t kRandomBytesMaxCount = 0x7fffffff;

/**
 * @brief Returns @p count cryptographically secure random bytes.
 *
 * @param count Number of bytes, 0 to kRandomBytesMaxCount. Zero returns an empty vector.
 * @return The random bytes, or an Error with code InvalidLength (count too large) or
 *         OpenSslFailure (the generator failed).
 */
TK4CPP_CRYPTO_EXPORT Result<std::vector<std::byte>> randomBytes(std::size_t count);

} // namespace TK4CPP::Crypto
