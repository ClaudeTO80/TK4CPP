/**
 * @file Mac.cpp
 * @brief Implementation of HMAC-SHA256 with the OpenSSL 3 EVP_MAC API.
 *
 * @details
 * Uses EVP_MAC_fetch with the name `HMAC` and sets the digest parameter to `SHA256`. The same
 * API is used by the JWT module (`modules/JWT/src/JWTHandler.cpp`), so the two agree.
 *
 * @see include/TK4CPP/Crypto/Mac.h
 * @see https://docs.openssl.org/3.0/man7/EVP_MAC-HMAC/
 */
#include "TK4CPP/Crypto/Mac.h"

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/params.h>

#include <memory>

#include "Internal.h"

namespace TK4CPP::Crypto {

/**
 * @details
 * Each OpenSSL object is owned by a unique_ptr with its free function as deleter, so every
 * early return releases what was allocated. The key is passed to EVP_MAC_init and copied by
 * OpenSSL; this function does not keep a copy of it.
 */
Result<Digest> hmacSha256(std::span<const std::byte> key, std::span<const std::byte> data) {
    const auto fail = [](const char* what) {
        return std::unexpected(Error{ErrorCode::OpenSslFailure, what});
    };

    std::unique_ptr<EVP_MAC, decltype(&EVP_MAC_free)> mac(EVP_MAC_fetch(nullptr, "HMAC", nullptr),
                                                          EVP_MAC_free);
    if (!mac) {
        return fail("EVP_MAC_fetch(HMAC) failed");
    }
    std::unique_ptr<EVP_MAC_CTX, decltype(&EVP_MAC_CTX_free)> ctx(EVP_MAC_CTX_new(mac.get()),
                                                                  EVP_MAC_CTX_free);
    if (!ctx) {
        return fail("EVP_MAC_CTX_new failed");
    }

    // OpenSSL 3 expects a non-const C string for the parameter value.
    char digestName[] = "SHA256";
    OSSL_PARAM params[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_DIGEST, digestName, 0),
        OSSL_PARAM_construct_end(),
    };

    if (EVP_MAC_init(ctx.get(), static_cast<const unsigned char*>(detail::nonNullData(key)), key.size(),
                     params) != 1) {
        return fail("EVP_MAC_init failed");
    }
    if (!data.empty() &&
        EVP_MAC_update(ctx.get(), static_cast<const unsigned char*>(detail::nonNullData(data)), data.size()) != 1) {
        return fail("EVP_MAC_update failed");
    }

    Digest tag{};
    std::size_t written = 0;
    if (EVP_MAC_final(ctx.get(), tag.data(), &written, tag.size()) != 1 || written != tag.size()) {
        return fail("EVP_MAC_final failed");
    }
    return tag;
}

} // namespace TK4CPP::Crypto
