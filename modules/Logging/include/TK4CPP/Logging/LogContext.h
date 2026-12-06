#pragma once

/**
 * @file LogContext.h
 * @brief Scope-based begin/end logging with elapsed time.
 * @details Declares ScopedLogContext, an RAII guard that writes a BEGIN record when it is
 *          constructed and an END record, carrying the elapsed time, when it is destroyed. The
 *          LL_SCOPE macro of LogLayer.h declares one of these guards.
 */

#include <chrono>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>

#include "TK4CPP/Logging/LogManager.h"

namespace TK4CPP::Logging {

/**
 * @brief Logs a `BEGIN` line on construction and an `END` line, with the elapsed time, on destruction.
 * @details Both lines are ordinary records at Info level of the chosen logger. They pass the
 *          normal filters: if the logger threshold is above Info, neither line is written, and
 *          sinks and observers see them like any other record. The lines carry the call site of
 *          the constructor, so `%s:%#` in a pattern points at the traced scope. The formats are
 *          `>>> BEGIN [context]` and `<<< END   [context] elapsed=N ms`.
 * @par Algorithm
 * -# The member `_start` is initialised with the steady-clock time at construction.
 * -# The constructor obtains the logger handle with LogManager::getLogger(), which may create the
 *    logger or initialise the manager implicitly, and keeps the handle.
 * -# The constructor logs `>>> BEGIN [context]` at Info with the call site.
 * -# The destructor computes elapsed() and logs `<<< END   [context] elapsed=N ms` on the kept
 *    handle, with the same call site.
 * @par Complexity
 * Constant time per scope, apart from the two logging calls.
 * @warning The END record goes through the handle obtained at construction. If the manager is shut
 *          down while asynchronous before the scope ends, the END record is dropped and spdlog
 *          reports the failure on stderr (see LogManager::shutdown).
 * @note Neither copyable nor movable: a scope is one object tied to one block.
 * @sa LL_SCOPE
 */
class ScopedLogContext {
public:
    /**
     * @brief Opens a traced scope and logs the BEGIN line.
     * @param context Free text identifying the scope, for example a request id. It is copied.
     * @param loggerName Logger used for both lines. Default: "default".
     * @param where Call site. Leave the default: `std::source_location::current()` is evaluated where
     *              the object is declared, which is what LL_SCOPE relies on.
     * @throws std::bad_alloc if the context string cannot be stored.
     */
    explicit ScopedLogContext(std::string context,
                              std::string_view loggerName = "default",
                              std::source_location where = std::source_location::current());

    /**
     * @brief Logs the END line with the elapsed time.
     * @details See the algorithm on the class. The destructor does not throw under normal operation,
     *          because spdlog reports logger errors through its error handler.
     */
    ~ScopedLogContext();

    /**
     * @brief Not copyable.
     */
    ScopedLogContext(const ScopedLogContext&) = delete;
    /**
     * @brief Not copy-assignable.
     */
    ScopedLogContext& operator=(const ScopedLogContext&) = delete;

    /**
     * @brief Time elapsed since construction.
     * @return Elapsed time truncated to whole milliseconds.
     * @details Reads std::chrono::steady_clock, so wall-clock changes have no effect. It can be called
     *          at any time, and the value is computed on each call:
     *          \f[ \Delta t_{\text{ms}} = \left\lfloor \frac{t_{\text{now}} - t_{\text{start}}}{1\,\text{ms}} \right\rfloor \f]
     * @par Complexity
     * O(1).
     */
    std::chrono::milliseconds elapsed() const;

private:
    /**
     * @brief Logger handle used for the BEGIN and END lines.
     * @details Keeps the logger alive until the END line is written, even if the manager replaces it.
     */
    std::shared_ptr<spdlog::logger>       _logger;
    /**
     * @brief Context text copied at construction; repeated in the END line.
     */
    std::string                           _context;
    /**
     * @brief Call site reported with both lines.
     */
    std::source_location                  _where;
    /**
     * @brief Steady-clock time captured at construction; the origin of elapsed().
     */
    std::chrono::steady_clock::time_point _start = std::chrono::steady_clock::now();
};

} // namespace TK4CPP::Logging
