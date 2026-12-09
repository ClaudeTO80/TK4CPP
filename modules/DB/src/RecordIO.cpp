/**
 * @file RecordIO.cpp
 * @brief Implementation of the XML conversions and of the database helpers in RecordIO.h.
 */
#include "TK4CPP/DB/RecordIO.h"

#include <string>
#include <utility>

#include "Convert.h"
#include "FileIO.h"
#include "TK4CPP/DB/Transaction.h"
#include "TK4CPP/XML/XmlLibxml2.h"

namespace TK4CPP::DB {

using detail::alignValues;
using detail::cellToValue;
using detail::checkHints;
using detail::completeWithNulls;
using detail::isNull;
using detail::unionColumns;
using detail::valueToText;
using detail::withContext;

namespace {

/** @brief Builds a FormatError for an XML problem; the message says what is wrong. */
Error fromXmlProblem(const std::string& message) {
    return Error{ErrorCode::FormatError, message};
}

} // namespace

// ---------------------------------------------------------------- XML

Result<std::vector<Record>> recordsFromXml(const XML::IXmlDocument& document, const ImportOptions& options) {
    const auto root = document.root();
    if (!root) {
        return std::unexpected(fromXmlProblem("the XML document has no root element"));
    }
    std::vector<Record> records;
    std::size_t index = 0;
    for (const auto& row : root->children()) {
        const std::string where = "record " + std::to_string(index + 1);
        Record record;
        for (const auto& cell : row->children()) {
            const std::string name = cell->name();
            if (!cell->children().empty()) {
                return std::unexpected(Error{ErrorCode::FormatError,
                                             where + ": column '" + name + "' contains nested elements"});
            }
            if (record.has(name)) {
                return std::unexpected(Error{ErrorCode::FormatError,
                                             where + ": column '" + name + "' occurs twice"});
            }
            auto value = cellToValue(cell->value(), options, name);
            if (!value) {
                return std::unexpected(withContext(value.error(), where));
            }
            record.set(name, std::move(*value));
        }
        records.push_back(std::move(record));
        ++index;
    }
    completeWithNulls(records);
    if (auto hints = checkHints(options, unionColumns(records)); !hints) {
        return std::unexpected(hints.error());
    }
    return records;
}

Result<std::shared_ptr<XML::IXmlDocument>> recordsToXml(const std::vector<Record>& records,
                                                        const std::string& rootName, const std::string& rowName) {
    auto document = XML::LibXml2Document::create(rootName);
    if (!document || !document->root()) {
        return std::unexpected(fromXmlProblem("'" + rootName + "' is not a valid XML element name"));
    }
    const auto root = document->root();
    const std::vector<std::string> names = unionColumns(records);
    for (std::size_t index = 0; index < records.size(); ++index) {
        const std::string where = "record " + std::to_string(index + 1);
        const auto row = root->appendChild(rowName);
        if (!row) {
            return std::unexpected(fromXmlProblem("'" + rowName + "' is not a valid XML element name"));
        }
        const std::vector<const Value*> aligned = alignValues(records[index], names);
        for (std::size_t column = 0; column < names.size(); ++column) {
            if (isNull(aligned[column])) {
                continue;  // NULL is an omitted element
            }
            auto text = valueToText(*aligned[column], names[column]);
            if (!text) {
                return std::unexpected(withContext(text.error(), where));
            }
            const auto cell = row->appendChild(names[column]);
            if (!cell) {
                return std::unexpected(fromXmlProblem("column '" + names[column] +
                                                      "' is not a valid XML element name"));
            }
            cell->setValue(*text);
        }
    }
    return document;
}

Result<std::vector<Record>> loadXmlFile(const std::filesystem::path& path, const ImportOptions& options) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return std::unexpected(Error{ErrorCode::IoError, "not a readable file: " + path.string()});
    }
    auto document = XML::LibXml2Document::create();
    if (!document->loadFromFile(path) || !document->root()) {
        return std::unexpected(fromXmlProblem(path.string() + " is not a well-formed XML document"));
    }
    return recordsFromXml(*document, options);
}

Result<void> saveXmlFile(const std::vector<Record>& records, const std::filesystem::path& path,
                         const std::string& rootName, const std::string& rowName) {
    auto document = recordsToXml(records, rootName, rowName);
    if (!document) {
        return std::unexpected(document.error());
    }
    return detail::writeFileAtomic(path, (*document)->saveToString());
}

// ---------------------------------------------------------------- database

Result<std::size_t> insertRecords(IConnection& conn, const Table& table, const std::vector<Record>& records) {
    if (records.empty()) {
        return std::size_t{0};
    }
    auto result = transaction(conn, [&]() -> Result<void> {
        for (const Record& record : records) {
            auto inserted = execute(conn, table.insert().values(record));
            if (!inserted) {
                return std::unexpected(inserted.error());
            }
        }
        return {};
    });
    if (!result) {
        return std::unexpected(result.error());
    }
    return records.size();
}

Result<std::vector<Record>> selectRecords(IConnection& conn, const Select& statement) {
    auto result = query(conn, statement);
    if (!result) {
        return std::unexpected(result.error());
    }
    return toRecords(*result);
}

} // namespace TK4CPP::DB
