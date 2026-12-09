/**
 * @file Error.h
 * @brief Error type and result alias shared by the TK4CPP::DB module.
 *
 * Every fallible operation of the module reports failure through `Result<T>`, that is
 * `std::expected<T, Error>`. An Error carries a machine-readable ErrorCode and a human-readable
 * message. The message is produced by the backend and its wording is not stable: do not match it
 * programmatically, match the ErrorCode instead.
 */
#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "TK4CPP/DB/Export.h"

/**
 * @namespace TK4CPP::DB
 * @brief Backend-independent database access (connections, parameters, result sets).
 */
namespace TK4CPP::DB {

/**
 * @brief Reason why a database operation failed.
 */
enum class ErrorCode {
    InvalidArgument,   ///< A connection setting or a parameter name is empty or malformed.
    ConnectionFailed,  ///< The driver is unknown or the database could not be opened.
    NotConnected,      ///< The operation was called on a connection that is closed.
    QueryFailed,       ///< The SQL statement could not be prepared, bound or executed.
    TransactionFailed, ///< begin, commit or rollback failed.
    IoError,           ///< A file read or write of the RecordIO functions failed.
    FormatError,       ///< A CSV, JSON or XML input has a syntax problem or does not have the expected shape.
    ConversionError    ///< A value does not fit its column type, or has no text form (BLOB, non-finite real).
};

/**
 * @brief Returns the name of an ErrorCode as a string literal.
 * @param code The error code to name.
 * @return A static string such as `"ConnectionFailed"`; never empty.
 */
TK4CPP_DB_EXPORT std::string_view toString(ErrorCode code) noexcept;

/**
 * @brief Failure description returned by the TK4CPP::DB API.
 */
struct TK4CPP_DB_EXPORT Error {
    ErrorCode code;      ///< Machine-readable reason.
    std::string message; ///< Human-readable detail from the backend, possibly empty.
};

/**
 * @brief Result type used by every fallible operation of the module.
 * @tparam T The value type on success (`void` is allowed).
 */
template <class T>
using Result = std::expected<T, Error>;

} // namespace TK4CPP::DB
