/**
 * @file FileStat.hpp
 * @brief Single-call metadata probe for one filesystem entry, including the creation time.
 * @details probeFile() is the cheap, non-throwing alternative to several std::filesystem calls. It inspects the
 *          entry itself (symbolic links are not followed) and fills a FileStat. FolderHandler::find() and the
 *          metadata filters of FolderFilter use it, so a single lstat() serves the type, size and modification
 *          checks of one entry.
 * @since 0.1.0
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <limits>

#include "TK4CPP/Utility/Export.h"

namespace TK4CPP::Utility
{
    /**
     * @brief Kind of filesystem entry; symbolic links are never followed by probeFile().
     * @details The enumerators have the following meaning:
     *          - Regular: a regular file. FileStat::size and FileStat::modified are filled.
     *          - Directory: a directory (not a link to one). FileStat::modified is filled, size stays 0.
     *          - Symlink: a symbolic link, reported as the link itself. No size or time is filled.
     *          - Other: anything else (FIFO, socket, device) or an entry the platform does not classify.
     */
    enum class FileType : std::uint8_t { Regular, Directory, Symlink, Other };

    /**
     * @brief Marker stored in FileStat::modified / FileStat::created when the timestamp is unknown.
     * @details The value is std::numeric_limits<std::int64_t>::min(), which is far outside the range of real
     *          timestamps. Compare with == against this constant; it is never a valid Unix time.
     */
    inline constexpr std::int64_t kNoTimestamp = std::numeric_limits<std::int64_t>::min();

    /**
     * @brief Metadata of one entry (the entry itself, not the target of a symlink).
     * @details Default-constructed values describe an entry that was not examined: type Other, size 0, both
     *          timestamps kNoTimestamp, device 0 and ok false. A successful probe sets ok to true; the fields
     *          that the probe did not fill keep the defaults above. Trivially copyable.
     * @invariant type == FileType::Regular implies size is the logical byte size reported by the kernel.
     * @see probeFile()
     */
    struct FileStat
    {
        /// Kind of the entry (see FileType). Symbolic links are reported as FileType::Symlink, never as their target.
        FileType type{FileType::Other};       ///< Kind of entry.
        /// Logical size in bytes. Filled for regular files only; 0 for every other type.
        std::uintmax_t size{0};               ///< Logical size in bytes (regular files only).
        /// Modification time in seconds since the Unix epoch (floor of the kernel value). Set for regular files and
        /// directories; kNoTimestamp for links, other entries and failed probes.
        std::int64_t modified{kNoTimestamp};  ///< Modification time, seconds since the Unix epoch.
        /// Creation (birth) time in seconds since the Unix epoch. Filled only when probeFile() was asked for it and
        /// the platform and filesystem record it; kNoTimestamp otherwise.
        std::int64_t created{kNoTimestamp};   ///< Creation (birth) time; only filled on request and where supported.
        /// Filesystem identifier of the entry (st_dev on POSIX). 0 when the platform does not provide one.
        std::uint64_t device{0};              ///< Filesystem id (POSIX only, 0 elsewhere).
        /// True if the entry was examined successfully. False means every other field is a default value.
        bool ok{false};                       ///< False if the entry could not be examined.
    };

    /**
     * @brief Read the metadata of @p path without following symbolic links.
     * @details On POSIX one lstat() yields type, size, mtime and device. The creation time costs one more
     *          statx(STATX_BTIME) call on Linux (the inode change time <tt>st_ctime</tt> is <em>not</em> the creation
     *          time there) and comes from <tt>st_birthtime</tt> on macOS; it stays kNoTimestamp where the platform
     *          or the filesystem does not record it, and on Windows (not implemented).
     *
     *          Windows and other non-POSIX platforms use std::filesystem::symlink_status() and
     *          last_write_time(). Their creation time stays kNoTimestamp, and device stays 0.
     * @par Algorithm
     *      1. Call lstat(@p path). On failure return the default FileStat (ok == false).
     *      2. Set ok = true and device = st_dev.
     *      3. Classify the mode: symbolic link gives Symlink (no further fields); directory gives Directory with
     *         modified = st_mtime; regular file gives Regular with size = st_size and modified = st_mtime; any
     *         other mode keeps type Other.
     *      4. If @p withCreation is set and the entry is a regular file or directory, read the birth time:
     *         st_birthtimespec on macOS, or statx(AT_SYMLINK_NOFOLLOW, STATX_BTIME) on Linux when the headers
     *         define STATX_BTIME. A missing STATX_BTIME in the result leaves created = kNoTimestamp.
     *      5. Return the result. No exception is thrown.
     * @par Complexity
     *      One lstat() system call, plus one statx() call when @p withCreation is set and the entry is a regular
     *      file or directory.
     * @note The Linux birth-time path is compiled only when <tt>STATX_BTIME</tt> is defined by the C library headers
     *       (glibc 2.28 and later). Otherwise created is always kNoTimestamp.
     * @note Symbolic links never get a timestamp or size, even when @p withCreation is set.
     * @param path         Entry to examine.
     * @param withCreation Also fetch FileStat::created.
     * @return The metadata; FileStat::ok is false if the entry cannot be examined. Never throws.
     * @see TK4CPP::Utility::FolderFilter
     */
    [[nodiscard]] TK4CPP_UTILITY_EXPORT FileStat probeFile(std::filesystem::path const& path,
                                                           bool withCreation = false) noexcept;
} // namespace TK4CPP::Utility
