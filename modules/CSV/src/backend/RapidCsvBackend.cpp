/**
 * @file RapidCsvBackend.cpp
 * @brief Reader of the TK4CPP::CSV backend for the default quote character, based on rapidcsv.
 * @details rapidcsv drops a carriage return that is outside quotes without reporting it, so before parsing
 *          this file runs a separate pass over the input with the same quoted-state rules (detail::QuoteState)
 *          and rejects every such carriage return that is not part of a CRLF pair. The pass reads the stream
 *          in fixed-size chunks and keeps no copy of it. Exceptions from rapidcsv are caught here and turned
 *          into Error values; none escapes.
 */
#include "../Backend.h"

#include <cstddef>
#include <exception>
#include <string>
#include <vector>

#include "../QuoteState.h"
#include "rapidcsv.h"

namespace TK4CPP::CSV::detail {

namespace {

/**
 * @brief Checks that no carriage return outside quotes is left unpaired with a line feed.
 * @param in The input; it is read from its current position to the end.
 * @param settings Separator, quote and trimming, which decide where quoted fields are.
 * @return Success, or ParseError naming the byte offset of the first offending carriage return.
 * @details An input that starts with a UTF-16 byte order mark is not checked: rapidcsv decodes that
 *          encoding itself and this pass would read it as garbage.
 */
Result<void> checkCarriageReturns(std::istream& in, const ReadSettings& settings) {
    constexpr std::streamsize kChunk = 64 * 1024;
    std::vector<char> buffer(static_cast<std::size_t>(kChunk));
    QuoteState state(settings.quote, settings.trimSpaces);
    bool pendingCarriageReturn = false;
    std::size_t pendingOffset = 0;
    std::size_t offset = 0;
    bool firstChunk = true;

    const auto bareError = [](std::size_t at) {
        return std::unexpected(Error{ErrorCode::ParseError,
                                     "carriage return at byte " + std::to_string(at) +
                                         " outside a quoted field and not followed by a line feed"});
    };

    while (in) {
        in.read(buffer.data(), kChunk);
        const std::streamsize got = in.gcount();
        if (got <= 0) {
            break;
        }
        if (firstChunk) {
            firstChunk = false;
            if (got >= 2 && ((buffer[0] == '\xFF' && buffer[1] == '\xFE') || (buffer[0] == '\xFE' && buffer[1] == '\xFF'))) {
                return {};
            }
        }
        for (std::streamsize i = 0; i < got; ++i, ++offset) {
            const char c = buffer[static_cast<std::size_t>(i)];
            if (pendingCarriageReturn) {
                if (c != '\n') {
                    return bareError(pendingOffset);
                }
                pendingCarriageReturn = false;
            }
            if (c == settings.quote) {
                state.onQuote();
            } else if (c == settings.separator) {
                state.onSeparator(c);
            } else if (c == '\r') {
                if (state.quoted()) {
                    state.onOther(c);
                } else {
                    pendingCarriageReturn = true;
                    pendingOffset = offset;
                }
            } else if (c == '\n') {
                state.onLineFeed();
            } else {
                state.onOther(c);
            }
        }
    }
    if (pendingCarriageReturn) {
        return bareError(pendingOffset);
    }
    return {};
}

} // namespace

Result<Records> readRecords(std::istream& in, const ReadSettings& settings) {
    if (settings.quote != '"') {
        return readWithCustomQuote(in, settings);
    }

    in.clear();
    in.seekg(0, std::ios::beg);
    if (auto checked = checkCarriageReturns(in, settings); !checked) {
        return std::unexpected(checked.error());
    }

    in.clear();
    in.seekg(0, std::ios::beg);
    try {
        rapidcsv::Document doc(in,
                               rapidcsv::LabelParams(/*pColumnNameIdx=*/-1, /*pRowNameIdx=*/-1),
                               rapidcsv::SeparatorParams(settings.separator, settings.trimSpaces, /*pHasCR=*/false,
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

} // namespace TK4CPP::CSV::detail
