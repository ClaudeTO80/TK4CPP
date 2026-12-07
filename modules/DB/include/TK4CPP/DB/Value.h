/**
 * @file Value.h
 * @brief Backend-independent cell values, named statement parameters and result sets.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <variant>
#include <vector>

#include "TK4CPP/DB/Export.h"

namespace TK4CPP::DB {

/**
 * @brief One SQL value: NULL, a 64-bit integer, a double or a text string.
 * @details `std::monostate` represents SQL NULL. The type of a cell follows the **declared** type of its
 *          column: `INTEGER`, `REAL` and `TEXT` columns come back as int64, double and string. An expression
 *          without a declared type (for example `COUNT(*)`) is reported by the backend as text, so use a
 *          table column or the rows' size when the type matters. Date and time columns are returned as text
 *          in the form `YYYY-MM-DD HH:MM:SS`. Binary (BLOB) columns are not supported yet.
 */
using Value = std::variant<std::monostate, std::int64_t, double, std::string>;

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
