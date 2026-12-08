/**
 * @file Error.h
 * @brief Error type and result alias shared by the TK4CPP::CSV module.
 *
 * Every fallible operation of the module reports failure through `Result<T>`, that is
 * `std::expected<T, Error>`. An Error carries a machine-readable ErrorCode and a
 * human-readable message. The message is intended for people; its wording is not stable
 * and must not be matched programmatically.
 */
#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "TK4CPP/CSV/Export.h"

/**
 * @namespace TK4CPP::CSV
 * @brief CSV table model with parsing and writing through a private backend.
 */
namespace TK4CPP::CSV {

/**
 * @brief Reason why a CSV operation failed.
 */
enum class ErrorCode {
    IoError,           ///< A file could not be opened, read or written.
    ParseError,        ///< The backend failed while parsing the text.
    WriteError,        ///< The backend failed while serializing the table.
    RowOutOfRange,     ///< The row index is not smaller than the number of data rows.
    ColumnOutOfRange,  ///< The column index is not smaller than the number of cells in the row.
    NoHeader,          ///< A column was addressed by name, but the table has no header.
    ColumnNotFound,    ///< No header column has the requested name.
    ConversionError,   ///< A cell text could not be converted to the requested type.
    DuplicateColumn,   ///< A column name is already used by another header column.
    InvalidHeader,     ///< A column name is empty, or the header otherwise breaks the naming rules.
    ColumnCountMismatch ///< A column operation does not fit the widths of the existing rows or header.
};

/**
 * @brief Returns the name of an ErrorCode as a string literal.
 * @param code The error code to name.
 * @return A static string such as `"IoError"`; never empty.
 */
TK4CPP_CSV_EXPORT std::string_view toString(ErrorCode code) noexcept;

/**
 * @brief Failure description returned by the TK4CPP::CSV API.
 */
struct TK4CPP_CSV_EXPORT Error {
    ErrorCode code;      ///< Machine-readable reason.
    std::string message; ///< Human-readable detail, possibly empty.
};

/**
 * @brief Result type used by every fallible operation of the module.
 * @tparam T The value type on success (`void` is allowed).
 */
template <class T>
using Result = std::expected<T, Error>;

} // namespace TK4CPP::CSV
