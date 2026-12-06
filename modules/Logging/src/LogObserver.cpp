/**
 * @file LogObserver.cpp
 * @brief Implementation of LogObserver.
 * @details An observer keeps only the subscription ids. Each subscribe call forwards to the manager,
 *          and unsubscribeAll() removes the ids through the manager.
 */

#include "TK4CPP/Logging/LogObserver.h"

#include "TK4CPP/Logging/LogManager.h"

namespace TK4CPP::Logging {

/**
 * @brief Stores the manager reference. No subscription is made.
 */
LogObserver::LogObserver(LogManager& manager) : _manager(manager) {}

/**
 * @brief Removes every subscription made through this object.
 */
LogObserver::~LogObserver() { unsubscribeAll(); }

/**
 * @brief Subscribes a log callback and remembers its id.
 * @return `*this`, for chaining.
 */
LogObserver& LogObserver::onLog(LogHandler handler, Level minLevel, std::string loggerFilter) {
    _ids.push_back(_manager.subscribeLog(std::move(handler), minLevel, std::move(loggerFilter)));
    return *this;
}

/**
 * @brief Subscribes a lifecycle callback and remembers its id.
 * @return `*this`, for chaining.
 */
LogObserver& LogObserver::onSystem(SystemHandler handler) {
    _ids.push_back(_manager.subscribeSystem(std::move(handler)));
    return *this;
}

/**
 * @brief Removes every subscription of this observer.
 * @details Steps: move the id list out of the member, clear the member, then unsubscribe each id
 *          from the manager. The move comes first so that a callback re-entering this function sees an empty list.
 */
void LogObserver::unsubscribeAll() noexcept {
    // Copy first: a callback running on this thread may re-enter and call us again.
    const auto ids = std::move(_ids);
    _ids.clear();
    for (const auto id : ids) _manager.unsubscribe(id);
}

} // namespace TK4CPP::Logging
