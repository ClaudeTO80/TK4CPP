/**
 * @file LogConfig.cpp
 * @brief Factory functions of LogConfig: the predefined profiles.
 * @details The profiles are documented on the declarations in TK4CPP/Logging/LogConfig.h. Each one
 *          only builds a value; no file or sink is created until LogManager::init().
 */

#include "TK4CPP/Logging/LogConfig.h"

namespace TK4CPP::Logging {

/**
 * @brief Builds a console-only configuration.
 * @return One Console sink named `console`, with the default pattern.
 */
LogConfig LogConfig::consoleOnly(Level level) {
    return LogConfig{}
        .withLevel(level)
        .addSink(SinkConfig{SinkConfig::Type::Console}
                     .withName("console")
                     .withLevel(level));
}

/**
 * @brief Builds a console plus rotating file configuration.
 * @return A Console sink at Debug, and a RotatingFile sink at @p level with 20 MiB per file and 7 copies.
 * @details The effective console threshold is \f$ \max(\text{level}, \text{Debug}) \f$.
 */
LogConfig LogConfig::fileAndConsole(const std::string& filePath, Level level) {
    return LogConfig{}
        .withLevel(level)
        .addSink(SinkConfig{SinkConfig::Type::Console}
                     .withName("console")
                     .withLevel(Level::Debug))
        .addSink(SinkConfig{SinkConfig::Type::RotatingFile}
                     .withName("file")
                     .withFile(filePath)
                     .withLevel(level)
                     .withMaxSize(20 * 1024 * 1024)
                     .withMaxFiles(7));
}

/**
 * @brief Builds the production profile.
 * @return Asynchronous logger at Info with a 16384-message queue; console at Warn; a daily log at Info; an error log at Error.
 * @details The DailyFile sink has no retention limit (see the declaration).
 */
LogConfig LogConfig::production(const std::string& logDir, const std::string& appName) {
    return LogConfig{}
        .withLevel(Level::Info)
        .withAsync(16384)
        .withNotifications(true)
        .addSink(SinkConfig{SinkConfig::Type::Console}
                     .withName("console")
                     .withLevel(Level::Warn)
                     .withPattern("[%H:%M:%S] [%^%l%$] %v"))
        .addSink(SinkConfig{SinkConfig::Type::DailyFile}
                     .withName("daily")
                     .withFile(logDir + "/" + appName + ".log")
                     .withLevel(Level::Info))
        .addSink(SinkConfig{SinkConfig::Type::RotatingFile}
                     .withName("errors")
                     .withFile(logDir + "/" + appName + "_errors.log")
                     .withLevel(Level::Error)
                     .withMaxSize(50 * 1024 * 1024)
                     .withMaxFiles(10));
}

/**
 * @brief Builds the development profile.
 * @return Everything at Trace to the console, with function names in the pattern.
 */
LogConfig LogConfig::development() {
    return LogConfig{}
        .withLevel(Level::Trace)
        .withPattern("[%H:%M:%S.%e] [%n] [%^%l%$] [%s:%#@%!] %v")
        .addSink(SinkConfig{SinkConfig::Type::Console}
                     .withName("console")
                     .withLevel(Level::Trace));
}

} // namespace TK4CPP::Logging
