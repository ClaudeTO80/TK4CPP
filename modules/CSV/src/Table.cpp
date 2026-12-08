/**
 * @file Table.cpp
 * @brief Implementation of TK4CPP::CSV::Table and of the error names.
 */
#include "TK4CPP/CSV/Table.h"

#include <cstddef>
#include <fstream>
#include <iterator>
#include <utility>

#include "Backend.h"

namespace TK4CPP::CSV {

std::string_view toString(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::IoError:          return "IoError";
    case ErrorCode::ParseError:       return "ParseError";
    case ErrorCode::WriteError:       return "WriteError";
    case ErrorCode::RowOutOfRange:    return "RowOutOfRange";
    case ErrorCode::ColumnOutOfRange: return "ColumnOutOfRange";
    case ErrorCode::NoHeader:         return "NoHeader";
    case ErrorCode::ColumnNotFound:   return "ColumnNotFound";
    }
    return "Unknown";
}

Result<Table> Table::parse(std::string_view text, ParseOptions options) {
    auto parsed = detail::backendParse(text, options.separator, options.trimSpaces);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }

    Table table;
    table.options_ = options;
    detail::Records& records = *parsed;
    std::size_t first = 0;
    if (options.hasHeader && !records.empty()) {
        table.header_ = std::move(records.front());
        first = 1;
    }
    table.rows_.assign(std::make_move_iterator(records.begin() + static_cast<std::ptrdiff_t>(first)),
                       std::make_move_iterator(records.end()));
    return table;
}

Result<Table> Table::load(const std::filesystem::path& path, ParseOptions options) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::unexpected(Error{ErrorCode::IoError, "cannot open file: " + path.string()});
    }
    // Read through the iterator, not operator<<: inserting zero characters (an empty file) would set
    // failbit on a stream, which must not be mistaken for a read error.
    const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (file.bad()) {
        return std::unexpected(Error{ErrorCode::IoError, "cannot read file: " + path.string()});
    }
    return parse(content, options);
}

Result<std::string> Table::toString() const {
    detail::Records records;
    records.reserve(rows_.size() + 1);
    if (options_.hasHeader && !header_.empty()) {
        records.push_back(header_);
    }
    records.insert(records.end(), rows_.begin(), rows_.end());
    return detail::backendWrite(records, options_.separator);
}

Result<void> Table::save(const std::filesystem::path& path) const {
    auto text = toString();
    if (!text) {
        return std::unexpected(text.error());
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        return std::unexpected(Error{ErrorCode::IoError, "cannot open file for writing: " + path.string()});
    }
    file << *text;
    file.close();
    if (file.fail()) {
        return std::unexpected(Error{ErrorCode::IoError, "cannot write file: " + path.string()});
    }
    return {};
}

const ParseOptions& Table::options() const noexcept {
    return options_;
}

bool Table::hasHeader() const noexcept {
    return options_.hasHeader;
}

std::size_t Table::rowCount() const noexcept {
    return rows_.size();
}

std::size_t Table::columnCount() const noexcept {
    if (options_.hasHeader && !header_.empty()) {
        return header_.size();
    }
    std::size_t widest = 0;
    for (const auto& row : rows_) {
        if (row.size() > widest) {
            widest = row.size();
        }
    }
    return widest;
}

std::vector<std::string> Table::columnNames() const {
    if (!options_.hasHeader) {
        return {};
    }
    return header_;
}

Result<std::string> Table::cell(std::size_t row, std::size_t column) const {
    if (row >= rows_.size()) {
        return std::unexpected(Error{ErrorCode::RowOutOfRange,
                                     "row " + std::to_string(row) + " out of range (rows: " +
                                         std::to_string(rows_.size()) + ")"});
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
        return std::unexpected(Error{ErrorCode::RowOutOfRange,
                                     "row " + std::to_string(row) + " out of range (rows: " +
                                         std::to_string(rows_.size()) + ")"});
    }
    return rows_[row];
}

Result<void> Table::setCell(std::size_t row, std::size_t column, std::string value) {
    if (row >= rows_.size()) {
        return std::unexpected(Error{ErrorCode::RowOutOfRange,
                                     "row " + std::to_string(row) + " out of range (rows: " +
                                         std::to_string(rows_.size()) + ")"});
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

Result<void> Table::removeRow(std::size_t row) {
    if (row >= rows_.size()) {
        return std::unexpected(Error{ErrorCode::RowOutOfRange,
                                     "row " + std::to_string(row) + " out of range (rows: " +
                                         std::to_string(rows_.size()) + ")"});
    }
    rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(row));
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

} // namespace TK4CPP::CSV
