/**
 * @file Error.h
 * @brief Error type and result alias shared by the TK4CPP::JSON module.
 *
 * Every fallible operation of the module reports failure through `Result<T>`, that is
 * `std::expected<T, Error>`. An Error carries a machine-readable ErrorCode and a
 * human-readable message. The message text is produced by the parser backend for
 * ParseError and by TK4CPP::JSON for the other codes; its wording is not stable and must not
 * be matched programmatically.
 */
#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "TK4CPP/JSON/Export.h"

/**
 * @namespace TK4CPP::JSON
 * @brief JSON value model, parser and serializer with a selectable backend.
 */
namespace TK4CPP::JSON {

/**
 * @brief Reason why a JSON operation failed.
 */
enum class ErrorCode {
    ParseError,    ///< The input text is not valid JSON (see Error::message).
    TypeMismatch,  ///< The Value does not hold the requested type, or the operation does not apply to it.
    KeyNotFound,   ///< The requested object key does not exist.
    IndexOutOfRange, ///< The requested array index is not smaller than the array size.
    OutOfRange     ///< The number cannot be represented in the requested integer type.
};

/**
 * @brief Returns the name of an ErrorCode as a string literal.
 * @param code The error code to name.
 * @return A static string such as `"ParseError"`; never empty.
 */
TK4CPP_JSON_EXPORT std::string_view toString(ErrorCode code) noexcept;

/**
 * @brief Failure description returned by the TK4CPP::JSON API.
 */
struct TK4CPP_JSON_EXPORT Error {
    ErrorCode code;     ///< Machine-readable reason.
    std::string message; ///< Human-readable detail, possibly empty.
};

/**
 * @brief Result type used by every fallible operation of the module.
 * @tparam T The value type on success (`void` is allowed).
 */
template <class T>
using Result = std::expected<T, Error>;

} // namespace TK4CPP::JSON
