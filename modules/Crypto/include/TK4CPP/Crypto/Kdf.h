/**
 * @file Kdf.h
 * @brief HKDF-SHA256 key derivation (extract-and-expand).
 *
 * @details
 * HKDF turns a source of keying material (for example a master secret) into one or more keys
 * bound to a context string (`info`). Using different `info` values yields independent keys
 * from the same master secret. The salt is optional and randomises the extraction step.
 *
 * @par References
 *  - [RFC 5869, HKDF](https://www.rfc-editor.org/rfc/rfc5869)
 *
 * @see hmacSha256
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "TK4CPP/Crypto/Error.h"
#include "TK4CPP/Crypto/Export.h"

namespace TK4CPP::Crypto {

/**
 * @brief Largest output HKDF-SHA256 can produce: 255 blocks of 32 bytes (RFC 5869, section 2.3).
 */
inline constexpr std::size_t kHkdfSha256MaxLength = 255 * 32;

/**
 * @brief Derives keying material with HKDF-SHA256.
 *
 * @details
 * Runs the extract step with @p salt (an empty salt is replaced by 32 zero bytes, as RFC 5869
 * prescribes), then the expand step with @p info, producing @p length bytes. A zero @p length
 * returns an empty vector.
 *
 * @param ikm Input keying material, for example a master secret. May be empty.
 * @param salt Optional salt. May be empty.
 * @param info Optional context string. May be empty.
 * @param length Number of output bytes, 0 to kHkdfSha256MaxLength.
 * @return The derived bytes, or an Error with code InvalidLength (length above the maximum) or
 *         OpenSslFailure.
 */
TK4CPP_CRYPTO_EXPORT Result<std::vector<std::byte>> hkdfSha256(std::span<const std::byte> ikm,
                                                               std::span<const std::byte> salt,
                                                               std::span<const std::byte> info,
                                                               std::size_t length);

} // namespace TK4CPP::Crypto
