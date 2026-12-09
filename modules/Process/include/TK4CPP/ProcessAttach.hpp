/**
 * @file ProcessAttach.hpp
 * @brief Read-only probe that tells whether a process identity is still alive and still the same process.
 *
 * @details This helper lives outside Process on purpose: Process is a launcher that owns its child.
 * The probe takes a ProcessIdentity, typically one saved from Process::identity(), and answers without
 * changing anything: it does not signal the process and does not wait for it. A process that is not a
 * child of the caller keeps no exit status, so the probe cannot report one.
 *
 * @par Platform support
 * - Linux: reads @c /proc/<pid>/stat. A zombie counts as Gone.
 * - Windows: opens the process with @c PROCESS_QUERY_LIMITED_INFORMATION and compares its creation time.
 * - Other POSIX: always AttachState::Unknown.
 */
#ifndef TK4CPP_PROCESS_ATTACH_HPP
#define TK4CPP_PROCESS_ATTACH_HPP

#include "TK4CPP/Process.hpp"

namespace TK4CPP::Process {

/**
 * @brief Result of probe_identity().
 */
enum class AttachState {
    Alive,   ///< The process exists and is the one that the identity describes.
    Gone,    ///< No such process: it has exited and been reaped, or it is a zombie that already exited.
    Reused,  ///< The PID belongs to a different process: the start time does not match.
    Unknown  ///< Undetermined: missing permission, a read error, or a platform without identity support.
};

/**
 * @brief Checks an identity without signalling or waiting for the process.
 * @param id Identity to check, typically from Process::identity().
 * @return The state of the process that the identity names. Never blocks.
 * @note A PID reused by a new process within the same boot is detected by the start time, so the
 *       result is Reused, not Alive.
 */
TK4CPP_PROCESS_API AttachState probe_identity(const ProcessIdentity& id);

} // namespace TK4CPP::Process

#endif // TK4CPP_PROCESS_ATTACH_HPP
