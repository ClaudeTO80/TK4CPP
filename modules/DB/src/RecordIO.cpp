/**
 * @file RecordIO.cpp
 * @brief Implementation of the CSV, JSON and XML conversions and of the database helpers in RecordIO.h.
 */
#include "TK4CPP/DB/RecordIO.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <locale>
#include <sstream>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

#include "TK4CPP/DB/Transaction.h"
#include "TK4CPP/XML/XmlLibxml2.h"

namespace TK4CPP::DB {

namespace {

/** @brief Adds the position of a problem to the message of an error. */
Error withContext(Error error, const std::string& where) {
    error.message = where + ": " + error.message;
    return error;
}

/** @brief Converts a CSV module error; a file problem stays an IoError, everything else is a FormatError. */
Error fromCsv(const CSV::Error& error, const std::string& where) {
    const ErrorCode code = error.code == CSV::ErrorCode::IoError ? ErrorCode::IoError : ErrorCode::FormatError;
    return withContext(Error{code, std::string(CSV::toString(error.code)) + ": " + error.message}, where);
}

/** @brief Converts a JSON module error into a FormatError. */
Error fromJson(const JSON::Error& error, const std::string& where) {
    return withContext(Error{ErrorCode::FormatError, error.message}, where);
}

/** @brief Builds a FormatError for an XML problem; the message says what is wrong. */
Error fromXmlProblem(const std::string& message) {
    return Error{ErrorCode::FormatError, message};
}

/** @brief Reads a whole file as bytes. */
Result<std::string> readFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return std::unexpected(Error{ErrorCode::IoError, "not a readable file: " + path.string()});
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::unexpected(Error{ErrorCode::IoError, "cannot open " + path.string()});
    }
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/**
 * @brief Writes text to `<path>.tmp` and renames it over `path`, so a failure keeps the previous file.
 */
Result<void> writeAtomic(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::path temp = path;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return std::unexpected(Error{ErrorCode::IoError, "cannot open " + temp.string()});
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            std::error_code ignored;
            std::filesystem::remove(temp, ignored);
            return std::unexpected(Error{ErrorCode::IoError, "cannot write " + temp.string()});
        }
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(temp, ignored);
        return std::unexpected(Error{ErrorCode::IoError, "cannot replace " + path.string() + ": " + ec.message()});
    }
    return {};
}

/** @brief Column names of all records, in order of first appearance. */
std::vector<std::string> unionColumns(const std::vector<Record>& records) {
    std::vector<std::string> names;
    std::unordered_set<std::string> seen;
    for (const Record& record : records) {
        for (const std::string& name : record.columns()) {
            if (seen.insert(name).second) {
                names.push_back(name);
            }
        }
    }
    return names;
}

/**
 * @brief Gives every record every column of the union, filling the missing ones with NULL.
 * @details Keeps the order each record already has and appends the missing columns after it.
 */
void completeWithNulls(std::vector<Record>& records) {
    const std::vector<std::string> names = unionColumns(records);
    for (Record& record : records) {
        for (const std::string& name : names) {
            if (!record.has(name)) {
                record.set(name, Value{});
            }
        }
    }
}

/**
 * @brief The value of each union column in one record; nullptr for a column the record does not have.
 */
std::vector<const Value*> alignValues(const Record& record, const std::vector<std::string>& names) {
    std::unordered_map<std::string_view, const Value*> index;
    const std::vector<std::string>& columns = record.columns();
    for (std::size_t i = 0; i < columns.size(); ++i) {
        index.emplace(columns[i], &record.value(i));
    }
    std::vector<const Value*> aligned;
    aligned.reserve(names.size());
    for (const std::string& name : names) {
        const auto it = index.find(name);
        aligned.push_back(it == index.end() ? nullptr : it->second);
    }
    return aligned;
}

/** @brief Tells whether a value is NULL (absent or std::monostate). */
bool isNull(const Value* value) {
    return value == nullptr || std::holds_alternative<std::monostate>(*value);
}

/**
 * @brief Text form of a non-NULL value, as written to CSV and XML.
 * @param value The value; must not be NULL.
 * @param column The column name, for the error message.
 */
Result<std::string> valueToText(const Value& value, const std::string& column) {
    if (const auto* integer = std::get_if<std::int64_t>(&value)) {
        return std::to_string(*integer);
    }
    if (const auto* real = std::get_if<double>(&value)) {
        if (!std::isfinite(*real)) {
            return std::unexpected(Error{ErrorCode::ConversionError,
                                         "column '" + column + "': a non-finite real has no text form"});
        }
        char buffer[64];
        const auto [end, ec] = std::to_chars(buffer, buffer + sizeof buffer, *real);
        if (ec != std::errc{}) {
            return std::unexpected(Error{ErrorCode::ConversionError,
                                         "column '" + column + "': the real does not fit the buffer"});
        }
        return std::string(buffer, end);
    }
    if (const auto* text = std::get_if<std::string>(&value)) {
        return *text;
    }
    return std::unexpected(Error{ErrorCode::ConversionError,
                                 "column '" + column + "': a BLOB has no text form"});
}

/** @brief Type hint of a column; Text when the column has none. */
ColumnType hintFor(const ImportOptions& options, const std::string& column) {
    const auto it = options.types.find(column);
    return it == options.types.end() ? ColumnType::Text : it->second;
}

/** @brief Checks that every hint names a column that the input has. */
Result<void> checkHints(const ImportOptions& options, const std::vector<std::string>& columns) {
    for (const auto& [name, type] : options.types) {
        (void)type;
        bool found = false;
        for (const std::string& column : columns) {
            if (column == name) {
                found = true;
                break;
            }
        }
        if (!found) {
            return std::unexpected(Error{ErrorCode::InvalidArgument,
                                         "type hint for '" + name + "': no such column in the input"});
        }
    }
    return {};
}

/**
 * @brief Converts the text of a cell to a value of the hinted type.
 * @param text The cell text.
 * @param type The type hint.
 * @param column The column name, for the error message.
 * @return The value, or ConversionError.
 */
Result<Value> textToValue(std::string_view text, ColumnType type, const std::string& column) {
    const auto fail = [&](const char* what) {
        return std::unexpected(Error{ErrorCode::ConversionError,
                                     "column '" + column + "': '" + std::string(text) + "' is not " + what});
    };
    switch (type) {
        case ColumnType::Text:
            return Value{std::string(text)};
        case ColumnType::Integer: {
            std::int64_t number = 0;
            const char* first = text.data();
            const char* last = first + text.size();
            const auto [ptr, ec] = std::from_chars(first, last, number);
            if (ec != std::errc{} || ptr != last || text.empty()) {
                return fail("an integer");
            }
            return Value{number};
        }
        case ColumnType::Real: {
            std::istringstream in{std::string(text)};
            in.imbue(std::locale::classic());
            double number = 0.0;
            in >> number;
            if (in.fail() || !in.eof() || !std::isfinite(number)) {
                return fail("a finite real number");
            }
            return Value{number};
        }
        case ColumnType::Boolean: {
            std::string lowered(text);
            for (char& c : lowered) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            if (lowered == "1" || lowered == "true") {
                return Value{std::int64_t{1}};
            }
            if (lowered == "0" || lowered == "false") {
                return Value{std::int64_t{0}};
            }
            return fail("a boolean (0, 1, true or false)");
        }
    }
    return fail("a known type");
}

/**
 * @brief Converts a cell of a text format: empty text is NULL when the options say so, otherwise the hint applies.
 */
Result<Value> cellToValue(std::string_view text, const ImportOptions& options, const std::string& column) {
    if (options.emptyAsNull && text.empty()) {
        return Value{};
    }
    return textToValue(text, hintFor(options, column), column);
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

// ---------------------------------------------------------------- CSV

Result<std::vector<Record>> recordsFromCsv(const CSV::Table& table, const ImportOptions& options) {
    if (!table.hasHeader()) {
        return std::unexpected(Error{ErrorCode::FormatError, "a CSV table needs a header row to name its columns"});
    }
    if (auto valid = table.validateHeader(); !valid) {
        return std::unexpected(fromCsv(valid.error(), "header"));
    }
    const std::vector<std::string> names = table.columnNames();
    if (auto hints = checkHints(options, names); !hints) {
        return std::unexpected(hints.error());
    }

    std::vector<Record> records;
    records.reserve(table.rowCount());
    for (std::size_t row = 0; row < table.rowCount(); ++row) {
        const std::string where = "row " + std::to_string(row + 1);
        auto cells = table.rowView(row);
        if (!cells) {
            return std::unexpected(fromCsv(cells.error(), where));
        }
        if (cells->size() > names.size()) {
            return std::unexpected(Error{ErrorCode::FormatError,
                                         where + ": " + std::to_string(cells->size()) +
                                             " cells for a header of " + std::to_string(names.size())});
        }
        // The header defines the columns: every record has all of them, a cell missing from a short row is NULL.
        Record record;
        for (std::size_t column = 0; column < names.size(); ++column) {
            if (column >= cells->size()) {
                record.set(names[column], Value{});
                continue;
            }
            auto value = cellToValue((*cells)[column], options, names[column]);
            if (!value) {
                return std::unexpected(withContext(value.error(), where));
            }
            record.set(names[column], std::move(*value));
        }
        records.push_back(std::move(record));
    }
    return records;
}

Result<CSV::Table> recordsToCsv(const std::vector<Record>& records, CSV::ParseOptions options) {
    options.hasHeader = true;
    auto made = CSV::Table::parse("", options);
    if (!made) {
        return std::unexpected(fromCsv(made.error(), "creating the table"));
    }
    CSV::Table table = std::move(*made);

    const std::vector<std::string> names = unionColumns(records);
    if (names.empty() && !records.empty()) {
        return std::unexpected(Error{ErrorCode::InvalidArgument, "records without columns cannot be written as CSV"});
    }
    if (!names.empty()) {
        if (auto set = table.setColumnNames(names); !set) {
            return std::unexpected(fromCsv(set.error(), "header"));
        }
    }
    for (std::size_t index = 0; index < records.size(); ++index) {
        const std::vector<const Value*> aligned = alignValues(records[index], names);
        std::vector<std::string> cells;
        cells.reserve(names.size());
        for (std::size_t column = 0; column < names.size(); ++column) {
            if (isNull(aligned[column])) {
                cells.emplace_back();
                continue;
            }
            auto text = valueToText(*aligned[column], names[column]);
            if (!text) {
                return std::unexpected(withContext(text.error(), "record " + std::to_string(index + 1)));
            }
            cells.push_back(std::move(*text));
        }
        table.appendRow(std::move(cells));
    }
    return table;
}

Result<std::vector<Record>> loadCsvFile(const std::filesystem::path& path, const ImportOptions& options,
                                        const CSV::ParseOptions& parse) {
    auto table = CSV::Table::load(path, parse);
    if (!table) {
        return std::unexpected(fromCsv(table.error(), path.string()));
    }
    return recordsFromCsv(*table, options);
}

Result<void> saveCsvFile(const std::vector<Record>& records, const std::filesystem::path& path,
                         CSV::ParseOptions options) {
    auto table = recordsToCsv(records, options);
    if (!table) {
        return std::unexpected(table.error());
    }
    if (auto saved = table->save(path); !saved) {
        return std::unexpected(fromCsv(saved.error(), path.string()));
    }
    return {};
}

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
    auto text = readFile(path);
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
    return writeAtomic(path, JSON::serialize(*document, options));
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
    return writeAtomic(path, (*document)->saveToString());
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
