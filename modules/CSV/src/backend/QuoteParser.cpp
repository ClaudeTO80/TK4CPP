/**
 * @file QuoteParser.cpp
 * @brief Module-owned CSV reader for a quote character other than `"`.
 * @details Implements the same algorithm as rapidcsv (the cell is accumulated raw, quotes are kept in it, and
 *          FinishCell unquotes it), so the two readers give the same records for the same text with their
 *          respective quote characters. The equivalence is checked by a property test in the test suite.
 *          Reads the stream once, character by character, without needing it to be seekable.
 */
#include "../Backend.h"

#include <cstddef>
#include <istream>
#include <streambuf>
#include <string>
#include <utility>
#include <vector>

#include "../QuoteState.h"

namespace TK4CPP::CSV::detail {

namespace {

/**
 * @brief Byte source over a stream buffer that can give back a few bytes it has already read.
 */
class ByteSource {
public:
    explicit ByteSource(std::streambuf* buffer) : buffer_(buffer) {}

    /**
     * @brief Returns the next byte, or -1 at the end of the input.
     * @return The byte as an int in 0..255, or -1.
     */
    int next() {
        if (position_ < pushed_.size()) {
            return static_cast<unsigned char>(pushed_[position_++]);
        }
        return buffer_->sbumpc();
    }

    /**
     * @brief Gives back bytes so that the next calls to next() return them first.
     * @param bytes The bytes, in reading order.
     */
    void pushBack(std::string bytes) {
        pushed_ = std::move(bytes);
        position_ = 0;
    }

private:
    std::streambuf* buffer_;
    std::string pushed_;
    std::size_t position_ = 0;
};

/**
 * @brief Unquotes a finished cell as rapidcsv's FinishCell does.
 * @param text The raw cell text, quotes included.
 * @param settings Quote and trimming.
 * @return The cell value.
 */
std::string finishCell(std::string text, const ReadSettings& settings) {
    if (settings.trimSpaces) {
        std::size_t begin = 0;
        while (begin < text.size() && isSpaceChar(text[begin])) {
            ++begin;
        }
        std::size_t end = text.size();
        while (end > begin && isSpaceChar(text[end - 1])) {
            --end;
        }
        text = text.substr(begin, end - begin);
    }
    if (text.size() >= 2 && text.front() == settings.quote && text.back() == settings.quote) {
        text.pop_back();
        text.erase(text.begin());
        const std::string doubled(2, settings.quote);
        const std::string single(1, settings.quote);
        std::size_t position = 0;
        while ((position = text.find(doubled, position)) != std::string::npos) {
            text.replace(position, doubled.size(), single);
            position += single.size();
        }
    }
    return text;
}

} // namespace

Result<Records> readWithCustomQuote(std::istream& in, const ReadSettings& settings) {
    std::streambuf* buffer = in.rdbuf();
    ByteSource source(buffer);

    // Byte order marks: a UTF-8 mark is skipped as rapidcsv does; UTF-16 is not supported with this reader.
    std::string head;
    for (int i = 0; i < 3; ++i) {
        const int byte = source.next();
        if (byte < 0) {
            break;
        }
        head.push_back(static_cast<char>(byte));
    }
    if (head.size() >= 2 && ((head[0] == '\xFF' && head[1] == '\xFE') || (head[0] == '\xFE' && head[1] == '\xFF'))) {
        return std::unexpected(Error{ErrorCode::ParseError,
                                     "UTF-16 input is supported only with the default quote character"});
    }
    if (head == "\xEF\xBB\xBF") {
        head.clear();
    }
    source.pushBack(head);

    Records records;
    std::vector<std::string> row;
    std::string cell;
    QuoteState state(settings.quote, settings.trimSpaces);
    bool pendingCarriageReturn = false;
    std::size_t offset = 0;
    std::size_t pendingOffset = 0;

    const auto endCell = [&] {
        row.push_back(finishCell(std::move(cell), settings));
        cell.clear();
        state.endCell();
    };
    const auto endRecord = [&] {
        records.push_back(std::move(row));
        row.clear();
    };

    for (int byte = source.next(); byte >= 0; byte = source.next(), ++offset) {
        const char c = static_cast<char>(byte);
        if (pendingCarriageReturn) {
            if (c != '\n') {
                return std::unexpected(Error{ErrorCode::ParseError,
                                             "carriage return at byte " + std::to_string(pendingOffset) +
                                                 " outside a quoted field and not followed by a line feed"});
            }
            pendingCarriageReturn = false;
        }
        if (c == settings.quote) {
            state.onQuote();
            cell.push_back(c);
        } else if (c == settings.separator) {
            if (!state.quoted()) {
                endCell();
            } else {
                cell.push_back(c);
                state.onOther(c);
            }
        } else if (c == '\r') {
            if (state.quoted()) {
                cell.push_back(c);
                state.onOther(c);
            } else {
                pendingCarriageReturn = true;
                pendingOffset = offset;
            }
        } else if (c == '\n') {
            if (state.quoted()) {
                cell.push_back(c);
                state.onOther(c);
            } else {
                if (!(row.empty() && cell.empty())) {
                    endCell();
                    endRecord();
                }
                state.reset();
            }
        } else {
            cell.push_back(c);
            state.onOther(c);
        }
    }

    if (pendingCarriageReturn) {
        return std::unexpected(Error{ErrorCode::ParseError,
                                     "carriage return at byte " + std::to_string(pendingOffset) +
                                         " outside a quoted field and not followed by a line feed"});
    }
    if (state.quoted()) {
        return std::unexpected(Error{ErrorCode::ParseError,
                                     "unterminated quoted field in record " + std::to_string(records.size() + 1)});
    }
    if (!(row.empty() && cell.empty())) {
        endCell();
        endRecord();
    }
    return records;
}

} // namespace TK4CPP::CSV::detail
