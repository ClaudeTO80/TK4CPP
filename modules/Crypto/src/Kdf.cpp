/**
 * @file Kdf.cpp
 * @brief Implementation of HKDF-SHA256 with the OpenSSL 3 EVP_KDF API.
 *
 * @details
 * The HKDF `EVP_KDF` takes the digest name, the input keying material, the salt and the info as
 * OSSL_PARAM values. The output length is checked against RFC 5869 before OpenSSL is called.
 *
 * @see include/TK4CPP/Crypto/Kdf.h
 * @see https://docs.openssl.org/3.0/man7/EVP_KDF-HKDF/
 */
#include "TK4CPP/Crypto/Kdf.h"

#include <openssl/core_names.h>
#include <openssl/kdf.h>
#include <openssl/params.h>

#include <memory>

#include "Internal.h"

namespace TK4CPP::Crypto {

/**
 * @details
 * Validates the length first, then fetches the HKDF implementation, builds the parameter list
 * with `OSSL_PARAM_construct_octet_string` (which references the caller's buffers without
 * copying them), and derives the key into a vector sized to @p length.
 */
Result<std::vector<std::byte>> hkdfSha256(std::span<const std::byte> ikm,
                                          std::span<const std::byte> salt,
                                          std::span<const std::byte> info,
                                          std::size_t length) {
    if (length > kHkdfSha256MaxLength) {
        return std::unexpected(Error{ErrorCode::InvalidLength,
                                     "HKDF-SHA256 output longer than 255 * 32 bytes"});
    }
    std::vector<std::byte> out(length);
    if (length == 0) {
        return out;
    }

    const auto fail = [](const char* what) {
        return std::unexpected(Error{ErrorCode::OpenSslFailure, what});
    };

    std::unique_ptr<EVP_KDF, decltype(&EVP_KDF_free)> kdf(EVP_KDF_fetch(nullptr, "HKDF", nullptr),
                                                          EVP_KDF_free);
    if (!kdf) {
        return fail("EVP_KDF_fetch(HKDF) failed");
    }
    std::unique_ptr<EVP_KDF_CTX, decltype(&EVP_KDF_CTX_free)> ctx(EVP_KDF_CTX_new(kdf.get()),
                                                                  EVP_KDF_CTX_free);
    if (!ctx) {
        return fail("EVP_KDF_CTX_new failed");
    }

    // OpenSSL 3 expects non-const pointers in OSSL_PARAM; it does not write through them.
    // detail::nonNullData() keeps empty inputs non-null, which OpenSSL requires (see Internal.h).
    char digestName[] = "SHA256";
    const auto mutableData = [](std::span<const std::byte> s) {
        return const_cast<void*>(detail::nonNullData(s));
    };
    OSSL_PARAM params[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digestName, 0),
        OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, mutableData(ikm), ikm.size()),
        OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, mutableData(salt), salt.size()),
        OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO, mutableData(info), info.size()),
        OSSL_PARAM_construct_end(),
    };

    if (EVP_KDF_derive(ctx.get(), reinterpret_cast<unsigned char*>(out.data()), out.size(), params) != 1) {
        return fail("EVP_KDF_derive failed");
    }
    return out;
}

} // namespace TK4CPP::Crypto
