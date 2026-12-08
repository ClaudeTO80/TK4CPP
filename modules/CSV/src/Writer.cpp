/**
 * @file Writer.cpp
 * @brief RFC 4180 writer of TK4CPP::CSV, independent of the reader backend.
 * @details A cell is quoted when it contains the separator, the quote character, a line feed or a carriage
 *          return, or when it has leading or trailing spaces. The quote character inside a quoted cell is
 *          doubled. The reader unquotes exactly this form, so a written table reads back unchanged.
 */
#include "Backend.h"

#include <cstddef>
#include <exception>
#include <string>
#include <string_view>

namespace TK4CPP::CSV::detail {

namespace {

/**
 * @brief Appends one cell to the output, quoting it when the rules require it.
 * @param out The output text being built.
 * @param cell The cell content.
 * @param settings Separator and quote character.
 */
void appendCell(std::string& out, std::string_view cell, const WriteSettings& settings) {
    bool needsQuotes = false;
    if (!cell.empty() && (cell.front() == ' ' || cell.back() == ' ')) {
        needsQuotes = true;
    }
    for (const char c : cell) {
        if (c == settings.separator || c == settings.quote || c == '\n' || c == '\r') {
            needsQuotes = true;
            break;
        }
    }
    if (!needsQuotes) {
        out += cell;
        return;
    }
    out += settings.quote;
    for (const char c : cell) {
        if (c == settings.quote) {
            out += settings.quote;
        }
        out += c;
    }
    out += settings.quote;
}

} // namespace

Result<std::string> writeRecords(const std::vector<std::string>* header,
                                 const std::vector<std::vector<std::string>>& rows,
                                 const WriteSettings& settings) {
    try {
        const std::string_view terminator = settings.lineEnding == LineEnding::CrLf ? "\r\n" : "\n";
        std::string out;
        const auto writeRecord = [&](const std::vector<std::string>& record) {
            if (record.size() == 1 && record.front().empty()) {
                // A bare empty line would be skipped on read; a pair of quotes reads back as one empty cell.
                out += settings.quote;
                out += settings.quote;
                out += terminator;
                return;
            }
            for (std::size_t i = 0; i < record.size(); ++i) {
                if (i != 0) {
                    out += settings.separator;
                }
                appendCell(out, record[i], settings);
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
