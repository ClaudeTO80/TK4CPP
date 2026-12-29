/**
 * @file Codec.cpp
 * @brief Implementation of the private escape and unescape helpers of TK4CPP::PropertiesFile.
 */
#include "Codec.h"

#include <cstdint>
#include <optional>
#include <utility>

namespace TK4CPP::PropertiesFile::detail {

namespace {

constexpr char kHexDigits[] = "0123456789ABCDEF";

/// Whitespace that separates a key from its value and that may follow the separator (Java's set).
bool isBlank(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\f';
}

/// Append `\u00XX` for a control character below 0x20.
void appendControlEscape(std::string& out, char c) {
    const auto u = static_cast<unsigned char>(c);
    out += "\\u00";
    out += kHexDigits[u >> 4];
    out += kHexDigits[u & 0x0F];
}

/// True for 0-9, a-f and A-F.
bool isHexDigit(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/// Numeric value of a hex digit; the caller has checked isHexDigit().
std::uint32_t hexValue(char c) noexcept {
    if (c >= '0' && c <= '9') return static_cast<std::uint32_t>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<std::uint32_t>(c - 'a' + 10);
    return static_cast<std::uint32_t>(c - 'A' + 10);
}

/// Read exactly four hex digits at @p pos, or return std::nullopt.
std::optional<std::uint32_t> readHex4(std::string_view s, std::size_t pos) noexcept {
    if (pos + 4 > s.size())
        return std::nullopt;
    std::uint32_t v = 0;
    for (std::size_t k = 0; k < 4; ++k) {
        const char c = s[pos + k];
        if (!isHexDigit(c))
            return std::nullopt;
        v = (v << 4) | hexValue(c);
    }
    return v;
}

/// Append the UTF-8 encoding of a code point up to U+10FFFF.
void appendUtf8(std::string& out, std::uint32_t cp) {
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

} // namespace

std::string escapeKey(std::string_view key) {
    std::string out;
    out.reserve(key.size());
    for (std::size_t i = 0; i < key.size(); ++i) {
        const char c = key[i];
        switch (c) {
            case '\\': out += "\\\\"; break;
            case ' ':  out += "\\ ";  break;
            case '=':  out += "\\=";  break;
            case ':':  out += "\\:";  break;
            case '#':
            case '!':
                if (i == 0)
                    out += '\\';
                out += c;
                break;
            case '\t': out += "\\t"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\f': out += "\\f"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20)
                    appendControlEscape(out, c);
                else
                    out += c;
                break;
        }
    }
    return out;
}

std::string escapeValue(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    bool leading = true;
    for (const char c : value) {
        if (leading && c == ' ') {
            out += "\\ ";
            continue;
        }
        leading = false;
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\t': out += "\\t";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\f': out += "\\f";  break;
            default:
                if (static_cast<unsigned char>(c) < 0x20)
                    appendControlEscape(out, c);
                else
                    out += c;
                break;
        }
    }
    return out;
}

std::expected<std::string, std::string> unescape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c != '\\') {
            out += c;
            continue;
        }
        if (i + 1 >= text.size())
            return std::unexpected(std::string("dangling backslash at the end of the line"));

        const char e = text[++i];
        switch (e) {
            case 't': out += '\t'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                const std::optional<std::uint32_t> unit = readHex4(text, i + 1);
                if (!unit)
                    return std::unexpected(std::string("malformed \\u escape: four hex digits expected"));
                i += 4; // i now points at the last hex digit.

                std::uint32_t cp = *unit;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    // A high surrogate must be followed by \uDC00-\uDFFF.
                    std::optional<std::uint32_t> low;
                    if (i + 2 < text.size() && text[i + 1] == '\\' && text[i + 2] == 'u')
                        low = readHex4(text, i + 3);
                    if (!low || *low < 0xDC00 || *low > 0xDFFF)
                        return std::unexpected(std::string("unpaired high surrogate in \\u escape"));
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (*low - 0xDC00);
                    i += 6; // Skip "\uXXXX" of the low surrogate.
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return std::unexpected(std::string("unpaired low surrogate in \\u escape"));
                }
                appendUtf8(out, cp);
                break;
            }
            default:
                // Covers \\, \:, \=, \ , \#, \! and any other escaped character.
                out += e;
                break;
        }
    }
    return out;
}

std::expected<void, std::string>
splitLogicalLine(std::string_view line, std::string& key, std::string& value) {
    const std::size_t n = line.size();
    std::size_t i = 0;

    while (i < n && isBlank(line[i]))
        ++i;

    // Key: up to the first unescaped separator or whitespace. An escape always consumes the next character.
    const std::size_t keyBegin = i;
    while (i < n) {
        const char c = line[i];
        if (c == '\\') {
            i += (i + 1 < n) ? 2 : 1;
            continue;
        }
        if (c == '=' || c == ':' || isBlank(c))
            break;
        ++i;
    }
    const std::string_view rawKey = line.substr(keyBegin, i - keyBegin);

    // Separator: optional whitespace, at most one '=' or ':', optional whitespace.
    while (i < n && isBlank(line[i]))
        ++i;
    if (i < n && (line[i] == '=' || line[i] == ':'))
        ++i;
    while (i < n && isBlank(line[i]))
        ++i;
    const std::string_view rawValue = line.substr(i);

    auto decodedKey = unescape(rawKey);
    if (!decodedKey)
        return std::unexpected(decodedKey.error());
    if (decodedKey->empty())
        return std::unexpected(std::string("empty key"));

    auto decodedValue = unescape(rawValue);
    if (!decodedValue)
        return std::unexpected(decodedValue.error());

    key   = std::move(*decodedKey);
    value = std::move(*decodedValue);
    return {};
}

} // namespace TK4CPP::PropertiesFile::detail
