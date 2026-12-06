#pragma once

/**
 * @file LogLevel.h
 * @brief Severity levels used by the TK4CPP logging module.
 * @details Declares Level, the threshold type shared by loggers, sinks, observers and
 *          configuration. The header has no dependencies, so every other header of the
 *          module can include it without pulling in spdlog.
 */

/**
 * @namespace TK4CPP::Logging
 * @brief Public interface of the logging module.
 * @details Contains the process-wide LogManager, the configuration types, the observer
 *          types and the logging macros of LogLayer.h. Implementation helpers live in the
 *          nested namespace TK4CPP::Logging::detail and are not part of the installed API.
 */
/**
 * @namespace TK4CPP
 * @brief Root namespace of the TK4CPP framework. The Logging module contributes TK4CPP::Logging.
 */
namespace TK4CPP::Logging {

/**
 * @brief Log severity levels, from the most verbose (Trace) to the disabling threshold (Off).
 * @details A record of level \f$ l \f$ passes a threshold \f$ t \f$ when \f$ l \ge t \f$. The
 *          order is the declaration order: `Trace < Debug < Info < Warn < Error < Critical < Off`.
 *          `Off` is a threshold only, never the level of a record: a logger or sink whose
 *          threshold is `Off` receives nothing.
 * @par Numeric values
 * The enumerators are numbered 0 (Trace) to 6 (Off), which matches the default
 * `SPDLOG_LEVEL_*` constants of spdlog. The conversions detail::toSpdLevel() and
 * detail::fromSpdLevel() are explicit switches and do not depend on that numbering.
 * @sa LogManager::setLevel, LogManager::setGlobalLevel, SinkConfig::level
 */
enum class Level {
    Trace = 0, ///< Very fine-grained diagnostic output.
    Debug,     ///< Debugging information.
    Info,      ///< Normal operational messages.
    Warn,      ///< Something unexpected, but recoverable.
    Error,     ///< An operation failed.
    Critical,  ///< The application is likely unable to continue.
    Off        ///< Disables logging when used as a threshold.
};

} // namespace TK4CPP::Logging
