/**
 * @file CsvDocument.cpp
 * @brief Implementation of CsvDocument: conversion between CSV tables and record lists.
 */
#include "TK4CPP/DB/Formats/CsvDocument.h"

#include <string>
#include <utility>

#include "../Convert.h"

namespace TK4CPP::DB {

namespace {

/** @brief Converts a CSV module error: a file problem stays an IoError, everything else is a FormatError. */
Error fromCsv(const CSV::Error& error) {
    const ErrorCode code = error.code == CSV::ErrorCode::IoError ? ErrorCode::IoError : ErrorCode::FormatError;
    return Error{code, std::string(CSV::toString(error.code)) + ": " + error.message};
}

/**
 * @brief Reads the records of a parsed CSV table; the header defines the columns.
 * @param table The table, parsed with a header.
 * @param options Type hints and the empty-cell rule.
 */
Result<std::vector<Record>> recordsFromTable(const CSV::Table& table, const ImportOptions& options) {
    if (!table.hasHeader()) {
        return std::unexpected(Error{ErrorCode::FormatError, "a CSV document needs a header row to name its columns"});
    }
    if (auto valid = table.validateHeader(); !valid) {
        return std::unexpected(detail::withContext(fromCsv(valid.error()), "header"));
    }
    const std::vector<std::string> names = table.columnNames();
    if (auto hints = detail::checkHints(options, names); !hints) {
        return std::unexpected(hints.error());
    }

    std::vector<Record> records;
    records.reserve(table.rowCount());
    for (std::size_t row = 0; row < table.rowCount(); ++row) {
        const std::string where = "row " + std::to_string(row + 1);
        auto cells = table.rowView(row);
        if (!cells) {
            return std::unexpected(detail::withContext(fromCsv(cells.error()), where));
        }
        if (cells->size() > names.size()) {
            return std::unexpected(Error{ErrorCode::FormatError,
                                         where + ": " + std::to_string(cells->size()) +
                                             " cells for a header of " + std::to_string(names.size())});
        }
        // The header defines the columns: every record has all of them; a cell missing from a short row is NULL.
        Record record;
        for (std::size_t column = 0; column < names.size(); ++column) {
            if (column >= cells->size()) {
                record.set(names[column], Value{});
                continue;
            }
            auto value = detail::cellToValue((*cells)[column], options, names[column]);
            if (!value) {
                return std::unexpected(detail::withContext(value.error(), where));
            }
            record.set(names[column], std::move(*value));
        }
        records.push_back(std::move(record));
    }
    return records;
}

/**
 * @brief Builds a CSV table with a header row from records.
 * @param records The records; their columns are unioned in order of first appearance.
 * @param options The CSV options; hasHeader is forced to true, because the header is always written.
 */
Result<CSV::Table> tableFromRecords(const std::vector<Record>& records, CSV::ParseOptions options) {
    options.hasHeader = true;
    auto made = CSV::Table::parse("", options);
    if (!made) {
        return std::unexpected(fromCsv(made.error()));
    }
    CSV::Table table = std::move(*made);

    const std::vector<std::string> names = detail::unionColumns(records);
    if (names.empty() && !records.empty()) {
        return std::unexpected(Error{ErrorCode::InvalidArgument, "records without columns cannot be written as CSV"});
    }
    if (!names.empty()) {
        if (auto set = table.setColumnNames(names); !set) {
            return std::unexpected(detail::withContext(fromCsv(set.error()), "header"));
        }
    }
    for (std::size_t index = 0; index < records.size(); ++index) {
        const std::vector<const Value*> aligned = detail::alignValues(records[index], names);
        std::vector<std::string> cells;
        cells.reserve(names.size());
        for (std::size_t column = 0; column < names.size(); ++column) {
            if (detail::isNull(aligned[column])) {
                cells.emplace_back();
                continue;
            }
            auto text = detail::valueToText(*aligned[column], names[column]);
            if (!text) {
                return std::unexpected(detail::withContext(text.error(), "record " + std::to_string(index + 1)));
            }
            cells.push_back(std::move(*text));
        }
        table.appendRow(std::move(cells));
    }
    return table;
}

} // namespace

CsvDocument::CsvDocument(ImportOptions importOptions, CSV::ParseOptions parseOptions)
    : importOptions_(std::move(importOptions)), parseOptions_(std::move(parseOptions)) {}

std::string_view CsvDocument::formatName() const noexcept {
    return "csv";
}

const ImportOptions& CsvDocument::importOptions() const noexcept {
    return importOptions_;
}

const CSV::ParseOptions& CsvDocument::parseOptions() const noexcept {
    return parseOptions_;
}

Result<std::vector<Record>> CsvDocument::parse(std::string_view text) const {
    auto table = CSV::Table::parse(text, parseOptions_);
    if (!table) {
        return std::unexpected(fromCsv(table.error()));
    }
    return recordsFromTable(*table, importOptions_);
}

Result<std::string> CsvDocument::serialize(const std::vector<Record>& records) const {
    auto table = tableFromRecords(records, parseOptions_);
    if (!table) {
        return std::unexpected(table.error());
    }
    auto text = table->toString();
    if (!text) {
        return std::unexpected(fromCsv(text.error()));
    }
    return std::move(*text);
}

} // namespace TK4CPP::DB
