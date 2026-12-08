/**
 * @file Encoding.cpp
 * @brief Windows-1252 to UTF-8 and back, for TK4CPP::CSV::Table.
 */
#include "Encoding.h"

#include <array>
#include <cstddef>

namespace TK4CPP::CSV::detail {

namespace {

/// Unicode code points of the Windows-1252 bytes 0x80 to 0x9F (index = byte - 0x80).
constexpr std::array<char32_t, 32> kHighRange = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};

/**
 * @brief Appends one code point to a string as UTF-8.
 * @param out The output string.
 * @param cp A valid Unicode scalar value.
 */
void appendUtf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

/**
 * @brief Decodes the UTF-8 sequence that starts at a given offset.
 * @param text The UTF-8 input.
 * @param pos In: offset of the sequence start. Out: offset after the sequence.
 * @param cp Out: the decoded code point.
 * @return True on success; false for an invalid, overlong, truncated or surrogate sequence.
 */
bool nextCodePoint(std::string_view text, std::size_t& pos, char32_t& cp) {
    const auto lead = static_cast<unsigned char>(text[pos]);
    std::size_t length = 0;
    char32_t value = 0;
    char32_t minimum = 0;
    if (lead < 0x80) {
        pos += 1;
        cp = lead;
        return true;
    } else if ((lead >> 5) == 0x6) {
        length = 2; value = lead & 0x1F; minimum = 0x80;
    } else if ((lead >> 4) == 0xE) {
        length = 3; value = lead & 0x0F; minimum = 0x800;
    } else if ((lead >> 3) == 0x1E) {
        length = 4; value = lead & 0x07; minimum = 0x10000;
    } else {
        return false;
    }
    if (pos + length > text.size()) {
        return false;
    }
    for (std::size_t k = 1; k < length; ++k) {
        const auto cont = static_cast<unsigned char>(text[pos + k]);
        if ((cont & 0xC0) != 0x80) {
            return false;
        }
        value = (value << 6) | (cont & 0x3F);
    }
    if (value < minimum || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        return false;
    }
    pos += length;
    cp = value;
    return true;
}

} // namespace

std::string decodeWindows1252(std::string_view bytes) {
    std::string out;
    out.reserve(bytes.size());
    for (const char byte : bytes) {
        const auto b = static_cast<unsigned char>(byte);
        if (b < 0x80 || b >= 0xA0) {
            appendUtf8(out, static_cast<char32_t>(b));
        } else {
            appendUtf8(out, kHighRange[b - 0x80]);
        }
    }
    return out;
}

Result<std::string> encodeWindows1252(std::string_view utf8) {
    std::string out;
    out.reserve(utf8.size());
    std::size_t pos = 0;
    while (pos < utf8.size()) {
        char32_t cp = 0;
        const std::size_t start = pos;
        if (!nextCodePoint(utf8, pos, cp)) {
            return std::unexpected(Error{ErrorCode::WriteError,
                                         "invalid UTF-8 at byte " + std::to_string(start)});
        }
        if (cp < 0x80 || (cp >= 0xA0 && cp <= 0xFF)) {
            out += static_cast<char>(cp);
            continue;
        }
        bool found = false;
        for (std::size_t i = 0; i < kHighRange.size(); ++i) {
            if (kHighRange[i] == cp) {
                out += static_cast<char>(0x80 + i);
                found = true;
                break;
            }
        }
        if (!found) {
            return std::unexpected(Error{ErrorCode::WriteError,
                                         "character U+" + std::to_string(static_cast<unsigned>(cp)) +
                                             " cannot be written as Windows-1252"});
        }
    }
    return out;
}

} // namespace TK4CPP::CSV::detail
