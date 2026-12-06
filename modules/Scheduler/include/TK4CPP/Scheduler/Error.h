/**
 * @file Error.h
 * @brief Error type and result alias used by the whole scheduler module.
 * @details All fallible public operations of the module return Result<T>, i.e. std::expected<T, Error>.
 * No exception crosses the public API for expected failures; exceptions are reserved for programming
 * errors (for example ThreadPoolAdapter with a null pool). Error categories are listed in ErrorCode.
 */
#pragma once

#include <expected>
#include <string>
#include <utility>

namespace TK4CPP::Scheduler {

/**
 * @brief Error categories reported by the scheduler module.
 * @details Each enumerator is documented where it is produced. Use toString for logging.
 */
enum class ErrorCode {
    InvalidArgument, ///< A parameter is empty, out of range or otherwise unusable.
    InvalidCron,     ///< A cron expression could not be parsed.
    NotFound,        ///< A job or trigger id is unknown.
    AlreadyExists,   ///< A job or trigger id is already in use.
    UnknownJobType,  ///< No handler is registered for the job type.
    InvalidState,    ///< The operation is not allowed in the current scheduler/trigger state.
    StoreFailure,    ///< The persistence backend reported an error.
    ExecutorRejected ///< The executor refused the execution (stopped, queue full).
};

/**
 * @brief Error value carried by Result.
 * @invariant message is human readable; code is the value to test programmatically.
 * @sa ErrorCode, toString
 */
struct Error {
    ErrorCode code;      ///< Machine readable category.
    std::string message; ///< Human readable description.
};

/**
 * @brief Result of a fallible scheduler operation: a value of type T, or an Error.
 * @tparam T Value type on success. Operations with no value use T = void.
 * @details An alias of std::expected<T, Error> (C++23). Test with `if (r)` or `r.has_value()`;
 * read the failure with `r.error()`. Expected failures are never thrown.
 */
template <class T>
using Result = std::expected<T, Error>;

/**
 * @brief Builds an unexpected value ready to be returned from a function returning Result.
 * @param code    Error category.
 * @param message Human readable description.
 * @return An std::unexpected<Error> holding {code, message}.
 * @par Complexity
 * O(length of message) for the move of the string.
 */
[[nodiscard]] inline std::unexpected<Error> makeError(ErrorCode code, std::string message) {
    return std::unexpected<Error>{Error{code, std::move(message)}};
}

/**
 * @brief Returns a stable textual name for an error code.
 * @param code Error category.
 * @return The enumerator name as a string literal (for example "NotFound"), or "Unknown" for a value
 *         outside the enumeration.
 * @note The returned pointer refers to a string literal and never needs to be freed.
 */
[[nodiscard]] constexpr const char* toString(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::InvalidArgument: return "InvalidArgument";
    case ErrorCode::InvalidCron: return "InvalidCron";
    case ErrorCode::NotFound: return "NotFound";
    case ErrorCode::AlreadyExists: return "AlreadyExists";
    case ErrorCode::UnknownJobType: return "UnknownJobType";
    case ErrorCode::InvalidState: return "InvalidState";
    case ErrorCode::StoreFailure: return "StoreFailure";
    case ErrorCode::ExecutorRejected: return "ExecutorRejected";
    }
    return "Unknown";
}

} // namespace TK4CPP::Scheduler
