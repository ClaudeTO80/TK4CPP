/**
 * @file System.h
 * @brief Queries about the machine the process is running on.
 * @details System is a static-only class. Each query reads the operating system at the moment of the call and keeps
 *          no cache, so the values reflect the state of the machine at that instant. The platform headers
 *          (<tt>windows.h</tt>, <tt>sys/sysctl.h</tt>, ...) are included only by the implementation file.
 * @since 0.1.0
 */

#pragma once

#include "TK4CPP/Utility/Export.h"

namespace TK4CPP
{
	namespace Utility
	{
		/**
		 * @class System
		 * @brief Provides system utility functions.
		 * @details The class has no data members and no constructor use is intended. Every member is static and
		 *          reentrant: the queries share no state, so they may be called from any number of threads at once.
		 *          None of them throws; a query that cannot get an answer returns the documented fallback value.
		 *
		 * @note The platform headers (<tt>windows.h</tt>, <tt>sys/sysinfo.h</tt>, ...) are
		 *       deliberately kept out of this header and only included by the implementation.
		 */
		class TK4CPP_UTILITY_EXPORT System
		{
		public:
			/**
			 * @brief Gets the amount of memory that is available for new allocations.
			 *
			 * On Linux this is <tt>MemAvailable</tt> from <tt>/proc/meminfo</tt> (falling back to
			 * <tt>MemFree</tt> on very old kernels), on Windows <tt>ullAvailPhys</tt>, on macOS the
			 * free + inactive pages.
			 *
			 * @details
			 * Formulas by platform, with \f$ n_{\text{kB}} \f$ the kB value read from the file and \f$ P \f$ the page size:
			 * \f[
			 *   M_{\text{Linux}} = 1024 \cdot n_{\text{kB}}, \qquad
			 *   M_{\text{macOS}} = (n_{\text{free}} + n_{\text{inactive}}) \cdot P.
			 * \f]
			 * @par Algorithm (Linux)
			 *      1. Open /proc/meminfo and read the line that starts with "MemAvailable:".
			 *      2. Parse the number that follows; it is given in kB.
			 *      3. If the key is missing or reports 0, repeat with "MemFree:".
			 *      4. Return the value multiplied by 1024. A missing file or key yields 0.
			 * @par Algorithm (Windows, macOS)
			 *      Windows: GlobalMemoryStatusEx() and its ullAvailPhys field. macOS: host_statistics64() for the free
			 *      and inactive page counts, multiplied by host_page_size(). A failed call returns 0.
			 * @par Complexity
			 *      One read of a small kernel file on Linux; a constant number of system calls elsewhere.
			 * @note The value is the host-wide figure. Memory limits imposed by a container or cgroup are not considered.
			 * @return The amount of available memory in bytes, or 0 if it cannot be determined.
			 */
			static unsigned long long freeMemory();

			/**
			 * @brief Gets the number of physical CPU cores available on the system.
			 *
			 * @details
			 * On Linux the cores are the distinct (physical id, core id) pairs listed in <tt>/proc/cpuinfo</tt>, the
			 * same count <tt>lscpu</tt> reports. Hardware threads that share a core count once. On Windows the cores
			 * are the entries of GetLogicalProcessorInformationEx(RelationProcessorCore). On macOS the value is the
			 * <tt>hw.physicalcpu</tt> sysctl.
			 * @par Algorithm (Linux)
			 *      1. Open /proc/cpuinfo and read it line by line.
			 *      2. On a "physical id" line remember the socket number.
			 *      3. On a "core id" line insert the pair (socket, core) into a set.
			 *      4. Return the set size, or logicalCores() if the set is empty (for example on ARM, where these
			 *         fields are absent).
			 * @par Complexity
			 *      O(L) in the size of /proc/cpuinfo, with O(C log C) for the set of C cores.
			 * @note The Linux count is based on the file contents, so CPUs that are offline and not listed are not counted.
			 * @return The number of physical CPU cores, or the number of logical cores if the physical count cannot be determined.
			 */
			static unsigned int physicalCores();

			/**
			 * @brief Gets the number of logical CPU cores available on the system.
			 *
			 * @details Returns std::thread::hardware_concurrency(), with 1 as the fallback when the library reports 0
			 *          (the value is then unknown). The number counts hardware threads, so it is at least as large as
			 *          physicalCores() on hosts with simultaneous multithreading.
			 * @par Complexity
			 *      O(1) plus the cost of the library call.
			 * @return The number of logical CPU cores (hardware threads). Always at least 1.
			 */
			static unsigned int logicalCores();
		};
	}
}
