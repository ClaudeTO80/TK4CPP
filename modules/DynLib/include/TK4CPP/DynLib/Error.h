/**
 * @file Error.h
 * @brief Error type of the TK4CPP::DynLib module.
 *
 * @details
 * Every fallible operation of the module reports failure through `Result<T>`, that is
 * `std::expected<T, Error>`. An Error carries a machine-readable ErrorCode and a human-readable
 * message. The message is for logs only: do not match on its text.
 */
#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "TK4CPP/DynLib/Export.h"

/**
 * @namespace TK4CPP::DynLib
 * @brief Runtime loading of shared libraries and modules: open, symbol lookup and unload.
 *        Errors are reported as values; no exception is thrown by the module.
 */
namespace TK4CPP::DynLib {

/**
 * @brief Reason why a dynamic library operation failed.
 *
 * @see Error
 */
enum class ErrorCode {
    InvalidArgument, ///< An empty path or an empty symbol name was given.
    LoadFailed,      ///< The file is missing, is not a loadable library, or its dependencies could not be resolved.
    SymbolNotFound,  ///< The library does not export the requested symbol.
};

/**
 * @brief Failure description returned by the TK4CPP::DynLib API.
 *
 * @see ErrorCode
 */
struct TK4CPP_DYNLIB_EXPORT Error {
    ErrorCode code;      ///< Machine-readable reason.
    std::string message; ///< Human-readable detail, including the system message, for logs.
};

/**
 * @brief Result type used by every fallible operation of the module.
 *
 * @tparam T Value type on success.
 */
template <class T>
using Result = std::expected<T, Error>;

/**
 * @brief Returns a short, stable name for an error code.
 * @param code The error code.
 * @return A view with static storage duration.
 */
[[nodiscard]] TK4CPP_DYNLIB_EXPORT std::string_view toString(ErrorCode code) noexcept;

} // namespace TK4CPP::DynLib
