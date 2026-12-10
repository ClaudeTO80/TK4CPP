/**
 * @file Mac.h
 * @brief HMAC-SHA256 message authentication code.
 *
 * @details
 * HMAC authenticates a message with a secret key: the tag changes if either the key or the
 * message changes. HS256 JSON Web Tokens use exactly this primitive. Compare tags with
 * constantTimeEqual(), never with `==`.
 *
 * @par References
 *  - [RFC 2104, HMAC](https://www.rfc-editor.org/rfc/rfc2104)
 *  - [RFC 4231, HMAC-SHA-2 test vectors](https://www.rfc-editor.org/rfc/rfc4231)
 *
 * @see constantTimeEqual
 */
#pragma once

#include <cstddef>
#include <span>

#include "TK4CPP/Crypto/Error.h"
#include "TK4CPP/Crypto/Export.h"
#include "TK4CPP/Crypto/Hash.h"

namespace TK4CPP::Crypto {

/**
 * @brief Computes HMAC-SHA256 of @p data under @p key.
 *
 * @details
 * Keys of any length are accepted. A key longer than the SHA-256 block (64 bytes) is hashed
 * first, as specified by RFC 2104. An empty key is accepted (RFC 4231 does not forbid it, and
 * OpenSSL computes the MAC normally).
 *
 * @param key Secret key. May be empty.
 * @param data Message to authenticate. May be empty.
 * @return The 32-byte tag, or an Error with code OpenSslFailure.
 */
TK4CPP_CRYPTO_EXPORT Result<Digest> hmacSha256(std::span<const std::byte> key,
                                               std::span<const std::byte> data);

} // namespace TK4CPP::Crypto
