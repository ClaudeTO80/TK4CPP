/**
 * @file RecordIO.h
 * @brief XML conversions of records, and loading and inserting records with a database.
 * @details CSV and JSON are handled by CsvDocument (Formats/CsvDocument.h) and JsonDocument
 *          (Formats/JsonDocument.h). The XML functions of this header will be replaced by an XmlDocument in the
 *          same pattern.
 *
 *          Value mapping:
 *          - NULL is written as an omitted XML element;
 *          - integers and reals keep their shortest round-trip text in XML;
 *          - a BLOB has no text form, so writing one to XML fails with ConversionError;
 *          - bool columns are stored as 0/1 integers, and read back as integers unless a Boolean hint applies.
 *
 *          Columns missing from some records are filled with NULL, so every imported record of one load has
 *          the same column set.
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "TK4CPP/DB/Connection.h"
#include "TK4CPP/DB/Error.h"
#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/ImportOptions.h"
#include "TK4CPP/DB/Query.h"
#include "TK4CPP/DB/Record.h"
#include "TK4CPP/XML/XML.h"

namespace TK4CPP::DB {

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
