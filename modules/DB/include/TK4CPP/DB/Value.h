/**
 * @file Value.h
 * @brief Backend-independent cell values, named statement parameters and result sets.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <variant>
#include <vector>

#include "TK4CPP/DB/Export.h"

namespace TK4CPP::DB {

/** @brief Binary data of a BLOB column or parameter. */
using Blob = std::vector<std::byte>;

/**
 * @brief One SQL value: NULL, a 64-bit integer, a double, a text string or binary data.
 * @details `std::monostate` represents SQL NULL. A cell comes back as the SQLite storage class of its value:
 *          integers as int64, reals as double, text as string. This holds for columns with a declared type
 *          and for expressions without one, so `COUNT(*)` is an int64. Date and time columns are returned as
 *          text in the form `YYYY-MM-DD HH:MM:SS`. A BLOB column, or a Blob value, comes back as a Blob.
 */
using Value = std::variant<std::monostate, std::int64_t, double, std::string, Blob>;

/**
 * @brief Named parameters of a statement.
 * @details The key is the parameter name **without** the leading colon: the key `"id"` binds the
 *          placeholder `:id` in the SQL text. Order does not matter.
 */
using Params = std::map<std::string, Value, std::less<>>;

/**
 * @brief Rows returned by a query, fully materialised in memory.
 */
struct TK4CPP_DB_EXPORT ResultSet {
    std::vector<std::string> columns;            ///< Column names, in SELECT order.
    std::vector<std::vector<Value>> rows;        ///< One vector per row, with one Value per column.
};

} // namespace TK4CPP::DB
