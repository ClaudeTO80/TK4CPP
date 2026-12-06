/**
 * @file Signal.cpp
 * @brief Definition of the thread-local list of slots currently running on this thread.
 * @details Kept out of the header so that all shared objects share one instance of the thread-local variable.
 */
#include "TK4CPP/ThreadPool/Signal.h"

/**
 * @brief Implementation details of the signal primitive, defined in the library.
 */
namespace TK4CPP::TP::detail {

/**
 * @brief Returns the calling thread's list of slots whose handlers are running.
 * @details The function-local thread_local vector is constructed on first use on each thread.
 * @return Reference to the thread-local vector.
 */
std::vector<const void*>& activeSlotsOnThisThread() {
    thread_local std::vector<const void*> active;
    return active;
}

} // namespace TK4CPP::TP::detail
