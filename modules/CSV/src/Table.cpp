/**
 * @file Table.cpp
 * @brief Implementation of TK4CPP::CSV::Table, of neutralizeFormula and of the error names.
 */
#include "TK4CPP/CSV/Table.h"

#include <cstddef>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <utility>

#include "Backend.h"
#include "Encoding.h"

namespace TK4CPP::CSV {

namespace {

/**
 * @brief Builds the error for a row index that is out of range.
 * @param row The requested index.
 * @param rows The number of data rows.
 * @return A RowOutOfRange error.
 */
Error rowError(std::size_t row, std::size_t rows) {
    return Error{ErrorCode::RowOutOfRange,
                 "row " + std::to_string(row) + " out of range (rows: " + std::to_string(rows) + ")"};
}

/**
 * @brief Checks that a column name can be used in the header.
 * @param name The candidate name.
 * @return Success, or InvalidHeader for an empty name.
 */
Result<void> checkName(std::string_view name) {
    if (name.empty()) {
        return std::unexpected(Error{ErrorCode::InvalidHeader, "column names must not be empty"});
    }
    return {};
}

/**
 * @brief Tells whether a name is already used by a header entry other than the one at `except`.
 * @param header The header names.
 * @param name The candidate name.
 * @param except The index to ignore, or `header.size()` to ignore nothing.
 * @return True when another entry has the same name.
 */
bool nameUsed(const std::vector<std::string>& header, std::string_view name, std::size_t except) {
    for (std::size_t i = 0; i < header.size(); ++i) {
        if (i != except && header[i] == name) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Checks the separator and quote characters.
 * @param options The options to check.
 * @param code The error code to report on failure.
 * @return Success, or an error with the given code.
 */
Result<void> checkDelimiters(const ParseOptions& options, ErrorCode code) {
    for (const char c : {options.separator, options.quote}) {
        if (c == '\n' || c == '\r' || c == '\0') {
            return std::unexpected(Error{code, "separator and quote must not be a line feed, a carriage return or NUL"});
        }
    }
    if (options.separator == options.quote) {
        return std::unexpected(Error{code, "the separator and the quote character must differ"});
    }
    return {};
}

/**
 * @brief Reader settings derived from the table options.
 * @param options The table options.
 * @return The settings for detail::readRecords.
 */
detail::ReadSettings readSettings(const ParseOptions& options) {
    return detail::ReadSettings{options.separator, options.quote, options.trimSpaces};
}

} // namespace

std::string_view toString(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::IoError:            return "IoError";
    case ErrorCode::ParseError:         return "ParseError";
    case ErrorCode::WriteError:         return "WriteError";
    case ErrorCode::RowOutOfRange:      return "RowOutOfRange";
    case ErrorCode::ColumnOutOfRange:   return "ColumnOutOfRange";
    case ErrorCode::NoHeader:           return "NoHeader";
    case ErrorCode::ColumnNotFound:     return "ColumnNotFound";
    case ErrorCode::ConversionError:    return "ConversionError";
    case ErrorCode::DuplicateColumn:    return "DuplicateColumn";
    case ErrorCode::InvalidHeader:      return "InvalidHeader";
    case ErrorCode::ColumnCountMismatch: return "ColumnCountMismatch";
    }
    return "Unknown";
}

std::string neutralizeFormula(std::string_view cell) {
    if (!cell.empty()) {
        const char first = cell.front();
        if (first == '=' || first == '+' || first == '-' || first == '@' || first == '\t' || first == '\r') {
            return "'" + std::string(cell);
        }
    }
    return std::string(cell);
}

/**
 * @brief Fills this table from records read by the backend, applying the header and ragged-row options.
 * @param records All records, the header first when the options say so.
 * @return Success, or ParseError when the Reject policy finds a row of another width.
 */
Result<void> Table::adoptRecords(std::vector<std::vector<std::string>> records) {
    std::size_t first = 0;
    bool haveReference = false;
    std::size_t reference = 0;
    if (options_.hasHeader && !records.empty()) {
        header_ = std::move(records.front());
        first = 1;
        haveReference = true;
        reference = header_.size();
    }
    rows_.assign(std::make_move_iterator(records.begin() + static_cast<std::ptrdiff_t>(first)),
                 std::make_move_iterator(records.end()));

    if (options_.raggedRows == RaggedRows::Pad) {
        std::size_t width = reference;
        if (!haveReference) {
            width = widestRow();
        }
        for (auto& row : rows_) {
            if (row.size() < width) {
                row.resize(width);
            }
        }
    } else if (options_.raggedRows == RaggedRows::Reject) {
        if (!haveReference && !rows_.empty()) {
            reference = rows_.front().size();
        }
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            if (rows_[i].size() != reference) {
                return std::unexpected(Error{ErrorCode::ParseError,
                                             "row " + std::to_string(i) + " has " +
                                                 std::to_string(rows_[i].size()) + " cells, expected " +
                                                 std::to_string(reference)});
            }
        }
    }
    return {};
}

Result<Table> Table::parse(std::string_view text, ParseOptions options) {
    if (auto ok = checkDelimiters(options, ErrorCode::ParseError); !ok) {
        return std::unexpected(ok.error());
    }
    std::string decoded;
    if (options.encoding == TextEncoding::Windows1252) {
        decoded = detail::decodeWindows1252(text);
        text = decoded;
    }
    std::istringstream in{std::string(text)};
    auto records = detail::readRecords(in, readSettings(options));
    if (!records) {
        return std::unexpected(records.error());
    }
    Table table;
    table.options_ = options;
    if (auto ok = table.adoptRecords(std::move(*records)); !ok) {
        return std::unexpected(ok.error());
    }
    return table;
}

Result<Table> Table::load(const std::filesystem::path& path, ParseOptions options) {
    if (auto ok = checkDelimiters(options, ErrorCode::ParseError); !ok) {
        return std::unexpected(ok.error());
    }
    if (options.encoding == TextEncoding::Windows1252) {
        // Windows-1252 is converted to UTF-8 in memory before parsing, so the file is read whole.
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return std::unexpected(Error{ErrorCode::IoError, "cannot open file: " + path.string()});
        }
        const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (file.bad()) {
            return std::unexpected(Error{ErrorCode::IoError, "cannot read file: " + path.string()});
        }
        return parse(content, options);
    }
    // UTF-8: the file stream is handed to the reader directly; no copy of the file is made.
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::unexpected(Error{ErrorCode::IoError, "cannot open file: " + path.string()});
    }
    auto records = detail::readRecords(file, readSettings(options));
    if (file.bad()) {
        return std::unexpected(Error{ErrorCode::IoError, "cannot read file: " + path.string()});
    }
    if (!records) {
        return std::unexpected(records.error());
    }
    Table table;
    table.options_ = options;
    if (auto ok = table.adoptRecords(std::move(*records)); !ok) {
        return std::unexpected(ok.error());
    }
    return table;
}

Result<std::string> Table::toString() const {
    if (auto ok = checkDelimiters(options_, ErrorCode::WriteError); !ok) {
        return std::unexpected(ok.error());
    }
    const std::vector<std::string>* header =
        (options_.hasHeader && !header_.empty()) ? &header_ : nullptr;
    const detail::WriteSettings settings{options_.separator, options_.quote, options_.lineEnding};
    auto text = detail::writeRecords(header, rows_, settings);
    if (!text) {
        return std::unexpected(text.error());
    }
    if (options_.encoding == TextEncoding::Windows1252) {
        return detail::encodeWindows1252(*text);
    }
    if (options_.writeBom) {
        return std::string("\xEF\xBB\xBF") + *text;
    }
    return text;
}

Result<void> Table::save(const std::filesystem::path& path) const {
    auto text = toString();
    if (!text) {
        return std::unexpected(text.error());
    }
    std::filesystem::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file) {
            return std::unexpected(
                Error{ErrorCode::IoError, "cannot open file for writing: " + temporary.string()});
        }
        file << *text;
        file.close();
        if (file.fail()) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            return std::unexpected(Error{ErrorCode::IoError, "cannot write file: " + temporary.string()});
        }
    }
    std::error_code ec;
    std::filesystem::rename(temporary, path, ec);
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return std::unexpected(Error{ErrorCode::IoError,
                                     "cannot replace file: " + path.string() + " (" + ec.message() + ")"});
    }
    return {};
}

const ParseOptions& Table::options() const noexcept {
    return options_;
}

bool Table::hasHeader() const noexcept {
    return options_.hasHeader;
}

Result<void> Table::validateHeader() const {
    if (!options_.hasHeader) {
        return {};
    }
    std::set<std::string_view> seen;
    for (const auto& name : header_) {
        if (name.empty()) {
            return std::unexpected(Error{ErrorCode::InvalidHeader, "the header contains an empty column name"});
        }
        if (!seen.insert(name).second) {
            return std::unexpected(Error{ErrorCode::DuplicateColumn, "the header repeats the column '" + name + "'"});
        }
    }
    return {};
}

std::size_t Table::rowCount() const noexcept {
    return rows_.size();
}

std::size_t Table::columnCount() const noexcept {
    if (options_.hasHeader && !header_.empty()) {
        return header_.size();
    }
    return widestRow();
}

std::vector<std::string> Table::columnNames() const {
    if (!options_.hasHeader) {
        return {};
    }
    return header_;
}

Result<std::string> Table::cell(std::size_t row, std::size_t column) const {
    if (row >= rows_.size()) {
        return std::unexpected(rowError(row, rows_.size()));
    }
    if (column >= rows_[row].size()) {
        return std::unexpected(Error{ErrorCode::ColumnOutOfRange,
                                     "column " + std::to_string(column) + " out of range in row " +
                                         std::to_string(row)});
    }
    return rows_[row][column];
}

Result<std::string> Table::cell(std::size_t row, std::string_view column) const {
    auto index = columnIndex(column);
    if (!index) {
        return std::unexpected(index.error());
    }
    return cell(row, *index);
}

Result<std::vector<std::string>> Table::row(std::size_t row) const {
    if (row >= rows_.size()) {
        return std::unexpected(rowError(row, rows_.size()));
    }
    return rows_[row];
}

Result<std::span<const std::string>> Table::rowView(std::size_t row) const {
    if (row >= rows_.size()) {
        return std::unexpected(rowError(row, rows_.size()));
    }
    return std::span<const std::string>(rows_[row]);
}

Result<std::vector<std::string>> Table::column(std::size_t column) const {
    if (column >= columnCount() && column >= widestRow()) {
        return std::unexpected(Error{ErrorCode::ColumnOutOfRange,
                                     "column " + std::to_string(column) + " out of range"});
    }
    std::vector<std::string> values;
    values.reserve(rows_.size());
    for (const auto& row : rows_) {
        values.push_back(column < row.size() ? row[column] : std::string{});
    }
    return values;
}

Result<std::vector<std::string>> Table::column(std::string_view name) const {
    auto index = columnIndex(name);
    if (!index) {
        return std::unexpected(index.error());
    }
    return column(*index);
}

Result<void> Table::setCell(std::size_t row, std::size_t column, std::string value) {
    if (row >= rows_.size()) {
        return std::unexpected(rowError(row, rows_.size()));
    }
    if (column >= rows_[row].size()) {
        return std::unexpected(Error{ErrorCode::ColumnOutOfRange,
                                     "column " + std::to_string(column) + " out of range in row " +
                                         std::to_string(row)});
    }
    rows_[row][column] = std::move(value);
    return {};
}

Result<void> Table::setCell(std::size_t row, std::string_view column, std::string value) {
    auto index = columnIndex(column);
    if (!index) {
        return std::unexpected(index.error());
    }
    return setCell(row, *index, std::move(value));
}

void Table::appendRow(std::vector<std::string> cells) {
    rows_.push_back(std::move(cells));
}

Result<void> Table::insertRow(std::size_t index, std::vector<std::string> cells) {
    if (index > rows_.size()) {
        return std::unexpected(rowError(index, rows_.size()));
    }
    rows_.insert(rows_.begin() + static_cast<std::ptrdiff_t>(index), std::move(cells));
    return {};
}

Result<void> Table::removeRow(std::size_t row) {
    if (row >= rows_.size()) {
        return std::unexpected(rowError(row, rows_.size()));
    }
    rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(row));
    return {};
}

Result<void> Table::addColumn(std::string name, std::string fill) {
    if (!options_.hasHeader) {
        return std::unexpected(Error{ErrorCode::NoHeader, "addColumn needs a table with a header"});
    }
    if (auto ok = checkName(name); !ok) {
        return ok;
    }
    if (nameUsed(header_, name, header_.size())) {
        return std::unexpected(Error{ErrorCode::DuplicateColumn, "the header already has a column '" + name + "'"});
    }
    const std::size_t width = header_.size();
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].size() > width) {
            return std::unexpected(Error{ErrorCode::ColumnCountMismatch,
                                         "row " + std::to_string(i) + " has more cells than the header"});
        }
    }
    for (auto& row : rows_) {
        row.resize(width);
        row.push_back(fill);
    }
    header_.push_back(std::move(name));
    return {};
}

Result<void> Table::removeColumn(std::size_t column) {
    if (column >= columnCount() && column >= widestRow()) {
        return std::unexpected(Error{ErrorCode::ColumnOutOfRange,
                                     "column " + std::to_string(column) + " out of range"});
    }
    for (auto& row : rows_) {
        if (column < row.size()) {
            row.erase(row.begin() + static_cast<std::ptrdiff_t>(column));
        }
    }
    if (column < header_.size()) {
        header_.erase(header_.begin() + static_cast<std::ptrdiff_t>(column));
    }
    return {};
}

Result<void> Table::removeColumn(std::string_view name) {
    auto index = columnIndex(name);
    if (!index) {
        return std::unexpected(index.error());
    }
    return removeColumn(*index);
}

Result<void> Table::renameColumn(std::size_t column, std::string newName) {
    if (!options_.hasHeader) {
        return std::unexpected(Error{ErrorCode::NoHeader, "renameColumn needs a table with a header"});
    }
    if (column >= header_.size()) {
        return std::unexpected(Error{ErrorCode::ColumnOutOfRange,
                                     "column " + std::to_string(column) + " out of range in the header"});
    }
    if (auto ok = checkName(newName); !ok) {
        return ok;
    }
    if (nameUsed(header_, newName, column)) {
        return std::unexpected(Error{ErrorCode::DuplicateColumn, "the header already has a column '" + newName + "'"});
    }
    header_[column] = std::move(newName);
    return {};
}

Result<void> Table::setColumnNames(std::vector<std::string> names) {
    std::set<std::string_view> seen;
    for (const auto& name : names) {
        if (auto ok = checkName(name); !ok) {
            return ok;
        }
        if (!seen.insert(name).second) {
            return std::unexpected(Error{ErrorCode::DuplicateColumn, "the names repeat the column '" + name + "'"});
        }
    }
    if (names.size() < widestRow()) {
        return std::unexpected(Error{ErrorCode::ColumnCountMismatch,
                                     "got " + std::to_string(names.size()) + " names for rows of " +
                                         std::to_string(widestRow()) + " cells"});
    }
    header_ = std::move(names);
    options_.hasHeader = true;
    return {};
}

Result<std::size_t> Table::columnIndex(std::string_view name) const {
    if (!options_.hasHeader) {
        return std::unexpected(Error{ErrorCode::NoHeader,
                                     "column '" + std::string(name) + "' requested, but the table has no header"});
    }
    for (std::size_t i = 0; i < header_.size(); ++i) {
        if (header_[i] == name) {
            return i;
        }
    }
    return std::unexpected(Error{ErrorCode::ColumnNotFound, "no column named '" + std::string(name) + "'"});
}

std::size_t Table::widestRow() const noexcept {
    std::size_t widest = 0;
    for (const auto& row : rows_) {
        if (row.size() > widest) {
            widest = row.size();
        }
    }
    return widest;
}

} // namespace TK4CPP::CSV
