/**
 * @file Encoding.h
 * @brief Private conversion between Windows-1252 and UTF-8 used by TK4CPP::CSV::Table.
 * @details This header is not installed. Windows-1252 is converted to UTF-8 before the text reaches the
 *          parser, and UTF-8 is converted back after the writer has run, so the backend only sees UTF-8.
 */
#pragma once

#include <string>
#include <string_view>

#include "TK4CPP/CSV/Error.h"

namespace TK4CPP::CSV::detail {

/**
 * @brief Converts Windows-1252 bytes to UTF-8.
 * @param bytes The Windows-1252 input.
 * @return The UTF-8 text. Conversion never fails: every byte has a character.
 * @details Bytes 0x80-0x9F use the Windows-1252 table; 0x81, 0x8D, 0x8F, 0x90 and 0x9D are mapped to the
 *          C1 control characters U+0081, U+008D, U+008F, U+0090 and U+009D, as in the WHATWG encoding standard.
 */
std::string decodeWindows1252(std::string_view bytes);

/**
 * @brief Converts UTF-8 text to Windows-1252 bytes.
 * @param utf8 The UTF-8 input.
 * @return The Windows-1252 bytes, or WriteError when the input is not valid UTF-8 or contains a
 *         character with no Windows-1252 code (for example a CJK ideograph or the euro sign in a
 *         code page that lacks it; the euro sign is representable).
 * @note The decoder rejects overlong sequences and UTF-16 surrogates; it does not check the Unicode
 *       non-characters, which then simply have no Windows-1252 code.
 */
Result<std::string> encodeWindows1252(std::string_view utf8);

} // namespace TK4CPP::CSV::detail
