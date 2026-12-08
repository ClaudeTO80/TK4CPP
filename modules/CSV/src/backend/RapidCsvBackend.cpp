/**
 * @file RapidCsvBackend.cpp
 * @brief Parser and writer of the TK4CPP::CSV backend.
 * @details Parsing is done by rapidcsv, used with no labels so that every line is a data record and
 *          the header is handled by Table. Writing is done here, following RFC 4180, because rapidcsv
 *          cannot write a record with a single empty cell in a form that survives a round trip.
 *          Exceptions from rapidcsv are caught here and turned into Error values; none escapes.
 */
#include "../Backend.h"

#include <exception>
#include <sstream>
#include <string>
#include <string_view>

#include "rapidcsv.h"

#include "TK4CPP/CSV/Table.h"

namespace TK4CPP::CSV::detail {

namespace {

/**
 * @brief Tells whether a text starts with a UTF-16 byte order mark.
 * @param text The input text.
 * @return True for a little-endian (FF FE) or big-endian (FE FF) mark.
 */
bool startsWithUtf16Bom(std::string_view text) {
    return text.size() >= 2 &&
           ((text[0] == '\xFF' && text[1] == '\xFE') || (text[0] == '\xFE' && text[1] == '\xFF'));
}

/**
 * @brief Finds a carriage return that is neither inside quotes nor part of a CRLF pair.
 * @param text The input text, UTF-8 or ASCII compatible.
 * @return The byte offset of the first such carriage return, or `std::string_view::npos`.
 * @details Quotes are tracked by parity: a doubled quote inside a quoted field toggles the state twice.
 *          rapidcsv drops a bare carriage return silently, so the check has to run before parsing.
 */
std::size_t findBareCarriageReturn(std::string_view text) {
    bool inQuotes = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"') {
            inQuotes = !inQuotes;
        } else if (c == '\r' && !inQuotes && (i + 1 >= text.size() || text[i + 1] != '\n')) {
            return i;
        }
    }
    return std::string_view::npos;
}

/**
 * @brief Appends one cell to the output, quoting it when RFC 4180 or the module policy requires it.
 * @param out The output text being built.
 * @param cell The cell content.
 * @param separator The field separator.
 * @details A cell is quoted when it contains the separator, a quote, a line break, or leading or
 *          trailing spaces. The last rule keeps the cell intact when it is read back with trimSpaces.
 */
void appendCell(std::string& out, std::string_view cell, char separator) {
    bool needsQuotes = false;
    if (!cell.empty() && (cell.front() == ' ' || cell.back() == ' ')) {
        needsQuotes = true;
    }
    for (const char c : cell) {
        if (c == separator || c == '"' || c == '\n' || c == '\r') {
            needsQuotes = true;
            break;
        }
    }
    if (!needsQuotes) {
        out += cell;
        return;
    }
    out += '"';
    for (const char c : cell) {
        if (c == '"') {
            out += '"';
        }
        out += c;
    }
    out += '"';
}

} // namespace

Result<Records> backendParse(std::string_view text, char separator, bool trimSpaces) {
    if (!startsWithUtf16Bom(text)) {
        const std::size_t bare = findBareCarriageReturn(text);
        if (bare != std::string_view::npos) {
            return std::unexpected(Error{ErrorCode::ParseError,
                                         "carriage return at byte " + std::to_string(bare) +
                                             " outside a quoted field and not followed by a line feed"});
        }
    }
    try {
        const std::string buffer(text);
        std::istringstream in(buffer);
        rapidcsv::Document doc(in,
                               rapidcsv::LabelParams(/*pColumnNameIdx=*/-1, /*pRowNameIdx=*/-1),
                               rapidcsv::SeparatorParams(separator, trimSpaces, /*pHasCR=*/false,
                                                         /*pQuotedLinebreaks=*/true, /*pAutoQuote=*/true),
                               rapidcsv::ConverterParams(),
                               rapidcsv::LineReaderParams(/*pSkipCommentLines=*/false,
                                                          /*pCommentPrefix=*/'#',
                                                          /*pSkipEmptyLines=*/true));
        Records records;
        records.reserve(doc.GetRowCount());
        for (std::size_t r = 0; r < doc.GetRowCount(); ++r) {
            records.push_back(doc.GetRow<std::string>(r));
        }
        return records;
    } catch (const std::exception& e) {
        return std::unexpected(Error{ErrorCode::ParseError, e.what()});
    }
}

Result<std::string> backendWrite(const std::vector<std::string>* header,
                                 const std::vector<std::vector<std::string>>& rows,
                                 char separator,
                                 LineEnding lineEnding) {
    try {
        const std::string_view terminator = lineEnding == LineEnding::CrLf ? "\r\n" : "\n";
        std::string out;
        const auto writeRecord = [&](const std::vector<std::string>& record) {
            if (record.size() == 1 && record.front().empty()) {
                // A bare empty line would be skipped on parse; `""` reads back as one empty cell.
                out += "\"\"";
                out += terminator;
                return;
            }
            for (std::size_t i = 0; i < record.size(); ++i) {
                if (i != 0) {
                    out += separator;
                }
                appendCell(out, record[i], separator);
            }
            out += terminator;
        };
        if (header != nullptr) {
            writeRecord(*header);
        }
        for (const auto& row : rows) {
            writeRecord(row);
        }
        return out;
    } catch (const std::exception& e) {
        return std::unexpected(Error{ErrorCode::WriteError, e.what()});
    }
}

} // namespace TK4CPP::CSV::detail
