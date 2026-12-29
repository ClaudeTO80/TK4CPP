/**
 * @file Error.h
 * @brief Error type and result alias shared by the TK4CPP::PropertiesFile module.
 *
 * Every fallible operation of the module reports failure through `Result<T>`, that is
 * `std::expected<T, Error>`. An Error carries a machine-readable ErrorCode and a human-readable
 * message. The message is intended for people; its wording is not stable and must not be matched
 * programmatically.
 */
#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "TK4CPP/PropertiesFile/Export.h"

namespace TK4CPP::PropertiesFile {

/**
 * @brief Reason why a PropertiesFile operation failed.
 */
enum class ErrorCode {
    IoError,        ///< A file could not be opened, read, written or renamed.
    ParseError,     ///< The text is not a valid properties document (bad escape, empty key, ...).
    InvalidKey,     ///< An empty key was passed to a mutating operation.
    KeyNotFound,    ///< The requested key is not present in the document.
    ConversionError ///< The value text cannot be converted to the requested type.
};

/**
 * @brief Returns the name of an ErrorCode as a string literal.
 * @param code The error code to name.
 * @return A static string such as `"ParseError"`; never empty.
 */
TK4CPP_PROPERTIESFILE_EXPORT std::string_view toString(ErrorCode code) noexcept;

/**
 * @brief Failure description returned by the TK4CPP::PropertiesFile API.
 */
struct TK4CPP_PROPERTIESFILE_EXPORT Error {
    ErrorCode   code;    ///< Machine-readable reason.
    std::string message; ///< Human-readable detail; parse errors include the line number.
};

/**
 * @brief Result type used by every fallible operation of the module.
 * @tparam T The value type on success (`void` is allowed).
 */
template <class T>
using Result = std::expected<T, Error>;

} // namespace TK4CPP::PropertiesFile
