/**
 * @file Backend.h
 * @brief Private interface between TK4CPP::CSV::Table and the parser/writer backend.
 * @details Exactly one backend implementation is compiled into the module
 *          (`backend/RapidCsvBackend.cpp`). It works on plain records (rows of cells) and knows
 *          nothing about headers. This header is not installed.
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/CSV/Error.h"

namespace TK4CPP::CSV::detail {

/**
 * @brief A sequence of records, each a sequence of cells, in file order.
 */
using Records = std::vector<std::vector<std::string>>;

/**
 * @brief Parses CSV text into records.
 * @param text The complete UTF-8 input.
 * @param separator The field separator.
 * @param trimSpaces Whether to trim spaces around unquoted fields.
 * @return The records (the header, if any, is the first one), or ParseError.
 */
Result<Records> backendParse(std::string_view text, char separator, bool trimSpaces);

/**
 * @brief Serializes records as CSV text.
 * @param records The records to write, in order.
 * @param separator The field separator.
 * @return The UTF-8 text with LF line endings, or WriteError.
 */
Result<std::string> backendWrite(const Records& records, char separator);

} // namespace TK4CPP::CSV::detail
