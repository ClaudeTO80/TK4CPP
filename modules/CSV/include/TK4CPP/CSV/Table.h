/**
 * @file Table.h
 * @brief In-memory table of CSV records with optional header, parsing, writing and column operations.
 *
 * A Table holds every field as a UTF-8 `std::string`. Conversion to other types is available through
 * as<T>(), which accepts arithmetic types and is strict about the text it accepts. Parsing is done by
 * rapidcsv. Writing is done by the module and follows RFC 4180: a field is quoted when it contains the
 * separator, a quote, a line break, or leading or trailing spaces, and quotes inside quoted fields are
 * doubled.
 *
 * Behaviour shared by all operations:
 * - A UTF-8 byte order mark at the start of the input is removed. With the default quote, input with
 *   a UTF-16 byte order mark is decoded to UTF-8 by rapidcsv; with any other quote it is a ParseError.
 * - Empty lines are skipped; they do not become records.
 * - A carriage return outside quotes is accepted only as part of a CRLF pair; otherwise parsing fails
 *   with ParseError. Carriage returns inside quoted fields are kept. The quoting state follows the
 *   rules of rapidcsv exactly: a quote in the middle of an unquoted cell does not open a quoted field.
 * - Rows may have different numbers of cells. The RaggedRows policy decides what parsing does with them.
 * - A table is never grown implicitly: setCell() and cell() fail outside the existing cells. Only the
 *   explicit operations (appendRow, insertRow, addColumn, setColumnNames) change the shape of a table.
 */
#pragma once

#include <charconv>
#include <concepts>
#include <cstddef>
#include <filesystem>
#include <locale>
#include <sstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include "TK4CPP/CSV/Error.h"
#include "TK4CPP/CSV/Export.h"

namespace TK4CPP::CSV {

/**
 * @brief Line terminator used for records when writing.
 * @details Line breaks inside quoted fields are always written as LF, whatever this value is.
 */
enum class LineEnding {
    Lf,   ///< Records end with a line feed. Default.
    CrLf  ///< Records end with a carriage return followed by a line feed, for Windows spreadsheet tools.
};

/**
 * @brief What parsing does with rows whose cell count differs from the header (or from the first row).
 */
enum class RaggedRows {
    Keep,   ///< Keep each row as it is. Default.
    Pad,    ///< Append empty cells so that every row has as many cells as the header (or the widest row).
    Reject  ///< Fail with ParseError on the first row whose width differs from the reference width.
};

/**
 * @brief Character encoding of the text read by parse() and load(), and written by toString() and save().
 */
enum class TextEncoding {
    Utf8,       ///< UTF-8, the internal representation. Default.
    Windows1252 ///< Windows-1252 (the "ANSI" code page of Western Windows tools). Converted to and from UTF-8.
};

/**
 * @brief Options that control how text is parsed into a Table and how it is written back.
 */
struct TK4CPP_CSV_EXPORT ParseOptions {
    /**
     * @brief Field separator character. Default: `,`.
     * @details Must not be a line feed, a carriage return or a NUL byte, and must differ from the quote.
     */
    char separator = ',';

    /**
     * @brief Quote character. Default: `"`.
     * @details Must differ from the separator and must not be a line feed, a carriage return or a NUL byte.
     *          With any quote other than `"`, parsing and writing use the module's own reader, which follows
     *          the same rules as the default one and reads the input in a single pass.
     */
    char quote = '"';

    /**
     * @brief Whether the first record is a header with column names.
     * @details When true, the first record is kept apart from the data rows and column names
     *          can be used to address cells. When false, every record is a data row.
     */
    bool hasHeader = true;

    /**
     * @brief Whether to remove leading and trailing spaces from unquoted fields while parsing.
     * @details Spaces inside quoted fields are never removed.
     */
    bool trimSpaces = false;

    /**
     * @brief How rows with a different cell count are handled while parsing. Default: Keep.
     */
    RaggedRows raggedRows = RaggedRows::Keep;

    /**
     * @brief Encoding of the input text and of the output text. Default: UTF-8.
     * @details With Windows1252, every byte is mapped to one character; the five bytes that Windows-1252
     *          leaves undefined (0x81, 0x8D, 0x8F, 0x90, 0x9D) map to the C1 control characters.
     *          Writing fails with WriteError when a character has no Windows-1252 code.
     */
    TextEncoding encoding = TextEncoding::Utf8;

    /**
     * @brief Line terminator used when writing. Default: LF.
     */
    LineEnding lineEnding = LineEnding::Lf;

    /**
     * @brief Whether to write a UTF-8 byte order mark at the start of the output. Default: false.
     * @details Ignored when encoding is Windows1252, because a byte order mark is not defined for it.
     */
    bool writeBom = false;
};

/**
 * @brief Returns a copy of a cell that spreadsheet programs will not read as a formula.
 * @param cell The cell text.
 * @return The text, prefixed with an apostrophe when it starts with `=`, `+`, `-`, `@`, a tab or a
 *         carriage return; otherwise the text unchanged.
 * @note This is a policy, not a default: it changes values that are legitimate numbers, such as
 *       `-5`, and the apostrophe stays in the cell after a round trip. Apply it only to data that
 *       comes from untrusted users and will be opened in a spreadsheet program.
 */
TK4CPP_CSV_EXPORT std::string neutralizeFormula(std::string_view cell);

namespace detail {

/**
 * @brief Converts a whole text to an arithmetic value.
 * @tparam T The target type.
 * @param text The cell text; must be exactly one number.
 * @return The value, or ConversionError when the text is empty, is not a number, has leading spaces or
 *         a leading `+`, has trailing characters, or is out of range.
 * @details Integral types use std::from_chars. Floating-point types use an istream with the classic
 *          locale, because libc++ 18 does not provide floating-point from_chars. Both paths accept only
 *          plain decimal notation, so the result does not depend on the compiler: `inf` and `nan` are
 *          rejected everywhere.
 */
template <class T>
Result<T> convertNumber(std::string_view text) {
    const auto invalid = [&] {
        return std::unexpected(Error{ErrorCode::ConversionError,
                                     "'" + std::string(text) + "' is not a valid number"});
    };
    if (text.empty() || text.front() == '+' || text.front() == ' ' || text.front() == '\t' ||
        text.front() == '\n' || text.front() == '\r') {
        return invalid();
    }
    if constexpr (std::is_floating_point_v<T>) {
        std::istringstream in{std::string(text)};
        in.imbue(std::locale::classic());
        T value{};
        in >> value;
        if (in.fail() || !in.eof()) {
            return invalid();
        }
        return value;
    } else {
        T value{};
        const char* first = text.data();
        const char* last = first + text.size();
        const auto [ptr, ec] = std::from_chars(first, last, value);
        if (ec != std::errc{} || ptr != last) {
            return invalid();
        }
        return value;
    }
}

} // namespace detail

/**
 * @brief A table of CSV records, with an optional header row.
 * @details Row and column indices are zero-based and refer to data rows; the header is not a row.
 */
class TK4CPP_CSV_EXPORT Table {
public:
    /**
     * @brief Creates an empty table with default options.
     */
    Table() = default;

    /**
     * @brief Parses CSV text.
     * @param text The complete input, encoded as options.encoding says.
     * @param options Separator, header, trimming, ragged-row and encoding options.
     * @return The parsed Table, or ParseError when the backend fails or the Reject policy finds a row of the wrong width.
     * @note An unterminated quoted field is a ParseError. Other malformed quoting is read as far as possible.
     */
    static Result<Table> parse(std::string_view text, ParseOptions options = {});

    /**
     * @brief Reads and parses a CSV file.
     * @param path The file to read.
     * @param options Separator, header, trimming, ragged-row and encoding options.
     * @return The parsed Table, or IoError if the file cannot be read, or ParseError.
     * @note The whole file is read into memory before parsing; a streaming reader is not implemented.
     */
    static Result<Table> load(const std::filesystem::path& path, ParseOptions options = {});

    /**
     * @brief Serializes the table to CSV text.
     * @return The text, with the header first when hasHeader() is true and the header is not empty.
     *         Returns WriteError if the backend fails or a character cannot be encoded.
     */
    Result<std::string> toString() const;

    /**
     * @brief Writes the table to a file, replacing its contents.
     * @param path The file to write.
     * @return Success, or IoError if the file cannot be written.
     * @details The text is first written to `<path>.tmp` in the same directory and then renamed over
     *          `path`, so a failure before the rename leaves the previous file intact. The temporary
     *          name is fixed: two saves to the same path at the same time are not coordinated.
     */
    Result<void> save(const std::filesystem::path& path) const;

    /**
     * @brief Returns the options this table was parsed or created with.
     * @return The options; a default-constructed table returns the default options.
     */
    const ParseOptions& options() const noexcept;

    /**
     * @brief Tells whether column names can be used.
     * @return The hasHeader option of this table.
     */
    bool hasHeader() const noexcept;

    /**
     * @brief Checks that the header names are usable for name lookups.
     * @return Success when there is no header or every name is non-empty and unique. Otherwise
     *         InvalidHeader (an empty name) or DuplicateColumn (a repeated name). Parsing accepts such
     *         headers, so the check is separate and optional.
     */
    Result<void> validateHeader() const;

    /**
     * @brief Number of data rows, not counting the header.
     * @return The row count.
     */
    std::size_t rowCount() const noexcept;

    /**
     * @brief Number of columns.
     * @details With a header this is the number of header names. Without one it is the width of the
     *          widest data row. Rows with more cells than the header keep those cells reachable by index.
     * @return The column count.
     */
    std::size_t columnCount() const noexcept;

    /**
     * @brief Column names of the header.
     * @return The names in column order; empty when the table has no header.
     */
    std::vector<std::string> columnNames() const;

    /**
     * @brief Reads one cell by column index.
     * @param row Zero-based data row index.
     * @param column Zero-based column index.
     * @return The cell text, or RowOutOfRange or ColumnOutOfRange.
     */
    Result<std::string> cell(std::size_t row, std::size_t column) const;

    /**
     * @brief Reads one cell by column name.
     * @param row Zero-based data row index.
     * @param column Column name as it appears in the header; the first match is used if the name repeats.
     * @return The cell text, or NoHeader, ColumnNotFound, RowOutOfRange or ColumnOutOfRange.
     */
    Result<std::string> cell(std::size_t row, std::string_view column) const;

    /**
     * @brief Reads one cell and converts it to an arithmetic type.
     * @tparam T An integral or floating-point type (not bool).
     * @param row Zero-based data row index.
     * @param column Zero-based column index.
     * @return The converted value, or ConversionError, RowOutOfRange or ColumnOutOfRange.
     * @details The whole cell text must be a number in the form accepted by std::from_chars: no leading
     *          spaces, no leading `+`, and no trailing characters.
     */
    template <class T>
        requires(std::is_arithmetic_v<T> && !std::same_as<T, bool>)
    Result<T> as(std::size_t row, std::size_t column) const {
        auto text = cell(row, column);
        if (!text) {
            return std::unexpected(text.error());
        }
        return detail::convertNumber<T>(*text);
    }

    /**
     * @brief Reads one cell by column name and converts it to an arithmetic type.
     * @tparam T An integral or floating-point type (not bool).
     * @param row Zero-based data row index.
     * @param column Column name as it appears in the header.
     * @return The converted value, or ConversionError, NoHeader, ColumnNotFound, RowOutOfRange or ColumnOutOfRange.
     */
    template <class T>
        requires(std::is_arithmetic_v<T> && !std::same_as<T, bool>)
    Result<T> as(std::size_t row, std::string_view column) const {
        auto text = cell(row, column);
        if (!text) {
            return std::unexpected(text.error());
        }
        return detail::convertNumber<T>(*text);
    }

    /**
     * @brief Returns all cells of one data row.
     * @param row Zero-based data row index.
     * @return The cells, or RowOutOfRange.
     * @note This copies the row. Use rowView() to avoid the copy.
     */
    Result<std::vector<std::string>> row(std::size_t row) const;

    /**
     * @brief Returns a read-only view of one data row, without copying it.
     * @param row Zero-based data row index.
     * @return A span over the cells, or RowOutOfRange. The span is valid until the table is modified.
     */
    Result<std::span<const std::string>> rowView(std::size_t row) const;

    /**
     * @brief Returns all cells of one column.
     * @param column Zero-based column index.
     * @return One entry per data row. A row shorter than the column contributes an empty string.
     *         ColumnOutOfRange when the column is beyond the widest row and beyond the header.
     */
    Result<std::vector<std::string>> column(std::size_t column) const;

    /**
     * @brief Returns all cells of one column, addressed by name.
     * @param name Column name as it appears in the header.
     * @return One entry per data row, as in column(std::size_t). NoHeader or ColumnNotFound on failure.
     */
    Result<std::vector<std::string>> column(std::string_view name) const;

    /**
     * @brief Calls a function for every data row, in order, without copying the rows.
     * @tparam F A callable taking `(std::size_t rowIndex, std::span<const std::string> cells)`.
     * @param callback The function to call.
     */
    template <class F>
    void forEachRow(F&& callback) const {
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            std::forward<F>(callback)(i, std::span<const std::string>(rows_[i]));
        }
    }

    /**
     * @brief Replaces one cell by column index.
     * @param row Zero-based data row index.
     * @param column Zero-based column index; must be smaller than the cell count of that row.
     * @param value The new cell text.
     * @return Success, or RowOutOfRange or ColumnOutOfRange.
     */
    Result<void> setCell(std::size_t row, std::size_t column, std::string value);

    /**
     * @brief Replaces one cell by column name.
     * @param row Zero-based data row index.
     * @param column Column name as it appears in the header.
     * @param value The new cell text.
     * @return Success, or NoHeader, ColumnNotFound, RowOutOfRange or ColumnOutOfRange.
     */
    Result<void> setCell(std::size_t row, std::string_view column, std::string value);

    /**
     * @brief Appends a data row after the last one.
     * @param cells The cells of the new row; may have any width.
     * @note A row with a single empty cell is written as `""` and reads back the same way. A row with
     *       no cells is written as an empty line, which parse() skips, so it does not survive a round trip.
     */
    void appendRow(std::vector<std::string> cells);

    /**
     * @brief Inserts a data row before the given position.
     * @param index Zero-based position; equal to rowCount() appends the row.
     * @param cells The cells of the new row; may have any width.
     * @return Success, or RowOutOfRange when index is greater than rowCount().
     */
    Result<void> insertRow(std::size_t index, std::vector<std::string> cells);

    /**
     * @brief Removes one data row.
     * @param row Zero-based data row index.
     * @return Success, or RowOutOfRange.
     */
    Result<void> removeRow(std::size_t row);

    /**
     * @brief Appends a column after the last one, filled with the same value in every row.
     * @param name The new column name; must be non-empty and not used by the header.
     * @param fill The cell text written into every existing row.
     * @return Success, or NoHeader, InvalidHeader, DuplicateColumn, or ColumnCountMismatch when a row
     *         has more cells than the header.
     * @details Rows shorter than the header are padded with empty cells before the new cell is appended,
     *          so that the new cell lands in the new column.
     */
    Result<void> addColumn(std::string name, std::string fill = {});

    /**
     * @brief Removes one column by index, from the header and from every row.
     * @param column Zero-based column index.
     * @return Success, or ColumnOutOfRange.
     * @details Works on tables without a header too.
     */
    Result<void> removeColumn(std::size_t column);

    /**
     * @brief Removes one column by name.
     * @param name Column name as it appears in the header.
     * @return Success, or NoHeader or ColumnNotFound.
     */
    Result<void> removeColumn(std::string_view name);

    /**
     * @brief Renames one header column.
     * @param column Zero-based column index.
     * @param newName The new name; must be non-empty and not used by another column.
     * @return Success, or NoHeader, ColumnOutOfRange, InvalidHeader or DuplicateColumn.
     */
    Result<void> renameColumn(std::size_t column, std::string newName);

    /**
     * @brief Sets the column names. Turns on the header when the table had none.
     * @param names The names in column order.
     * @return Success, or InvalidHeader (an empty or repeated name), or ColumnCountMismatch when
     *         names has fewer entries than the widest row.
     * @details The data rows are not changed: a table without a header keeps all its records as rows.
     */
    Result<void> setColumnNames(std::vector<std::string> names);

private:
    /**
     * @brief Looks up a column index by its header name.
     * @param name The column name.
     * @return The column index, or NoHeader or ColumnNotFound.
     */
    Result<std::size_t> columnIndex(std::string_view name) const;

    /**
     * @brief Fills this table from records read by the backend, applying the header and ragged-row options.
     * @param records All records, the header first when the options say so.
     * @return Success, or ParseError when the Reject policy finds a row of another width.
     */
    Result<void> adoptRecords(std::vector<std::vector<std::string>> records);

    /**
     * @brief Width of the widest data row.
     * @return The largest cell count among the data rows, or 0 when there are no rows.
     */
    std::size_t widestRow() const noexcept;

    ParseOptions options_{};              ///< Options used to parse or create the table.
    std::vector<std::string> header_;     ///< Header names; empty when there is no header.
    std::vector<std::vector<std::string>> rows_; ///< Data rows, in file order.
};

} // namespace TK4CPP::CSV
