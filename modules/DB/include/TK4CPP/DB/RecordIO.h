/**
 * @file RecordIO.h
 * @brief Loading and inserting records with a database.
 * @details The record documents (Formats/CsvDocument.h, Formats/JsonDocument.h, Formats/XmlDocument.h) handle the
 *          text formats. This header only moves records between a table and a connection.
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
#include "TK4CPP/DB/Query.h"
#include "TK4CPP/DB/Record.h"

namespace TK4CPP::DB {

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
