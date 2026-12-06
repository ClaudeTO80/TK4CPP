/**
 * @file ThreadPoolConfig.h
 * @brief Tunable parameters of a ThreadPool.
 * @details
 * ThreadPoolConfig is a plain aggregate. Set the fields you need, or start from one of the three factory
 * functions. The ThreadPool constructor copies it and sanitises the copy (see below). The original object
 * is not changed.
 */
#pragma once

#include "Types.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <thread>

/**
 * @brief Namespace of the ThreadPool module (see the module overview in ThreadPool.h).
 */
namespace TK4CPP::TP {

/**
 * @brief Configuration passed to the ThreadPool constructor.
 * @details
 * Defaults: minThreads 2, maxThreads 8, maxQueueSize 0 (unbounded), overflowPolicy Reject,
 * name "ThreadPool", idleTimeout 60 s.
 *
 * Sanitising: the pool stores a copy in which maxThreads is raised to at least minThreads and to at least 1.
 * ThreadPool::config() returns that copy, so a value below the minimum is reported in its corrected form.
 * minThreads may be 0. Then no worker is created by start(); submit() creates workers on demand, and
 * every idle worker is eligible for retirement after idleTimeout.
 *
 * @par Example
 * @code
 * ThreadPoolConfig c;
 * c.minThreads   = 2;
 * c.maxThreads   = 16;
 * c.maxQueueSize = 1000;
 * c.overflowPolicy = OverflowPolicy::Block;
 * c.idleTimeout  = std::chrono::seconds{ 30 };
 * ThreadPool pool(c);
 * @endcode
 * @sa ThreadPool::config(), ThreadPool::ThreadPool()
 */
struct ThreadPoolConfig {
    std::size_t minThreads    = 2;    ///< Workers started by start() and never retired.
    std::size_t maxThreads    = 8;    ///< Upper bound for dynamic scaling (raised to minThreads if lower; at least 1).
    std::size_t maxQueueSize  = 0;    ///< Queue capacity, 0 = unbounded.
    OverflowPolicy overflowPolicy = OverflowPolicy::Reject;  ///< Behaviour when the bounded queue is full.
    std::string name = "ThreadPool";  ///< Prefix of the OS thread names ("name-<id>").

    /// A worker above minThreads retires after being idle for this long. Zero means workers never retire.
    /// Stored in seconds, so the value is an integral number of seconds.
    std::chrono::seconds idleTimeout{ 60 };

    /**
     * @brief Returns the default configuration (the values in the struct's member initialisers).
     * @return A value-initialised ThreadPoolConfig.
     */
    static ThreadPoolConfig defaults() { return {}; }

    /**
     * @brief Configuration with one worker per hardware thread and no dynamic scaling.
     * @details minThreads = maxThreads = \f$ \max(1,\ h) \f$, where \f$ h \f$ is std::thread::hardware_concurrency().
     *          A return value of 0 from the standard library is treated as 1 by the max. Other fields are defaults.
     * @return The configuration.
     */
    static ThreadPoolConfig cpuBound() {
        ThreadPoolConfig c;
        c.minThreads = std::max<std::size_t>(1, std::thread::hardware_concurrency());
        c.maxThreads = c.minThreads;
        return c;
    }

    /**
     * @brief Configuration with few workers at rest and up to four per hardware thread under load.
     * @details minThreads = 4 and maxThreads = \f$ \max(4,\ 4h) \f$, where \f$ h \f$ is
     *          std::thread::hardware_concurrency(). The workers scale up on demand (see ThreadPool::ensureCapacity()).
     *          Other fields are defaults.
     * @return The configuration.
     */
    static ThreadPoolConfig ioBound() {
        ThreadPoolConfig c;
        c.minThreads = 4;
        c.maxThreads = std::max<std::size_t>(c.minThreads, 4u * std::thread::hardware_concurrency());
        return c;
    }
};

} // namespace TK4CPP::TP
