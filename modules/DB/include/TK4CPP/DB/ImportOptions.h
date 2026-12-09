/**
 * @file ImportOptions.h
 * @brief Column type hints and import options shared by the record documents.
 */
#pragma once

#include <functional>
#include <map>
#include <string>

#include "TK4CPP/DB/Export.h"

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

} // namespace TK4CPP::DB
