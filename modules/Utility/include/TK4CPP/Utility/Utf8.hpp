/**
 * @file Utf8.hpp
 * @brief UTF-8 helpers for file names and paths (header-only).
 * @details File names on POSIX are arbitrary byte strings, but JSON, browsers and most APIs need well-formed
 *          UTF-8. These helpers validate and repair names, and convert between std::filesystem::path and UTF-8
 *          text the same way on every platform.
 *
 *          Validity follows the Unicode well-formedness rules (the same as RFC 3629): overlong forms, UTF-16
 *          surrogates (U+D800..U+DFFF) and code points above U+10FFFF are ill-formed.
 *
 *          The well-formed sequences are:
 *          | Code points           | Byte 1     | Byte 2     | Byte 3     | Byte 4     |
 *          |-----------------------|------------|------------|------------|------------|
 *          | U+0000..U+007F        | 00..7F     |            |            |            |
 *          | U+0080..U+07FF        | C2..DF     | 80..BF     |            |            |
 *          | U+0800..U+FFFF*       | E0..EF     | 80..BF**   | 80..BF     |            |
 *          | U+10000..U+10FFFF     | F0..F4     | 80..BF***  | 80..BF     | 80..BF     |
 *
 *          * U+D800..U+DFFF (surrogates) are excluded. ** E0 requires byte 2 in A0..BF, ED requires 80..9F.
 *          *** F0 requires byte 2 in 90..BF, F4 requires 80..8F.
 * @since 0.1.0
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace TK4CPP::Utility
{
    /**
     * @brief Length in bytes of the well-formed UTF-8 sequence starting at @p s[i].
     * @details Only the lead byte and the required continuation bytes are inspected. The table in the file
     *          documentation lists the accepted ranges. A lead byte of C0, C1, F5..FF or a stray continuation byte
     *          (80..BF) is never a valid start.
     * @par Algorithm
     *      1. If the lead byte is below 0x80 return 1 (ASCII).
     *      2. If it is C2..DF, require one continuation byte; return 2.
     *      3. If it is E0..EF, require two continuation bytes; reject E0 with a second byte below A0 (overlong) and ED
     *         with a second byte above 9F (surrogates); return 3.
     *      4. If it is F0..F4, require three continuation bytes; reject F0 with a second byte below 90 (overlong) and
     *         F4 with a second byte above 8F (above U+10FFFF); return 4.
     *      5. Otherwise return 0.
     * @par Complexity
     *      O(1).
     * @param s Text to inspect.
     * @param i Index of the first byte of the sequence; must be less than <tt>s.size()</tt>.
     * @return 1..4 for a valid sequence (overlong forms, surrogates and code points above U+10FFFF are
     *         rejected), 0 if the bytes at @p i are not valid UTF-8. A continuation byte that runs past the end of
     *         @p s is treated as missing, so the function never reads out of bounds.
     */
    [[nodiscard]] inline std::size_t utf8SequenceLength(std::string_view s, std::size_t i) noexcept
    {
        auto const byte = [&](std::size_t k) { return static_cast<unsigned char>(s[k]); };
        unsigned char const lead = byte(i);
        if (lead < 0x80) return 1;
        auto const continuation = [&](std::size_t k) { return k < s.size() && (byte(k) & 0xC0) == 0x80; };
        if (lead >= 0xC2 && lead <= 0xDF) return continuation(i + 1) ? 2 : 0;
        if (lead >= 0xE0 && lead <= 0xEF) {
            if (!continuation(i + 1) || !continuation(i + 2)) return 0;
            unsigned char const second = byte(i + 1);
            if (lead == 0xE0 && second < 0xA0) return 0; // overlong
            if (lead == 0xED && second > 0x9F) return 0; // UTF-16 surrogates
            return 3;
        }
        if (lead >= 0xF0 && lead <= 0xF4) {
            if (!continuation(i + 1) || !continuation(i + 2) || !continuation(i + 3)) return 0;
            unsigned char const second = byte(i + 1);
            if (lead == 0xF0 && second < 0x90) return 0; // overlong
            if (lead == 0xF4 && second > 0x8F) return 0; // above U+10FFFF
            return 4;
        }
        return 0;
    }

    /**
     * @brief True if every byte of @p s belongs to a well-formed UTF-8 sequence.
     * @details The empty string is valid. The function walks the text one sequence at a time with
     *          utf8SequenceLength() and stops at the first ill-formed byte.
     * @par Complexity
     *      O(n) in the length n of @p s.
     * @param s Text to validate.
     * @return True if @p s is well-formed UTF-8.
     */
    [[nodiscard]] inline bool isValidUtf8(std::string_view s) noexcept
    {
        for (std::size_t i = 0; i < s.size();) {
            std::size_t const n = utf8SequenceLength(s, i);
            if (n == 0) return false;
            i += n;
        }
        return true;
    }

    /**
     * @brief Return @p value with every ill-formed byte replaced by U+FFFD.
     * @details A repaired string is returned by value. A string that is already valid is returned without a second
     *          copy of its bytes, because the parameter is taken by value and moved out.
     * @par Algorithm
     *      1. Scan forward to the first ill-formed position. If there is none, return @p value unchanged.
     *      2. Copy the valid prefix into a new string and reserve room for the replacements.
     *      3. From the failure point on: if the byte starts no valid sequence, append U+FFFD (EF BF BD) and advance by
     *         one byte; otherwise append the whole valid sequence and advance by its length.
     * @note Replacement is per byte, not per maximal subpart. A truncated three-byte sequence such as E2 82 yields two
     *       U+FFFD characters, one for each byte that cannot start a sequence on its own.
     * @par Complexity
     *      O(n) in the length of @p value; one extra copy of the text is made only when a repair is needed.
     * @param value Text to repair (taken by value: a valid string is returned without copying).
     * @return A well-formed UTF-8 string.
     */
    [[nodiscard]] inline std::string toValidUtf8(std::string value)
    {
        std::size_t i = 0;
        while (i < value.size()) {
            std::size_t const n = utf8SequenceLength(value, i);
            if (n == 0) break;
            i += n;
        }
        if (i == value.size()) return value;

        std::string repaired(value, 0, i);
        repaired.reserve(value.size() + 8);
        while (i < value.size()) {
            std::size_t const n = utf8SequenceLength(value, i);
            if (n == 0) {
                repaired += "\xEF\xBF\xBD";
                ++i;
            } else {
                repaired.append(value, i, n);
                i += n;
            }
        }
        return repaired;
    }

    /**
     * @brief ASCII-only lower-casing of one byte (locale independent, safe on UTF-8 sequences).
     * @details Only the bytes 'A'..'Z' change. Every byte of a multi-byte UTF-8 sequence is at least 0x80, so the
     *          function never alters part of a non-ASCII character.
     * @param c Byte to convert.
     * @return The lower-case ASCII letter, or @p c unchanged.
     */
    [[nodiscard]] constexpr char asciiLower(char c) noexcept
    {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }

    /**
     * @brief Convert a filesystem path to UTF-8 text with generic ('/') separators.
     * @details Uses std::filesystem::path::generic_u8string(), so on Windows backslashes become slashes. On POSIX the
     *          path bytes are returned as they are, without validation. Use toValidUtf8() on the result when the
     *          name may contain arbitrary bytes.
     * @warning On POSIX a file name that is not well-formed UTF-8 is returned unchanged, so the result may be
     *          ill-formed. Call toValidUtf8() if the text is sent to JSON or another UTF-8 consumer.
     * @param path Path to convert.
     * @return The UTF-8 text.
     * @see pathFromUtf8()
     */
    [[nodiscard]] inline std::string pathToUtf8(std::filesystem::path const& path)
    {
        auto const encoded = path.generic_u8string();
        return std::string(reinterpret_cast<char const*>(encoded.data()), encoded.size());
    }

    /**
     * @brief Interpret @p value as UTF-8 and build a path from it on every supported platform.
     * @details The bytes are copied into a std::u8string first, so the result does not depend on the platform's
     *          native narrow encoding. On POSIX the path keeps the same bytes. On Windows the UTF-8 is converted to
     *          UTF-16 by the standard library.
     * @param value UTF-8 text. Ill-formed input is not rejected; it produces a path with the same invalid bytes on POSIX.
     * @return The path.
     * @see pathToUtf8()
     */
    [[nodiscard]] inline std::filesystem::path pathFromUtf8(std::string_view value)
    {
        std::u8string encoded;
        encoded.reserve(value.size());
        for (unsigned char const byte : value) encoded.push_back(static_cast<char8_t>(byte));
        return std::filesystem::path(encoded);
    }
} // namespace TK4CPP::Utility
