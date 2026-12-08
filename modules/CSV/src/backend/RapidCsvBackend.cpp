/**
 * @file RapidCsvBackend.cpp
 * @brief rapidcsv implementation of the TK4CPP::CSV backend.
 * @details rapidcsv is used with no labels, so every line is a data record and the header is handled
 *          by Table. Its exceptions are caught here and turned into Error values; none escapes.
 */
#include "../Backend.h"

#include <exception>
#include <sstream>
#include <string>
#include <string_view>

#include "rapidcsv.h"

namespace TK4CPP::CSV::detail {

namespace {

/**
 * @brief Separator settings shared by reading and writing.
 * @param separator The field separator.
 * @param trimSpaces Whether to trim unquoted fields; ignored when writing.
 * @return The rapidcsv separator parameters.
 * @details Quoted line breaks are enabled so that fields can span lines, and automatic quoting is
 *          enabled so that writing quotes fields that need it. Line endings are LF on every platform.
 */
rapidcsv::SeparatorParams separatorParams(char separator, bool trimSpaces) {
    return rapidcsv::SeparatorParams(separator, trimSpaces, /*pHasCR=*/false,
                                     /*pQuotedLinebreaks=*/true, /*pAutoQuote=*/true);
}

} // namespace

Result<Records> backendParse(std::string_view text, char separator, bool trimSpaces) {
    try {
        const std::string buffer(text);
        std::istringstream in(buffer);
        rapidcsv::Document doc(in,
                               rapidcsv::LabelParams(/*pColumnNameIdx=*/-1, /*pRowNameIdx=*/-1),
                               separatorParams(separator, trimSpaces),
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

Result<std::string> backendWrite(const Records& records, char separator) {
    try {
        rapidcsv::Document doc(std::string(),
                               rapidcsv::LabelParams(-1, -1),
                               separatorParams(separator, /*trimSpaces=*/false));
        for (const auto& record : records) {
            doc.InsertRow(doc.GetRowCount(), record);
        }
        std::ostringstream out;
        doc.Save(out);
        return out.str();
    } catch (const std::exception& e) {
        return std::unexpected(Error{ErrorCode::WriteError, e.what()});
    }
}

} // namespace TK4CPP::CSV::detail
