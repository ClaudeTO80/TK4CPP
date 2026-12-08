/**
 * @file Table.h
 * @brief In-memory table of CSV records with optional header, parsing and writing.
 *
 * A Table holds every field as a UTF-8 `std::string`; conversion to numbers or other types is
 * left to the caller. Parsing is done by rapidcsv. Writing is done by the module and follows RFC 4180:
 * a field is quoted when it contains the separator, a quote, a line break, or leading or trailing
 * spaces, and quotes inside quoted fields are doubled.
 *
 * Behaviour shared by all operations:
 * - A UTF-8 byte order mark at the start of the input is removed. Input with a UTF-16 byte order
 *   mark is decoded to UTF-8 by rapidcsv.
 * - Empty lines are skipped; they do not become records.
 * - A carriage return outside quotes must be followed by a line feed; otherwise parsing fails with
 *   ParseError. Carriage returns inside quoted fields are kept.
 * - Lines end with LF when writing. Quoted fields may contain line breaks.
 * - Rows may have different numbers of cells. Nothing is padded.
 * - A table is never grown implicitly: setCell() and cell() fail outside the existing cells.
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/CSV/Error.h"
#include "TK4CPP/CSV/Export.h"

namespace TK4CPP::CSV {

/**
 * @brief Options that control how text is parsed into a Table and how it is written back.
 */
struct TK4CPP_CSV_EXPORT ParseOptions {
    /**
     * @brief Field separator character. Default: `,`.
     * @details Must not be a double quote, a line feed or a carriage return.
     */
    char separator = ',';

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
};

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
     * @param text The complete input, UTF-8 encoded.
     * @param options Separator, header and trimming options.
     * @return The parsed Table, or ParseError when the backend fails.
     * @note An unterminated quoted field is a ParseError. Other malformed quoting is read as far as possible.
     */
    static Result<Table> parse(std::string_view text, ParseOptions options = {});

    /**
     * @brief Reads and parses a CSV file.
     * @param path The file to read.
     * @param options Separator, header and trimming options.
     * @return The parsed Table, or IoError if the file cannot be read, or ParseError.
     */
    static Result<Table> load(const std::filesystem::path& path, ParseOptions options = {});

    /**
     * @brief Serializes the table to CSV text.
     * @return The UTF-8 text, with the header first when hasHeader() is true and the header is not empty.
     *         Returns WriteError if the backend fails.
     */
    Result<std::string> toString() const;

    /**
     * @brief Writes the table to a file, replacing its contents.
     * @param path The file to write.
     * @return Success, or IoError if the file cannot be written.
     */
    Result<void> save(const std::filesystem::path& path) const;

    /**
     * @brief Returns the options this table was parsed with.
     * @return The options; a default-constructed table returns the default options.
     */
    const ParseOptions& options() const noexcept;

    /**
     * @brief Tells whether column names can be used.
     * @return The hasHeader option of this table.
     */
    bool hasHeader() const noexcept;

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
     * @brief Returns all cells of one data row.
     * @param row Zero-based data row index.
     * @return The cells, or RowOutOfRange.
     */
    Result<std::vector<std::string>> row(std::size_t row) const;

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
     * @brief Removes one data row.
     * @param row Zero-based data row index.
     * @return Success, or RowOutOfRange.
     */
    Result<void> removeRow(std::size_t row);

private:
    /**
     * @brief Looks up a column index by its header name.
     * @param name The column name.
     * @return The column index, or NoHeader or ColumnNotFound.
     */
    Result<std::size_t> columnIndex(std::string_view name) const;

    ParseOptions options_{};              ///< Options used to parse or create the table.
    std::vector<std::string> header_;     ///< Header names; empty when there is no header.
    std::vector<std::vector<std::string>> rows_; ///< Data rows, in file order.
};

} // namespace TK4CPP::CSV
