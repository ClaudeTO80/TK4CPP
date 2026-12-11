/**
 * @file Password.h
 * @brief Password hashing with PBKDF2-HMAC-SHA256 in the PHC string format.
 *
 * @details
 * A hash is stored as one text string, for example
 * `$pbkdf2-sha256$i=600000$<salt>$<hash>`, where the salt and the hash are unpadded standard base64.
 * The iteration count is stored with the hash, so a stored hash keeps verifying after the default
 * changes. passwordNeedsRehash() tells a caller when to store a fresh hash at the next login.
 *
 * Hashing uses 16 random salt bytes and a 32-byte output. The default of 600 000 iterations follows
 * the OWASP recommendation for PBKDF2-HMAC-SHA256.
 *
 * @par References
 *  - [PHC string format](https://github.com/P-H-C/phc-string-format/blob/master/phc-sf-spec.md)
 *  - [RFC 8018 (PBKDF2)](https://www.rfc-editor.org/rfc/rfc8018)
 *  - [OWASP Password Storage Cheat Sheet](https://cheatsheetseries.owasp.org/cheatsheets/Password_Storage_Cheat_Sheet.html)
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "TK4CPP/Crypto/Error.h"
#include "TK4CPP/Crypto/Export.h"

namespace TK4CPP::Crypto {

/// Iteration count used by hashPassword() when none is given.
inline constexpr std::uint32_t kDefaultPasswordIterations = 600000;

/// Smallest iteration count hashPassword() accepts. A lower value is not a usable password hash.
inline constexpr std::uint32_t kMinPasswordIterationsToHash = 100000;

/// Smallest iteration count verifyPassword() accepts. Older hashes below the hashing minimum still verify.
inline constexpr std::uint32_t kMinPasswordIterationsToVerify = 1000;

/// Largest iteration count accepted in either direction. It bounds the work a stored hash can demand.
inline constexpr std::uint32_t kMaxPasswordIterations = 10000000;

/// Longest password accepted, in bytes. Longer input is rejected rather than truncated.
inline constexpr std::size_t kMaxPasswordBytes = 1024;

/**
 * @brief Parameters for hashPassword().
 */
struct TK4CPP_CRYPTO_EXPORT PasswordHashParams {
    std::uint32_t iterations = kDefaultPasswordIterations; ///< PBKDF2 iteration count, within the hashing bounds.
};

/**
 * @brief Hashes a password with a fresh random salt.
 *
 * @param password Password to hash. Must be between 1 and kMaxPasswordBytes bytes.
 * @param params Iteration count. Must be between kMinPasswordIterationsToHash and kMaxPasswordIterations.
 * @return The PHC string to store, or `InvalidLength` for a bad password or iteration count,
 *         or `OpenSslFailure`.
 */
TK4CPP_CRYPTO_EXPORT Result<std::string> hashPassword(std::string_view password,
                                                      PasswordHashParams params = {});

/**
 * @brief Checks a password against a stored PHC hash.
 *
 * @param password Password to check.
 * @param encodedHash PHC string produced by hashPassword().
 * @return `true` when the password matches, `false` when it does not. The comparison is constant-time.
 *         Returns `InvalidFormat` when @p encodedHash is not a PBKDF2-SHA256 PHC string, and
 *         `InvalidLength` when the password or the iteration count is out of bounds.
 */
TK4CPP_CRYPTO_EXPORT Result<bool> verifyPassword(std::string_view password, std::string_view encodedHash);

/**
 * @brief Tells whether a stored hash should be replaced with one at the current iteration count.
 *
 * @param encodedHash PHC string to examine.
 * @param targetIterations Iteration count the caller wants new hashes to use.
 * @return `true` when the stored iteration count is below @p targetIterations, `false` otherwise.
 *         Returns `InvalidFormat` for a string that is not a PBKDF2-SHA256 PHC string.
 */
TK4CPP_CRYPTO_EXPORT Result<bool> passwordNeedsRehash(std::string_view encodedHash,
                                                      std::uint32_t targetIterations);

} // namespace TK4CPP::Crypto
