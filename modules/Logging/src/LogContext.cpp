/**
 * @file LogContext.cpp
 * @brief Implementation of ScopedLogContext.
 * @details The BEGIN and END lines use the call site captured by std::source_location. Elapsed time is
 *          measured with std::chrono::steady_clock.
 */

#include "TK4CPP/Logging/LogContext.h"

namespace TK4CPP::Logging {

/**
 * @brief Internal helper that converts the call site for spdlog.
 */
namespace {
/**
 * @brief Converts a std::source_location to spdlog's source location.
 * @param w Call site.
 * @return An spdlog source location with the same file, line and function.
 * @details The strings come from the static storage of std::source_location and stay valid for the program lifetime.
 */
spdlog::source_loc toSourceLoc(const std::source_location& w) {
    return spdlog::source_loc{w.file_name(), static_cast<int>(w.line()), w.function_name()};
}
} // namespace

/**
 * @brief Opens the scope and logs the BEGIN line. See the algorithm on ScopedLogContext in LogContext.h.
 * @details The member initialisers run first: the logger handle from getLogger(), the copied context,
 *          the call site and the start time. The constructor body then logs `>>> BEGIN [context]` at Info.
 */
ScopedLogContext::ScopedLogContext(std::string context,
                                   std::string_view loggerName,
                                   std::source_location where)
    : _logger(LogManager::instance().getLogger(loggerName))
    , _context(std::move(context))
    , _where(where) {
    _logger->log(toSourceLoc(_where), spdlog::level::info, ">>> BEGIN [{}]", _context);
}

/**
 * @brief Logs the END line with the elapsed time, on the logger obtained at construction.
 * @details The elapsed time is computed before the call. The call site is the one of the constructor.
 */
ScopedLogContext::~ScopedLogContext() {
    _logger->log(toSourceLoc(_where), spdlog::level::info, "<<< END   [{}] elapsed={}ms",
                 _context, elapsed().count());
}

/**
 * @brief Time elapsed since construction, in whole milliseconds.
 * @return The steady-clock difference, truncated.
 */
std::chrono::milliseconds ScopedLogContext::elapsed() const {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - _start);
}

} // namespace TK4CPP::Logging
