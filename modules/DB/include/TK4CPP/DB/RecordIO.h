/**
 * @file RecordIO.h
 * @brief Conversion of records to and from CSV, JSON and XML, and loading and saving them with a database.
 * @details A record list is the common currency between the three document formats and the database:
 *          - CSV goes through TK4CPP::CSV::Table (header row = column names, every cell is text);
 *          - JSON goes through TK4CPP::JSON::Value (an array of objects, one object per record);
 *          - XML goes through TK4CPP::XML::IXmlDocument (one row element per record, one child element per
 *            column, the text of the element is the value).
 *
 *          Value mapping:
 *          - NULL is written as an empty CSV cell, as an omitted XML element and as JSON `null`;
 *          - integers and reals keep their numeric form in JSON and their shortest round-trip text in CSV and XML;
 *          - a BLOB has no text form, so writing one to CSV, JSON or XML fails with ConversionError;
 *          - bool columns are stored as 0/1 integers: they are written as such, and read back as integers
 *            unless the column has a Boolean hint (see ImportOptions).
 *
 *          Reading text formats gives strings or hint-typed values. Columns missing from some records are
 *          filled with NULL, so every imported record of one load has the same column set.
 *
 * @par Example
 * @code
 * auto rows = TK4CPP::DB::loadCsvFile("people.csv", {.types = {{"id", TK4CPP::DB::ColumnType::Integer}}});
 * if (rows) {
 *     auto conn = TK4CPP::DB::connect({"sqlite3", "db=app.db"});
 *     auto table = TK4CPP::DB::Table("people");
 *     (void)TK4CPP::DB::insertRecords(**conn, table, *rows);
 * }
 * @endcode
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "TK4CPP/CSV/Table.h"
#include "TK4CPP/DB/Connection.h"
#include "TK4CPP/DB/Error.h"
#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/Query.h"
#include "TK4CPP/DB/Record.h"
#include "TK4CPP/JSON/Json.h"
#include "TK4CPP/JSON/Value.h"
#include "TK4CPP/XML/XML.h"

namespace TK4CPP::DB {

/**
 * @brief Type a text value is converted to when it is read from CSV or XML.
 * @details JSON carries its own types, so the hints are not used for JSON.
 */
enum class ColumnType {
    Text,    ///< Keep the text as it is. Default.
    Integer, ///< A whole number in decimal notation with an optional leading `-`.
    Real,    ///< A finite decimal number; `inf` and `nan` are rejected.
    Boolean  ///< `0`/`false` or `1`/`true`, case-insensitive; stored as the integer 0 or 1.
};

/**
 * @brief Options for reading CSV and XML text into records.
 */
struct TK4CPP_DB_EXPORT ImportOptions {
    /**
     * @brief Type hints per column name. A column without a hint is read as Text.
     * @details Naming a column that does not occur in the input is an InvalidArgument error, so a
     *          misspelt hint is not ignored silently.
     */
    std::map<std::string, ColumnType, std::less<>> types;

    /**
     * @brief Whether an empty text value (an empty CSV cell or an empty XML element) becomes NULL.
     * @details Default true. Text cannot tell an empty string from NULL in CSV, so with this option set to
     *          false an empty cell is read as an empty string, whatever the hint.
     */
    bool emptyAsNull = true;
};

/**
 * @brief Reads records from a CSV table; the header row names the columns.
 * @param table The table, parsed with a header (hasHeader() must be true).
 * @param options Type hints and the empty-cell rule.
 * @return One record per data row, or FormatError (no header, duplicate or empty column names, a row wider
 *         than the header), InvalidArgument (a hint names a column that is not in the header) or
 *         ConversionError (a cell does not fit its column type; the message gives the row and column).
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<std::vector<Record>> recordsFromCsv(const CSV::Table& table,
                                                                          const ImportOptions& options = {});

/**
 * @brief Writes records to a CSV table with a header row.
 * @param records The records. Their columns are unioned in order of first appearance; a column a record
 *                does not have is written as an empty cell.
 * @param options Parsing and writing options of the CSV module. The header is always written, so
 *                options.hasHeader is forced to true.
 * @return The table, or ConversionError (a BLOB value, or a non-finite real), or InvalidArgument (records
 *         without columns).
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<CSV::Table> recordsToCsv(const std::vector<Record>& records,
                                                               CSV::ParseOptions options = {});

/**
 * @brief Reads records from a JSON document.
 * @param document An array of objects. Each object becomes one record; each member becomes a column.
 * @return The records, or FormatError (not an array, an element that is not an object, or a member whose
 *         value is an array or an object).
 * @note Column order follows the key order of JSON objects, which is sorted by key.
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<std::vector<Record>> recordsFromJson(const JSON::Value& document);

/**
 * @brief Writes records as a JSON array of objects.
 * @param records The records. Every object has every column of the union of the records; a missing
 *                value is written as `null`.
 * @return The JSON value, or ConversionError (a BLOB value, or a non-finite real).
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<JSON::Value> recordsToJson(const std::vector<Record>& records);

/**
 * @brief Reads records from an XML document.
 * @param document The document. Each child element of the root is one record; each child element of a
 *                 record is one column, named after the element and valued by its text. Attributes and
 *                 text outside the elements are ignored.
 * @param options Type hints and the empty-element rule.
 * @return The records, or FormatError (no root element, an element nested inside a column, or a column that
 *         occurs twice in one record), InvalidArgument (a hint names a column that does not occur) or
 *         ConversionError.
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<std::vector<Record>> recordsFromXml(const XML::IXmlDocument& document,
                                                                          const ImportOptions& options = {});

/**
 * @brief Writes records as an XML document using the libxml2 backend.
 * @param records The records. Each one becomes a row element; NULL values are omitted.
 * @param rootName Name of the root element.
 * @param rowName Name of the element of each record.
 * @return The document, or FormatError (a root, row or column name that is not a valid XML name), or
 *         ConversionError (a BLOB value, or a non-finite real).
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<std::shared_ptr<XML::IXmlDocument>> recordsToXml(
    const std::vector<Record>& records, const std::string& rootName = "records",
    const std::string& rowName = "record");

/**
 * @brief Reads a CSV file into records.
 * @param path The file to read.
 * @param options Type hints and the empty-cell rule.
 * @param parse Separator, quote, encoding and ragged-row options of the CSV module.
 * @return The records; IoError if the file cannot be read, otherwise the errors of recordsFromCsv() or
 *         FormatError for a CSV syntax problem.
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<std::vector<Record>> loadCsvFile(const std::filesystem::path& path,
                                                                       const ImportOptions& options = {},
                                                                       const CSV::ParseOptions& parse = {});

/**
 * @brief Writes records to a CSV file, replacing its contents.
 * @param records The records (see recordsToCsv()).
 * @param path The file to write.
 * @param options Parsing and writing options of the CSV module.
 * @return Success, or IoError if the file cannot be written, or the errors of recordsToCsv().
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<void> saveCsvFile(const std::vector<Record>& records,
                                                        const std::filesystem::path& path,
                                                        CSV::ParseOptions options = {});

/**
 * @brief Reads a JSON file into records.
 * @param path The file to read.
 * @return The records; IoError if the file cannot be read, otherwise the errors of recordsFromJson() or
 *         FormatError for invalid JSON.
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<std::vector<Record>> loadJsonFile(const std::filesystem::path& path);

/**
 * @brief Writes records to a JSON file, replacing its contents.
 * @param records The records (see recordsToJson()).
 * @param path The file to write.
 * @param options Formatting options of the JSON module.
 * @return Success, or IoError, or the errors of recordsToJson().
 * @details The text goes to `<path>.tmp` first and is then renamed over `path`.
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<void> saveJsonFile(const std::vector<Record>& records,
                                                         const std::filesystem::path& path,
                                                         JSON::SerializeOptions options = {});

/**
 * @brief Reads an XML file into records.
 * @param path The file to read.
 * @param options Type hints and the empty-element rule.
 * @return The records; IoError if the file does not exist or cannot be read, FormatError if it is not a
 *         well-formed document with a root element, otherwise the errors of recordsFromXml().
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<std::vector<Record>> loadXmlFile(const std::filesystem::path& path,
                                                                       const ImportOptions& options = {});

/**
 * @brief Writes records to an XML file, replacing its contents.
 * @param records The records (see recordsToXml()).
 * @param path The file to write.
 * @param rootName Name of the root element.
 * @param rowName Name of the element of each record.
 * @return Success, or IoError, or the errors of recordsToXml().
 * @details The text goes to `<path>.tmp` first and is then renamed over `path`.
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<void> saveXmlFile(const std::vector<Record>& records,
                                                        const std::filesystem::path& path,
                                                        const std::string& rootName = "records",
                                                        const std::string& rowName = "record");

/**
 * @brief Inserts records into a table, all in one transaction.
 * @param conn An open connection.
 * @param table The target table.
 * @param records The records; each record's columns name the target columns.
 * @return The number of inserted records. If any insert fails, nothing is kept: the transaction is rolled back
 *         and the first Error is returned.
 * @note An empty list is a no-op that returns 0 without opening a transaction.
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<std::size_t> insertRecords(IConnection& conn, const Table& table,
                                                                 const std::vector<Record>& records);

/**
 * @brief Runs a SELECT and returns its rows as records.
 * @param conn An open connection.
 * @param statement The query, for example `Table("people").select().where(...).orderBy(...)`.
 * @return The rows, in the order the statement produces them.
 */
[[nodiscard]] TK4CPP_DB_EXPORT Result<std::vector<Record>> selectRecords(IConnection& conn,
                                                                         const Select& statement);

} // namespace TK4CPP::DB
