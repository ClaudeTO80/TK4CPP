/**
 * @file Password.cpp
 * @brief Implementation of PBKDF2-HMAC-SHA256 password hashing in the PHC string format.
 *
 * @details
 * PBKDF2 comes from OpenSSL's EVP_KDF interface. The salt comes from TK4CPP::Crypto's random
 * source, and the comparison of the stored and the computed hash uses constantTimeEqual().
 *
 * @see include/TK4CPP/Crypto/Password.h
 */
#include "TK4CPP/Crypto/Password.h"

#include <openssl/core_names.h>
#include <openssl/kdf.h>
#include <openssl/params.h>

#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#include "Internal.h"
#include "TK4CPP/Crypto/Random.h"
#include "TK4CPP/Crypto/Secure.h"

namespace TK4CPP::Crypto {

namespace {

using detail::base64NoPadDecode;
using detail::base64NoPadEncode;

/// Salt length of a new hash, in bytes.
constexpr std::size_t kSaltBytes = 16;

/// Output length of a new hash, in bytes (the SHA-256 output size).
constexpr std::size_t kHashBytes = 32;

/// Bounds on a salt or hash read from a stored string. They reject strings too short to be meaningful.
constexpr std::size_t kMinStoredBytes = 8;
constexpr std::size_t kMaxStoredBytes = 64;

constexpr std::string_view kPrefix = "$pbkdf2-sha256$";

Error invalidFormat(const char* what) {
    return Error{ErrorCode::InvalidFormat, what};
}

/**
 * @brief Derives a PBKDF2-HMAC-SHA256 key.
 *
 * @param password Password bytes. Must not be empty.
 * @param salt Salt bytes.
 * @param iterations PBKDF2 iteration count.
 * @param length Output length in bytes.
 * @return The derived key, or `OpenSslFailure`.
 */
Result<std::vector<std::byte>> pbkdf2Sha256(std::span<const std::byte> password,
                                            std::span<const std::byte> salt,
                                            std::uint32_t iterations, std::size_t length) {
    const auto fail = [](const char* what) {
        return std::unexpected(Error{ErrorCode::OpenSslFailure, what});
    };

    std::vector<std::byte> out(length);
    std::unique_ptr<EVP_KDF, decltype(&EVP_KDF_free)> kdf(EVP_KDF_fetch(nullptr, "PBKDF2", nullptr),
                                                          EVP_KDF_free);
    if (!kdf) {
        return fail("EVP_KDF_fetch(PBKDF2) failed");
    }
    std::unique_ptr<EVP_KDF_CTX, decltype(&EVP_KDF_CTX_free)> ctx(EVP_KDF_CTX_new(kdf.get()),
                                                                  EVP_KDF_CTX_free);
    if (!ctx) {
        return fail("EVP_KDF_CTX_new failed");
    }

    // OpenSSL 3 takes non-const pointers in OSSL_PARAM and does not write through them.
    char digestName[] = "SHA256";
    std::uint64_t iterationCount = iterations;
    OSSL_PARAM params[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digestName, 0),
        OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_PASSWORD,
                                          const_cast<void*>(detail::nonNullData(password)), password.size()),
        OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT,
                                          const_cast<void*>(detail::nonNullData(salt)), salt.size()),
        OSSL_PARAM_construct_uint64(OSSL_KDF_PARAM_ITER, &iterationCount),
        OSSL_PARAM_END,
    };
    if (EVP_KDF_derive(ctx.get(), reinterpret_cast<unsigned char*>(out.data()), out.size(), params) != 1) {
        return fail("EVP_KDF_derive(PBKDF2) failed");
    }
    return out;
}

/// Bytes of a text, as a span, for the password and the decoded salt.
std::span<const std::byte> asBytes(std::string_view text) {
    return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
}

/// Parsed fields of a PHC PBKDF2-SHA256 string.
struct ParsedHash {
    std::uint32_t iterations;
    std::vector<std::byte> salt;
    std::vector<std::byte> hash;
};

/**
 * @brief Parses `$pbkdf2-sha256$i=<n>$<salt>$<hash>`.
 *
 * @param encoded Text to parse.
 * @return The fields, or `InvalidFormat` for any deviation from the layout.
 */
Result<ParsedHash> parseHash(std::string_view encoded) {
    if (encoded.substr(0, kPrefix.size()) != kPrefix) {
        return std::unexpected(invalidFormat("not a PBKDF2-SHA256 PHC string"));
    }
    std::string_view rest = encoded.substr(kPrefix.size());

    const std::size_t iterSep = rest.find('$');
    if (iterSep == std::string_view::npos) {
        return std::unexpected(invalidFormat("missing iteration field"));
    }
    const std::string_view iterField = rest.substr(0, iterSep);
    if (iterField.size() < 3 || iterField.substr(0, 2) != "i=") {
        return std::unexpected(invalidFormat("iteration field must be i=<n>"));
    }
    std::uint64_t iterations = 0;
    for (const char c : iterField.substr(2)) {
        if (c < '0' || c > '9') {
            return std::unexpected(invalidFormat("iteration count is not a number"));
        }
        iterations = iterations * 10 + static_cast<std::uint64_t>(c - '0');
        if (iterations > kMaxPasswordIterations) {
            return std::unexpected(Error{ErrorCode::InvalidLength, "iteration count is too large"});
        }
    }
    rest = rest.substr(iterSep + 1);

    const std::size_t saltSep = rest.find('$');
    if (saltSep == std::string_view::npos) {
        return std::unexpected(invalidFormat("missing salt field"));
    }
    auto salt = base64NoPadDecode(rest.substr(0, saltSep));
    if (!salt || salt->size() < kMinStoredBytes || salt->size() > kMaxStoredBytes) {
        return std::unexpected(invalidFormat("salt is not canonical base64 of a valid length"));
    }
    const std::string_view hashField = rest.substr(saltSep + 1);
    if (hashField.find('$') != std::string_view::npos) {
        return std::unexpected(invalidFormat("unexpected field after the hash"));
    }
    auto hash = base64NoPadDecode(hashField);
    if (!hash || hash->size() < kMinStoredBytes || hash->size() > kMaxStoredBytes) {
        return std::unexpected(invalidFormat("hash is not canonical base64 of a valid length"));
    }
    return ParsedHash{static_cast<std::uint32_t>(iterations), std::move(*salt), std::move(*hash)};
}

} // namespace

Result<std::string> hashPassword(std::string_view password, PasswordHashParams params) {
    if (password.empty() || password.size() > kMaxPasswordBytes) {
        return std::unexpected(Error{ErrorCode::InvalidLength,
                                     "password must be between 1 and " + std::to_string(kMaxPasswordBytes) +
                                         " bytes"});
    }
    if (params.iterations < kMinPasswordIterationsToHash || params.iterations > kMaxPasswordIterations) {
        return std::unexpected(Error{ErrorCode::InvalidLength, "iteration count is out of bounds"});
    }

    auto salt = randomBytes(kSaltBytes);
    if (!salt) {
        return std::unexpected(salt.error());
    }
    auto hash = pbkdf2Sha256(asBytes(password), *salt, params.iterations, kHashBytes);
    if (!hash) {
        return std::unexpected(hash.error());
    }

    std::string out(kPrefix);
    out += "i=" + std::to_string(params.iterations) + "$";
    out += base64NoPadEncode(*salt) + "$";
    out += base64NoPadEncode(*hash);
    return out;
}

Result<bool> verifyPassword(std::string_view password, std::string_view encodedHash) {
    if (password.empty() || password.size() > kMaxPasswordBytes) {
        return std::unexpected(Error{ErrorCode::InvalidLength, "password is out of bounds"});
    }
    auto parsed = parseHash(encodedHash);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    if (parsed->iterations < kMinPasswordIterationsToVerify) {
        return std::unexpected(Error{ErrorCode::InvalidLength, "iteration count is below the verify minimum"});
    }
    auto computed = pbkdf2Sha256(asBytes(password), parsed->salt, parsed->iterations, parsed->hash.size());
    if (!computed) {
        return std::unexpected(computed.error());
    }
    return constantTimeEqual(*computed, parsed->hash);
}

Result<bool> passwordNeedsRehash(std::string_view encodedHash, std::uint32_t targetIterations) {
    auto parsed = parseHash(encodedHash);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    return parsed->iterations < targetIterations;
}

} // namespace TK4CPP::Crypto
