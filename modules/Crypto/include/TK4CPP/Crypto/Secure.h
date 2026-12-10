/**
 * @file Secure.h
 * @brief Constant-time comparison and secure wipe of secret data.
 *
 * @details
 * Two rules keep secrets from leaking through timing and through memory reuse:
 * - Compare secrets (tags, signatures, tokens) with constantTimeEqual(). A normal `==` returns
 *   as soon as it finds a difference, and the response time then reveals how many leading bytes
 *   were right.
 * - Erase secrets with secureWipe() when they are no longer needed. A plain `memset` before
 *   the end of the lifetime of a buffer may be removed by the optimiser; secureWipe() is not.
 *
 * @par References
 *  - [OpenSSL CRYPTO_memcmp(3)](https://docs.openssl.org/3.0/man3/CRYPTO_memcmp/)
 *  - [OpenSSL OPENSSL_cleanse(3)](https://docs.openssl.org/3.0/man3/OPENSSL_cleanse/)
 *  - [CWE-208, observable timing discrepancy](https://cwe.mitre.org/data/definitions/208.html)
 *  - [CWE-14, compiler removal of code to clear buffers](https://cwe.mitre.org/data/definitions/14.html)
 */
#pragma once

#include <cstddef>
#include <span>

#include "TK4CPP/Crypto/Export.h"

namespace TK4CPP::Crypto {

/**
 * @brief Compares two byte ranges in time that does not depend on where they differ.
 *
 * @details
 * Every byte of both ranges is read; the loop never returns early at the first difference.
 * The lengths are compared first, so the length of a secret may be observable: keep lengths
 * public (for example, a fixed-size tag).
 *
 * @param a First range.
 * @param b Second range.
 * @return True if both ranges have the same length and the same bytes. Two empty ranges are equal.
 *
 * @see https://docs.openssl.org/3.0/man3/CRYPTO_memcmp/
 */
TK4CPP_CRYPTO_EXPORT bool constantTimeEqual(std::span<const std::byte> a,
                                            std::span<const std::byte> b) noexcept;

/**
 * @brief Overwrites a buffer with zeros in a way the compiler may not optimise away.
 *
 * @details
 * Call it on every buffer that held a key, password or other secret before the buffer is
 * released. An empty span is a no-op.
 *
 * @param data Buffer to clear.
 *
 * @see https://docs.openssl.org/3.0/man3/OPENSSL_cleanse/
 */
TK4CPP_CRYPTO_EXPORT void secureWipe(std::span<std::byte> data) noexcept;

} // namespace TK4CPP::Crypto
