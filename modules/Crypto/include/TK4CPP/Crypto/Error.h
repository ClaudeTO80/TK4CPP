/**
 * @file Error.h
 * @brief Error type shared by every TK4CPP::Crypto operation.
 *
 * @details
 * Every fallible operation of the module reports failure through `Result<T>`, that is
 * `std::expected<T, Error>`. An Error carries a machine-readable ErrorCode and a
 * human-readable message. The message is for logs only: do not match on its text.
 *
 * @par References
 *  - [OpenSSL 3.0 error handling](https://docs.openssl.org/3.0/man7/ERR/) (the origin of
 *    OpenSSL-level failures reported as OpenSslFailure).
 */
#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "TK4CPP/Crypto/Export.h"

/**
 * @namespace TK4CPP::Crypto
 * @brief Cryptographic primitives: hashes, MACs, KDFs, random bytes, constant-time comparison,
 *        secure wipe, asymmetric signatures (Ed25519, ECDSA P-256, RSA) and password hashing.
 *        OpenSSL is used internally and is never exposed in the public headers.
 */
namespace TK4CPP::Crypto {

/**
 * @brief Reason why a cryptographic operation failed.
 *
 * @see Error
 * @see toString(ErrorCode)
 */
enum class ErrorCode {
    OpenSslFailure,    ///< An OpenSSL call failed (for example, the library could not allocate a context).
    InvalidLength,     ///< A length is outside the range allowed by the primitive (see each function).
    InvalidState,      ///< A stream was used after finish() or after being moved from.
    InvalidKey,        ///< A key is malformed, encrypted, too weak, or does not match the scheme used with it.
    InvalidFormat,     ///< An encoded input (PEM text, PHC password hash) does not follow its format.
    UnsupportedScheme, ///< The scheme or key type is not supported by this build.
};

/**
 * @brief Failure description returned by the TK4CPP::Crypto API.
 *
 * @see ErrorCode
 */
struct TK4CPP_CRYPTO_EXPORT Error {
    ErrorCode code;      ///< Machine-readable reason.
    std::string message; ///< Human-readable detail, for logs.
};

/**
 * @brief Result type used by every fallible operation of the module.
 *
 * @tparam T Value type on success. `void` is allowed.
 */
template <class T>
using Result = std::expected<T, Error>;

/**
 * @brief Returns the name of an ErrorCode as a string literal.
 *
 * @param code Error code to name.
 * @return A static string such as `"OpenSslFailure"`. Never empty.
 */
TK4CPP_CRYPTO_EXPORT std::string_view toString(ErrorCode code) noexcept;

} // namespace TK4CPP::Crypto
