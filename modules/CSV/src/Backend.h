/**
 * @file Backend.h
 * @brief Private interface between TK4CPP::CSV::Table and the parser/writer backend.
 * @details One implementation is compiled into the module (`backend/RapidCsvBackend.cpp`). Parsing uses
 *          rapidcsv; writing uses the module's own RFC 4180 writer. The interface works on plain records
 *          (rows of cells) and knows nothing about the meaning of the first record. This header is not installed.
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/CSV/Error.h"
#include "TK4CPP/CSV/Table.h"

namespace TK4CPP::CSV::detail {

/**
 * @brief A sequence of records, each a sequence of cells, in file order.
 */
using Records = std::vector<std::vector<std::string>>;

/**
 * @brief Parses UTF-8 CSV text into records.
 * @param text The complete UTF-8 input.
 * @param separator The field separator.
 * @param trimSpaces Whether to trim spaces around unquoted fields.
 * @return The records (the header, if any, is the first one), or ParseError. A carriage return outside
 *         quotes that is not followed by a line feed is a ParseError, unless the input is UTF-16.
 */
Result<Records> backendParse(std::string_view text, char separator, bool trimSpaces);

/**
 * @brief Serializes a header and records as UTF-8 CSV text.
 * @param header The header record, or nullptr when no header is written.
 * @param rows The data rows, in order. They are read in place and not copied.
 * @param separator The field separator.
 * @param lineEnding The terminator written after each record. Line breaks inside quoted fields are always LF.
 * @return The UTF-8 text, or WriteError.
 */
Result<std::string> backendWrite(const std::vector<std::string>* header,
                                 const std::vector<std::vector<std::string>>& rows,
                                 char separator,
                                 LineEnding lineEnding);

} // namespace TK4CPP::CSV::detail
