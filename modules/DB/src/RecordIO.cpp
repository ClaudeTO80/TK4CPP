/**
 * @file RecordIO.cpp
 * @brief Implementation of the JSON and XML conversions and of the database helpers in RecordIO.h.
 */
#include "TK4CPP/DB/RecordIO.h"

#include <cmath>
#include <cstdint>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>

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

/** @brief Converts a JSON module error into a FormatError. */
Error fromJson(const JSON::Error& error, const std::string& where) {
    return withContext(Error{ErrorCode::FormatError, error.message}, where);
}

/** @brief Builds a FormatError for an XML problem; the message says what is wrong. */
Error fromXmlProblem(const std::string& message) {
    return Error{ErrorCode::FormatError, message};
}

/** @brief Converts a JSON member to a value; arrays and objects are not columns. */
Result<Value> jsonToValue(const JSON::Value& json, const std::string& key) {
    const auto fail = [&](const char* what) {
        return std::unexpected(Error{ErrorCode::FormatError, "member '" + key + "': " + what});
    };
    if (json.isNull()) {
        return Value{};
    }
    if (json.isBool()) {
        auto flag = json.asBool();
        if (!flag) {
            return fail("not readable as a boolean");
        }
        return Value{std::int64_t{*flag ? 1 : 0}};
    }
    if (json.isInteger()) {
        auto number = json.asInt64();
        if (!number) {
            return fail("not readable as an integer");
        }
        return Value{*number};
    }
    if (json.isReal()) {
        auto number = json.asDouble();
        if (!number) {
            return fail("not readable as a real");
        }
        return Value{*number};
    }
    if (json.isString()) {
        auto text = json.asString();
        if (!text) {
            return fail("not readable as a string");
        }
        return Value{std::move(*text)};
    }
    return fail("arrays and objects cannot be stored in a column");
}

/** @brief Converts a value to JSON; a BLOB or a non-finite real is an error. */
Result<JSON::Value> valueToJson(const Value* value, const std::string& column) {
    if (isNull(value)) {
        return JSON::Value{};
    }
    if (const auto* integer = std::get_if<std::int64_t>(value)) {
        return JSON::Value{*integer};
    }
    if (const auto* real = std::get_if<double>(value)) {
        if (!std::isfinite(*real)) {
            return std::unexpected(Error{ErrorCode::ConversionError,
                                         "column '" + column + "': a non-finite real has no JSON form"});
        }
        return JSON::Value{*real};
    }
    if (const auto* text = std::get_if<std::string>(value)) {
        return JSON::Value{*text};
    }
    return std::unexpected(Error{ErrorCode::ConversionError,
                                 "column '" + column + "': a BLOB has no JSON form"});
}

} // namespace

// ---------------------------------------------------------------- JSON

Result<std::vector<Record>> recordsFromJson(const JSON::Value& document) {
    auto array = document.asArray();
    if (!array) {
        return std::unexpected(Error{ErrorCode::FormatError, "the JSON document must be an array of objects"});
    }
    std::vector<Record> records;
    records.reserve(array->get().size());
    std::size_t index = 0;
    for (const JSON::Value& item : array->get()) {
        const std::string where = "element " + std::to_string(index + 1);
        auto object = item.asObject();
        if (!object) {
            return std::unexpected(Error{ErrorCode::FormatError, where + ": not an object"});
        }
        Record record;
        for (const auto& [key, member] : object->get()) {
            auto value = jsonToValue(member, key);
            if (!value) {
                return std::unexpected(withContext(value.error(), where));
            }
            record.set(key, std::move(*value));
        }
        records.push_back(std::move(record));
        ++index;
    }
    completeWithNulls(records);
    return records;
}

Result<JSON::Value> recordsToJson(const std::vector<Record>& records) {
    const std::vector<std::string> names = unionColumns(records);
    JSON::Value::Array rows;
    rows.reserve(records.size());
    for (const Record& record : records) {
        const std::vector<const Value*> aligned = alignValues(record, names);
        JSON::Value::Object object;
        for (std::size_t column = 0; column < names.size(); ++column) {
            auto json = valueToJson(aligned[column], names[column]);
            if (!json) {
                return std::unexpected(json.error());
            }
            object.emplace(names[column], std::move(*json));
        }
        rows.emplace_back(std::move(object));
    }
    return JSON::Value{std::move(rows)};
}

Result<std::vector<Record>> loadJsonFile(const std::filesystem::path& path) {
    auto text = detail::readWholeFile(path);
    if (!text) {
        return std::unexpected(text.error());
    }
    auto document = JSON::parse(*text);
    if (!document) {
        return std::unexpected(fromJson(document.error(), path.string()));
    }
    return recordsFromJson(*document);
}

Result<void> saveJsonFile(const std::vector<Record>& records, const std::filesystem::path& path,
                          JSON::SerializeOptions options) {
    auto document = recordsToJson(records);
    if (!document) {
        return std::unexpected(document.error());
    }
    return detail::writeFileAtomic(path, JSON::serialize(*document, options));
}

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
