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
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

/**
 * @brief Encodes bytes as standard base64 (RFC 4648) without padding, as the PHC string format requires.
 *
 * @param in Bytes to encode. May be empty.
 * @return The encoded text, 4 characters per 3 bytes, rounded up, with no `=` padding.
 */
inline std::string base64NoPadEncode(std::span<const std::byte> in) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() * 4 + 2) / 3);
    std::size_t i = 0;
    for (; i + 3 <= in.size(); i += 3) {
        const std::uint32_t v = (static_cast<std::uint32_t>(in[i]) << 16) |
                                (static_cast<std::uint32_t>(in[i + 1]) << 8) |
                                static_cast<std::uint32_t>(in[i + 2]);
        out += kAlphabet[(v >> 18) & 0x3F];
        out += kAlphabet[(v >> 12) & 0x3F];
        out += kAlphabet[(v >> 6) & 0x3F];
        out += kAlphabet[v & 0x3F];
    }
    const std::size_t rest = in.size() - i;
    if (rest == 1) {
        const std::uint32_t v = static_cast<std::uint32_t>(in[i]) << 16;
        out += kAlphabet[(v >> 18) & 0x3F];
        out += kAlphabet[(v >> 12) & 0x3F];
    } else if (rest == 2) {
        const std::uint32_t v = (static_cast<std::uint32_t>(in[i]) << 16) |
                                (static_cast<std::uint32_t>(in[i + 1]) << 8);
        out += kAlphabet[(v >> 18) & 0x3F];
        out += kAlphabet[(v >> 12) & 0x3F];
        out += kAlphabet[(v >> 6) & 0x3F];
    }
    return out;
}

/**
 * @brief Decodes unpadded standard base64 strictly.
 *
 * @details
 * Only the standard alphabet is accepted, with no padding and no whitespace. The result must
 * re-encode to exactly the input, which rejects non-canonical trailing bits and any length that
 * cannot come from whole bytes.
 *
 * @param in Text to decode.
 * @return The bytes, or `std::nullopt` when the text is not canonical unpadded base64.
 */
inline std::optional<std::vector<std::byte>> base64NoPadDecode(std::string_view in) {
    const auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    if (in.size() % 4 == 1) {
        return std::nullopt;
    }
    std::vector<std::byte> out;
    out.reserve(in.size() * 3 / 4);
    std::uint32_t acc = 0;
    int bits = 0;
    for (const char c : in) {
        const int v = value(c);
        if (v < 0) {
            return std::nullopt;
        }
        acc = (acc << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::byte>((acc >> bits) & 0xFF));
        }
    }
    if (base64NoPadEncode(out) != in) {
        return std::nullopt;
    }
    return out;
}

} // namespace TK4CPP::Crypto::detail
