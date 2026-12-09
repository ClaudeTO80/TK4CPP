/**
 * @file Convert.h
 * @brief Internal conversion helpers shared by the record documents: text to value, value to text, and
 *        the column bookkeeping of record lists. Not installed.
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "TK4CPP/DB/Error.h"
#include "TK4CPP/DB/ImportOptions.h"
#include "TK4CPP/DB/Record.h"
#include "TK4CPP/DB/Value.h"

namespace TK4CPP::DB::detail {

/**
 * @brief Adds a position (row, record, element) in front of the message of an error.
 * @param error The error to extend.
 * @param where The position text.
 * @return The error with the position in its message.
 */
[[nodiscard]] Error withContext(Error error, const std::string& where);

/**
 * @brief Tells whether a value is NULL.
 * @param value The value, or nullptr for a column the record does not have.
 * @return True for nullptr and for std::monostate.
 */
[[nodiscard]] bool isNull(const Value* value) noexcept;

/**
 * @brief Column names of all records, in order of first appearance.
 * @param records The records.
 * @return The union of their column names.
 */
[[nodiscard]] std::vector<std::string> unionColumns(const std::vector<Record>& records);

/**
 * @brief Gives every record every column of the union, filling the missing ones with NULL.
 * @details Keeps the order each record already has and appends the missing columns after it.
 * @param records The records, changed in place.
 */
void completeWithNulls(std::vector<Record>& records);

/**
 * @brief The value of each column of a list, in the order of the list.
 * @param record The record.
 * @param names The column names.
 * @return One pointer per name: the value, or nullptr when the record does not have the column.
 */
[[nodiscard]] std::vector<const Value*> alignValues(const Record& record, const std::vector<std::string>& names);

/**
 * @brief Text form of a non-NULL value, as written to CSV and XML.
 * @param value The value; must not be NULL.
 * @param column The column name, for the error message.
 * @return The text, or ConversionError for a BLOB or a non-finite real.
 */
[[nodiscard]] Result<std::string> valueToText(const Value& value, const std::string& column);

/**
 * @brief Type hint of a column.
 * @param options The import options.
 * @param column The column name.
 * @return The hinted type, or Text when the column has no hint.
 */
[[nodiscard]] ColumnType hintFor(const ImportOptions& options, const std::string& column);

/**
 * @brief Checks that every hint names a column that the input has.
 * @param options The import options.
 * @param columns The columns of the input.
 * @return Success, or InvalidArgument for a hint on a column that is not in the input.
 */
[[nodiscard]] Result<void> checkHints(const ImportOptions& options, const std::vector<std::string>& columns);

/**
 * @brief Converts text to a value of the given type.
 * @param text The text.
 * @param type The type.
 * @param column The column name, for the error message.
 * @return The value, or ConversionError when the text is not of that type.
 */
[[nodiscard]] Result<Value> textToValue(std::string_view text, ColumnType type, const std::string& column);

/**
 * @brief Converts a text cell: empty text is NULL when the options say so, otherwise the hint applies.
 * @param text The cell text.
 * @param options The import options.
 * @param column The column name.
 * @return The value, or ConversionError.
 */
[[nodiscard]] Result<Value> cellToValue(std::string_view text, const ImportOptions& options, const std::string& column);

} // namespace TK4CPP::DB::detail
