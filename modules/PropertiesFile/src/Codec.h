/**
 * @file Codec.h
 * @brief Private escape and unescape helpers of the TK4CPP::PropertiesFile module.
 * @details Not part of the public interface. Works on the escaped text of one logical line; continuation
 *          lines must already be joined by the caller.
 */
#pragma once

#include <expected>
#include <string>
#include <string_view>

namespace TK4CPP::PropertiesFile::detail {

/**
 * @brief Escape a key so that it reads back as the same key.
 * @details Escapes backslash, space, `=`, `:`, tab, line feed, carriage return and form feed. A `#` or `!`
 *          at the start is escaped so the line is not read as a comment. Other control characters become `\uXXXX`.
 * @param key Key text; must not be empty.
 * @return The escaped key.
 */
[[nodiscard]] std::string escapeKey(std::string_view key);

/**
 * @brief Escape a value so that it reads back as the same value.
 * @details Escapes backslash, tab, line feed, carriage return and form feed. Leading spaces are escaped, because
 *          whitespace after the separator is not part of the value. Other control characters become `\uXXXX`.
 * @param value Value text.
 * @return The escaped value.
 */
[[nodiscard]] std::string escapeValue(std::string_view value);

/**
 * @brief Decode the escape sequences of a key or value.
 * @param text Escaped text.
 * @return The decoded text, or a message describing the first malformed escape.
 */
[[nodiscard]] std::expected<std::string, std::string> unescape(std::string_view text);

/**
 * @brief Split one logical line into its key and value, decoding both.
 * @param line  Logical line with continuations already joined. Escapes are still present.
 * @param key   Receives the decoded key.
 * @param value Receives the decoded value.
 * @return Success, or a message describing the problem (empty key or malformed escape).
 */
[[nodiscard]] std::expected<void, std::string>
splitLogicalLine(std::string_view line, std::string& key, std::string& value);

} // namespace TK4CPP::PropertiesFile::detail
