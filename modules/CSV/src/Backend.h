/**
 * @file Backend.h
 * @brief Private interface between TK4CPP::CSV::Table and the reader and writer components.
 * @details Reading has two implementations that must agree on every input:
 *          - the default quote character (`"`) is parsed by rapidcsv, after a separate pass has checked the
 *            carriage returns; rapidcsv needs a seekable stream, which is read twice (check, then parse);
 *          - any other quote character is parsed by the module's own reader, which follows rapidcsv's rules
 *            and reads the stream once.
 *          Writing is always done by the module. The interface works on plain records and knows nothing about
 *          the meaning of the first record. This header is not installed.
 */
#pragma once

#include <istream>
#include <string>
#include <vector>

#include "TK4CPP/CSV/Error.h"
#include "TK4CPP/CSV/Table.h"

namespace TK4CPP::CSV::detail {

/**
 * @brief A sequence of records, each a sequence of cells, in file order.
 */
using Records = std::vector<std::vector<std::string>>;

/**
 * @brief Settings for reading one input.
 */
struct ReadSettings {
    char separator = ',';   ///< Field separator, already validated.
    char quote = '"';       ///< Quote character, already validated.
    bool trimSpaces = false; ///< Whether to trim spaces around unquoted fields.
};

/**
 * @brief Reads UTF-8 CSV records from a stream.
 * @param in The input. Must be seekable when `settings.quote` is `"`; it is read twice in that case.
 * @param settings Separator, quote and trimming.
 * @return The records (the header, if any, is the first one), or ParseError. A carriage return outside
 *         quotes that is not followed by a line feed is a ParseError, unless the input starts with a
 *         UTF-16 byte order mark (only with the default quote, where rapidcsv decodes it).
 */
Result<Records> readRecords(std::istream& in, const ReadSettings& settings);

/**
 * @brief Reads UTF-8 CSV records with a quote character other than `"`, reading the stream once.
 * @param in The input; it is read sequentially and does not need to be seekable.
 * @param settings Separator, quote and trimming. The quote must not be `"`.
 * @return The records, or ParseError. Rules are those of readRecords(): the same quoted-state machine
 *         (detail::QuoteState), the same field unquoting, and the same carriage-return check.
 */
Result<Records> readWithCustomQuote(std::istream& in, const ReadSettings& settings);

/**
 * @brief Settings for writing one output.
 */
struct WriteSettings {
    char separator = ',';                    ///< Field separator, already validated.
    char quote = '"';                        ///< Quote character, already validated.
    LineEnding lineEnding = LineEnding::Lf;  ///< Terminator written after each record.
};

/**
 * @brief Serializes a header and records as UTF-8 CSV text.
 * @param header The header record, or nullptr when no header is written.
 * @param rows The data rows, in order. They are read in place and not copied.
 * @param settings Separator, quote and line ending.
 * @return The UTF-8 text, or WriteError.
 */
Result<std::string> writeRecords(const std::vector<std::string>* header,
                                 const std::vector<std::vector<std::string>>& rows,
                                 const WriteSettings& settings);

} // namespace TK4CPP::CSV::detail
