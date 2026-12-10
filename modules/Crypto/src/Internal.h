/**
 * @file Internal.h
 * @brief Private helpers shared by the Crypto implementation files. Not installed.
 *
 * @details
 * OpenSSL rejects a zero-length input whose pointer is null (for example the key of an empty
 * HMAC or the IKM of an empty HKDF): it fails with an error instead of treating the input as
 * empty. A default-constructed or empty `std::span` may report a null `data()`, so every
 * pointer passed to OpenSSL goes through nonNullData().
 *
 * @see https://docs.openssl.org/3.0/man7/EVP_MAC-HMAC/
 * @see https://docs.openssl.org/3.0/man7/EVP_KDF-HKDF/
 */
#pragma once

#include <cstddef>
#include <span>

namespace TK4CPP::Crypto::detail {

/**
 * @brief Returns a non-null pointer for any span, including an empty one.
 *
 * @details
 * For a non-empty span the real data pointer is returned. For an empty span a pointer to a
 * static zero byte is returned, so OpenSSL always receives a valid address; the length passed
 * next to it is zero, so the byte is never read.
 *
 * @param s Span to expose to OpenSSL.
 * @return A non-null pointer valid for at least `s.size()` bytes.
 */
inline const void* nonNullData(std::span<const std::byte> s) noexcept {
    static constexpr std::byte kZero{0};
    return s.empty() ? static_cast<const void*>(&kZero) : static_cast<const void*>(s.data());
}

} // namespace TK4CPP::Crypto::detail
