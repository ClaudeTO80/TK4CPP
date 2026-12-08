/**
 * @file QuoteState.h
 * @brief Quoting state machine shared by the CSV reader components, mirroring rapidcsv exactly.
 * @details The rule for where a quoted field starts and ends is subtle: a quote toggles the quoted state
 *          only when it opens a cell (or, with trimming, follows leading spaces), so a quote in the middle of
 *          an unquoted cell is ordinary text. The carriage-return check and the custom-quote parser must agree
 *          with the rapidcsv parser on this rule, otherwise a line break could be accepted in one path and
 *          rejected in the other. This header is private and is not installed.
 */
#pragma once

#include <cctype>

namespace TK4CPP::CSV::detail {

/**
 * @brief Tells whether a character is whitespace in the C locale, as rapidcsv tests it.
 * @param c The character.
 * @return True for space, tab, line feed, vertical tab, form feed and carriage return.
 */
inline bool isSpaceChar(char c) noexcept {
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

/**
 * @brief Tracks the quoted state of the cell being read, one character at a time.
 * @details Feed every character of the input in order. The cell text itself is kept by the caller; this
 *          class only records what the quoting rules need: whether the cell is empty, its first character,
 *          whether it contains only whitespace, and whether it contains a quote before any non-space text.
 */
class QuoteState {
public:
    /**
     * @brief Creates a state for one quote character.
     * @param quote The quote character.
     * @param trim Whether leading spaces are allowed before an opening quote (rapidcsv's trimSpaces).
     */
    QuoteState(char quote, bool trim) noexcept : quote_(quote), trim_(trim) {}

    /**
     * @brief Tells whether the input is currently inside a quoted field.
     * @return True inside quotes.
     */
    bool quoted() const noexcept { return quoted_; }

    /**
     * @brief Handles a quote character: toggles the quoted state when the quote opens a cell, and keeps it in the cell.
     */
    void onQuote() noexcept {
        if (empty_ || first_ == quote_) {
            quoted_ = !quoted_;
        } else if (trim_ && leadingSpacesBeforeQuote()) {
            quoted_ = !quoted_;
        }
        append(quote_);
    }

    /**
     * @brief Handles a separator: ends the cell outside quotes, and is kept inside quotes.
     * @param separator The separator character.
     * @return True when the cell ended and the caller must start a new one.
     */
    bool onSeparator(char separator) noexcept {
        if (!quoted_) {
            endCell();
            return true;
        }
        append(separator);
        return false;
    }

    /**
     * @brief Handles a line feed. Inside quotes it is kept; outside quotes it ends the record.
     * @return True when the line feed ends the record (outside quotes).
     */
    bool onLineFeed() noexcept {
        if (quoted_) {
            append('\n');
            return false;
        }
        reset();
        return true;
    }

    /**
     * @brief Handles any other character.
     * @param c The character.
     */
    void onOther(char c) noexcept { append(c); }

    /**
     * @brief Marks the end of the current cell; the quoted state is kept, as in rapidcsv.
     */
    void endCell() noexcept {
        empty_ = true;
        first_ = 0;
        allSpace_ = true;
        quoteSeen_ = false;
        spacesBeforeQuote_ = false;
    }

    /**
     * @brief Clears everything, at the end of a record.
     */
    void reset() noexcept {
        endCell();
        quoted_ = false;
    }

private:
    /**
     * @brief Tells whether everything before the first quote in the cell is whitespace (or the cell is blank).
     * @return The trimming condition used by rapidcsv to accept a quote after leading spaces.
     */
    bool leadingSpacesBeforeQuote() const noexcept {
        return quoteSeen_ ? spacesBeforeQuote_ : allSpace_;
    }

    /**
     * @brief Records one character as part of the cell.
     * @param c The character.
     */
    void append(char c) noexcept {
        if (empty_) {
            first_ = c;
            empty_ = false;
        }
        if (c == quote_ && !quoteSeen_) {
            quoteSeen_ = true;
            spacesBeforeQuote_ = allSpace_;
        }
        if (!isSpaceChar(c)) {
            allSpace_ = false;
        }
    }

    char quote_;
    bool trim_;
    bool quoted_ = false;
    bool empty_ = true;
    char first_ = 0;
    bool allSpace_ = true;
    bool quoteSeen_ = false;
    bool spacesBeforeQuote_ = false;
};

} // namespace TK4CPP::CSV::detail
