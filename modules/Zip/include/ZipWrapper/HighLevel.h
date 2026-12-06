// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Claudio

/**
 * @file HighLevel.h
 * @brief High-level, task-oriented API on top of Zip.h.
 * @details
 * Where Zip.h mirrors libzip (archives, entries, sources), this header offers
 * the operations applications actually need, each as a single call:
 *
 * - archiveDirectory() and archiveFiles(): recursive archiving with
 * include and exclude patterns, deterministic order, a compression policy,
 * optional password protection, progress and cancel, and a post-write check.
 * - listEntries(), listFiles(), summarize() and formatListing(): file lists.
 * - readBytes() and readText(): read one member, decrypting it transparently.
 * - extractArchive(): filtered, safe extraction with a per-entry report.
 * - verifyArchive(): streaming integrity check.
 * - changeProtection(): add, change or remove the password of an archive.
 *
 * Layering: every function here is implemented with the core classes of Zip.h
 * (Archive, Entry, File, Source) and with the private helpers of
 * src/HighLevelDetail.h. Nothing here calls libzip directly except through
 * those classes.
 *
 * @section hl_password Transparent password handling
 *
 * Pass the password once, in the options. Write functions encrypt with it;
 * read functions use it only for entries that are actually encrypted, so the
 * same code path works for plain and protected archives. Reading an
 * encrypted entry without a password fails with ZIP_ER_NOPASSWD instead of
 * returning garbage.
 *
 * @section hl_security Security notes (read these)
 *
 * - Only WinZip AES (128, 192 and 256 bit) is offered. Traditional PKWARE
 * ("ZipCrypto") is deliberately not exposed: it is known to be weak.
 * - If the requested AES method is not available in the libzip build, the
 * call fails with ZIP_ER_ENCRNOTSUPP **before** anything is written. It
 * never silently falls back to a weaker method or to no encryption.
 * - ZIP encryption protects the *contents* only. File names, sizes,
 * timestamps and the number of entries stay visible to anyone holding the
 * archive, and the archive structure is not authenticated. If names are
 * sensitive, put everything in one inner archive or use a different
 * container format.
 * - Passwords live in ordinary heap memory (yours, ours and libzip's) and
 * are not wiped after use. Prefer passwordFromEnv() or a secret store over
 * command-line arguments, which other users can see.
 * - Extraction never disables the path-traversal and symlink protection of
 * Entry::extract(); there is no option to do so at this level.
 * - An empty or missing password means "no encryption", not an error. Check
 * the password source before archiving sensitive data.
 *
 * @section hl_patterns Patterns
 *
 * Patterns are used by PathFilter and use slash-separated, archive-style paths
 * relative to the archived (or extracted) root. See @ref patterns for the exact
 * rules and examples.
 *
 * - A star matches any run of characters inside one path component, a question
 * mark one character, and a double star any number of whole components,
 * including none.
 * - A pattern without a slash matches a single component: for exclude any
 * component of the path (so node_modules excludes the whole subtree, like
 * .gitignore); for include the file name (so a pattern for C++ sources finds
 * them at any depth).
 * - A pattern with a slash is matched against the whole relative path. For
 * exclude it also matches every directory prefix, so build followed by cache
 * excludes everything below it.
 * - A leading "./" or "/" and a trailing "/" are ignored. Matching is
 * case-sensitive.
 * - When include is non-empty only matching *files* are selected, and
 * directory entries are not written (parent directories are implied by the
 * file names and re-created on extraction).
 *
 * @par License
 * Released under the MIT License; see the `LICENSE` file at the root of the repository.
 */

#pragma once

#include <ZipWrapper/Zip.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

ZIPWRAPPER_DISABLE_DLL_WARNINGS_BEGIN

namespace Zip {

// ---------------------------------------------------------------------------
// Pattern matching
// ---------------------------------------------------------------------------

/// @brief Include and exclude selection shared by archiving, listing and extraction.
/// @ingroup zip_hl_filters
/// @details
/// Patterns are matched against slash-separated paths relative to the archived
/// (or extracted) root. See @ref patterns for the exact rules with examples.
///
/// @code
/// Zip::PathFilter f;
/// f.exclude = {".git", "node_modules", "*.tmp"};
/// f.include = {"src/**/*.cpp"};   // any file below src that ends in .cpp
/// bool take = f.accepts("src/util/helper.cpp", false);   // true
/// @endcode
/// @sa excludes(), includes(), accepts()
struct ZIPWRAPPER_API PathFilter {
    /// Only files matching one of these are selected. Empty means every file is
    /// selected. Directories never match a non-empty list (see includes()).
    std::vector<std::string> include;
    /// Paths matching one of these are dropped, with their whole subtree.
    std::vector<std::string> exclude;

    ///
    /// @brief Test whether a path (or one of its parent directories) is excluded.
    /// @param[in] relPath Path relative to the root, '/' separated.
    /// @return `true` if any `exclude` pattern matches.
    /// @par Algorithm
    /// -# For each pattern in `exclude`, call the exclude-semantics matcher.
    /// -# Return `true` at the first match.
    ///
    [[nodiscard]] bool excludes(std::string_view relPath) const;

    ///
    /// @brief Test whether an entry passes the `include` list.
    /// @param[in] relPath     Path relative to the root, '/' separated.
    /// @param[in] isDirectory Whether the path is a directory entry.
    /// @return `true` if `include` is empty, or if the path is a file matching one
    ///         of the patterns. Directories never match a non-empty `include` list.
    /// @par Algorithm
    /// -# If `include` is empty, return `true`.
    /// -# If the path is a directory, return `false`.
    /// -# Otherwise return `true` at the first pattern that matches (include-semantics matcher).
    ///
    [[nodiscard]] bool includes(std::string_view relPath, bool isDirectory) const;

    ///
    /// @brief Combine excludes() and includes().
    /// @param[in] relPath     Path relative to the root, '/' separated.
    /// @param[in] isDirectory Whether the path is a directory entry.
    /// @return `true` if the entry is not excluded and passes the include list.
    /// @note `exclude` always wins: an entry that is excluded is rejected even when it
    ///       matches `include`.
    ///
    [[nodiscard]] bool accepts(std::string_view relPath, bool isDirectory) const;
};

// ---------------------------------------------------------------------------
// Listing
// ---------------------------------------------------------------------------

/// @brief Metadata of one archive member, detached from the Archive.
/// @ingroup zip_hl_list
/// @details Copies of the values; keeping EntryInfo values after the archive is
/// closed is safe.
struct EntryInfo {
    std::string name;  ///< Entry name: UTF-8, '/' separated; directories end with '/'.
    std::uint64_t size{};  ///< Uncompressed size in bytes.
    std::uint64_t packedSize{};  ///< Stored size in bytes (includes the AES overhead when encrypted).
    std::int64_t modified{};  ///< Modification time, Unix seconds.
    std::uint32_t crc{};  ///< CRC-32 of the data; 0 for AES (AE-2) entries.
    std::uint16_t method{};  ///< The `ZIP_CM_*` compression method.
    std::uint16_t encryption{};  ///< The `ZIP_EM_*` encryption method.
    bool directory{};  ///< `true` for a directory entry.
    bool encrypted{};  ///< `true` if the entry needs a password to be read.
};

/// @brief Selection for listEntries().
/// @ingroup zip_hl_list
struct ListOptions {
    PathFilter filter;  ///< Which entries to list.
    bool filesOnly = false;  ///< Skip directory entries.
};

/// @brief Totals for a list of entries, from summarize().
/// @ingroup zip_hl_list
struct ArchiveSummary {
    std::size_t entries = 0;  ///< Number of entries, files and directories.
    std::size_t files = 0;  ///< Number of file entries.
    std::size_t directories = 0;  ///< Number of directory entries.
    std::size_t encryptedEntries = 0;  ///< Number of entries that need a password.
    std::uint64_t totalSize = 0;  ///< Sum of the uncompressed sizes in bytes.
    std::uint64_t packedSize = 0;  ///< Sum of the stored sizes in bytes.

    ///
    /// @brief Whether at least one entry needs a password to be read.
    /// @return `true` if encryptedEntries is greater than zero.
    ///
    [[nodiscard]] bool needsPassword() const noexcept { return encryptedEntries > 0; }
};

/// @brief List the members of an open archive.
/// @ingroup zip_hl_list
/// @details Never needs a password: names, sizes and the encryption flag are readable
/// without it. The archive is only read.
/// @param[in,out] archive The archive to list.
/// @param[in]     options Which entries to include.
/// @return The matching entries, in archive order.
/// @throws Exception if the archive is closed.
/// @par Algorithm
/// -# For each entry, read its stat().
/// -# Skip directories when `filesOnly` is set.
/// -# Skip entries rejected by `filter.accepts(name, directory)`.
/// -# Copy the metadata into an EntryInfo; `encrypted` is set when the entry's
/// encryption method is not `ZIP_EM_NONE`.
/// @par Complexity
/// \f$ O(n) \f$ for \f$ n \f$ entries, plus the cost of the pattern matching.
[[nodiscard]] ZIPWRAPPER_API std::vector<EntryInfo> listEntries(
    Archive& archive, const ListOptions& options = {});

/// @brief List the members of the archive at a path.
/// @ingroup zip_hl_list
/// @param[in] path    Archive file.
/// @param[in] options Which entries to include.
/// @return The matching entries, in archive order.
/// @throws Exception if the archive cannot be opened (`ZIP_ER_NOENT`, `ZIP_ER_NOZIP`, ...).
/// @details The archive is opened read-only and the overload above is used.
[[nodiscard]] ZIPWRAPPER_API std::vector<EntryInfo> listEntries(
    const std::filesystem::path& path, const ListOptions& options = {});

/// @brief Shortcut for listing files only, optionally matching one pattern.
/// @ingroup zip_hl_list
/// @details Equivalent to listEntries() with `filesOnly` set and, when
/// @p includePattern is not empty, an include list holding only that pattern.
/// @param[in] path           Archive file.
/// @param[in] includePattern Include pattern (see @ref patterns); empty for all files.
/// @return The matching file entries, in archive order.
/// @throws Exception if the archive cannot be opened.
[[nodiscard]] ZIPWRAPPER_API std::vector<EntryInfo> listFiles(
    const std::filesystem::path& path, std::string_view includePattern = {});

/// @brief Compute totals for a list of entries.
/// @ingroup zip_hl_list
/// @param[in] entries Entries from listEntries().
/// @return The counts and size totals.
/// @details Directories count as entries and as directories, with their sizes
/// (normally zero). The counts satisfy
/// \f[ \mathrm{entries} = \mathrm{files} + \mathrm{directories} \f]
/// and the totals are sums over the entries:
/// \f[ \mathrm{totalSize} = \sum_i s_i, \qquad \mathrm{packedSize} = \sum_i p_i \f]
/// where \f$ s_i \f$ and \f$ p_i \f$ are the uncompressed and stored sizes of entry \f$ i \f$.
/// @par Complexity
/// \f$ O(n) \f$.
[[nodiscard]] ZIPWRAPPER_API ArchiveSummary summarize(std::span<const EntryInfo> entries);

/// @brief Compute totals for the archive at a path.
/// @ingroup zip_hl_list
/// @param[in] path Archive file.
/// @return The counts and size totals.
/// @throws Exception if the archive cannot be opened.
/// @details Equivalent to listEntries(path) followed by summarize().
[[nodiscard]] ZIPWRAPPER_API ArchiveSummary summarize(const std::filesystem::path& path);

/// @brief Render entries as an `unzip -l` style table.
/// @ingroup zip_hl_list
/// @details
/// Columns: size, packed size, space saved, method, modification time, name.
/// Encrypted entries are marked with ` *` after the name. A totals line follows the table.
/// The modification time is printed in UTC, in the form `YYYY-MM-DD HH:MM`.
/// The method is shown as store, deflate, bzip2, lzma, zstd or other.
/// The space saved, printed as a percentage with no decimals, is
/// \f[ \mathrm{saved} = 100\left(1 - \frac{p}{s}\right) \f]
/// when \f$ s > 0 \f$, where \f$ s \f$ is the uncompressed size and \f$ p \f$ the packed
/// size, and \f$ 0 \f$ when \f$ s = 0 \f$. It is negative when an entry is stored larger
/// than it is, for example because of encryption overhead.
/// @param[in] entries Entries from listEntries().
/// @return The formatted table, ending with a newline.
/// @par Complexity
/// \f$ O(n) \f$ for \f$ n \f$ entries.
[[nodiscard]] ZIPWRAPPER_API std::string formatListing(std::span<const EntryInfo> entries);

// ---------------------------------------------------------------------------
// Reading one member
// ---------------------------------------------------------------------------

/// @brief Read one member into memory, decrypting it transparently.
/// @ingroup zip_hl_read
/// @details The password is used only if the entry is encrypted, so the same call
/// works on plain and protected archives.
/// @param[in,out] archive  An open archive.
/// @param[in]     name     Entry name.
/// @param[in]     password Password for encrypted entries; may be left unset.
/// @return The uncompressed bytes.
/// @throws Exception `ZIP_ER_NOENT` if there is no such entry,
/// `ZIP_ER_NOPASSWD` if it is encrypted and no password was given,
/// `ZIP_ER_WRONGPASSWD` for a wrong password, or a read / CRC /
/// authentication error.
/// @par Algorithm
/// -# Look up the entry by name (`ZIP_ER_NOENT` if absent).
/// -# Open it with the password only if it is encrypted (see detail::openTransparent()).
/// -# Read all bytes into memory.
/// -# Close the file, which reports CRC and authentication failures.
/// @par Complexity
/// Memory \f$ O(N) \f$ for \f$ N \f$ uncompressed bytes.
[[nodiscard]] ZIPWRAPPER_API std::vector<std::byte> readBytes(
    Archive& archive, std::string_view name,
    const std::optional<std::string>& password = std::nullopt);

/// @brief Read one member of the archive at a path into memory.
/// @ingroup zip_hl_read
/// @param[in] path     Archive file.
/// @param[in] name     Entry name.
/// @param[in] password Password for encrypted entries; may be left unset.
/// @return The uncompressed bytes.
/// @throws Exception as the overload taking an open archive, or if the archive cannot be opened.
[[nodiscard]] ZIPWRAPPER_API std::vector<std::byte> readBytes(
    const std::filesystem::path& path, std::string_view name,
    const std::optional<std::string>& password = std::nullopt);

/// @brief Read one member as text.
/// @ingroup zip_hl_read
/// @details The bytes are returned as they are; no character-set conversion is done,
/// and a byte-order mark is not removed.
/// @param[in] path     Archive file.
/// @param[in] name     Entry name.
/// @param[in] password Password for encrypted entries; may be left unset.
/// @return The member contents.
/// @throws Exception as readBytes().
[[nodiscard]] ZIPWRAPPER_API std::string readText(
    const std::filesystem::path& path, std::string_view name,
    const std::optional<std::string>& password = std::nullopt);

// ---------------------------------------------------------------------------
// Verification
// ---------------------------------------------------------------------------

/// @brief Result of verifyArchive().
/// @ingroup zip_hl_verify
struct VerifyReport {
    std::size_t checked = 0;  ///< Entries verified successfully.
    std::size_t skipped = 0;  ///< Encrypted entries that were not checked because no password was given.
    std::vector<std::string> problems;  ///< "name: reason" for every entry that failed.

    ///
    /// @brief Whether nothing is wrong.
    /// @return `true` if problems is empty. Check skipped to know what was not covered.
    ///
    [[nodiscard]] bool ok() const noexcept { return problems.empty(); }
};

/// @brief Stream every member and compare size and CRC-32 with the archive.
/// @ingroup zip_hl_verify
/// @details
/// WinZip AES (AE-2) entries store no CRC; their integrity is guaranteed by an
/// authentication code that libzip checks while reading, so for those only the
/// size is compared. Encrypted entries are skipped, and counted in
/// VerifyReport::skipped, when no password is given; they are never reported as
/// verified. Directory entries are not counted.
///
/// A failure of one entry is recorded in VerifyReport::problems and the walk
/// goes on. Errors found while reading an entry's metadata are not recorded there
/// and propagate as Exception.
///
/// @param[in,out] archive  An open archive.
/// @param[in]     password Password for encrypted entries; may be left unset.
/// @return The report; per-entry failures are collected, not thrown.
/// @throws Exception if the archive is closed, or if the metadata of an entry cannot be read.
/// @par Algorithm
/// -# For each entry, read its stat(). Directories are ignored.
/// -# An encrypted entry with no password is counted in `skipped`.
/// -# Otherwise open the entry (with the password when it is encrypted) and read it
/// to the end through a CRC-32 accumulator, in 64 KiB chunks.
/// -# Close the file, which reports CRC and authentication failures.
/// -# If the byte count differs from Stat::size, record "name: size mismatch".
/// -# Else, for a non-AES entry whose CRC differs from Stat::crc, record "name: CRC mismatch".
/// -# Else count the entry in `checked`.
/// -# Any Exception during open, read or close is recorded as "name: message".
/// @par Complexity
/// Time \f$ O(B) \f$ for \f$ B \f$ uncompressed bytes in total; memory 64 KiB.
[[nodiscard]] ZIPWRAPPER_API VerifyReport verifyArchive(
    Archive& archive, const std::optional<std::string>& password = std::nullopt);

/// @brief Verify the archive at a path.
/// @ingroup zip_hl_verify
/// @param[in] path     Archive file.
/// @param[in] password Password for encrypted entries; may be left unset.
/// @return The report.
/// @throws Exception if the archive cannot be opened.
[[nodiscard]] ZIPWRAPPER_API VerifyReport verifyArchive(
    const std::filesystem::path& path,
    const std::optional<std::string>& password = std::nullopt);

// ---------------------------------------------------------------------------
// Archiving
// ---------------------------------------------------------------------------

/// @brief Settings for archiveDirectory() and archiveFiles().
/// @ingroup zip_hl_archive
/// @details
/// The defaults archive everything below the directory, compress with Deflate
/// level 6, store already-compressed formats, add no password and refuse to
/// overwrite an existing output.
struct ArchiveOptions {
    /// Which files and directories to archive (see PathFilter).
    PathFilter filter;
    /// Prepended to every entry name, for example "project/". A '/' is added if it is
    /// missing, and leading '/' characters are removed. The prefix is not checked for
    /// ".." components.
    std::string prefix;

    /// If set, files are encrypted with this password (see @ref hl_security). An empty
    /// string is rejected with `ZIP_ER_INVAL`; an unset value means no encryption.
    std::optional<std::string> password;
    /// AES128, AES192 or AES256. When a password is set, any other value is rejected
/// with `ZIP_ER_INVAL`. Without a password the value is not used.
    Encryption encryption = Encryption::AES256;
    /// Encrypt only files matching these patterns, using the include rules of
    /// PathFilter (file name, or whole path when the pattern has '/'). Empty means
    /// every file. Only matters when a password is set.
    std::vector<std::string> encryptOnly;

    /// Preferred method. Falls back to Deflate, with a warning in
    /// ArchiveReport::warnings, if this libzip build lacks it. (Unlike encryption,
    /// this fallback is harmless.)
    Compression compression = Compression::Deflate;
    /// 0 means the method's default; 1 is fastest and 9 is smallest. Values above 9
    /// are rejected with `ZIP_ER_INVAL`. Applied to every non-stored file.
    unsigned level = 6;
    /// Extensions stored without compression (already-compressed formats). The file
    /// extension is lower-cased before the comparison, so every entry in this list must
    /// be lower-case and include the leading dot. Upper-case entries never match.
    std::vector<std::string> storeExtensions{
        ".zip", ".jpg", ".jpeg", ".png", ".gif", ".webp", ".mp3", ".mp4",
        ".mkv", ".gz", ".xz", ".zst", ".7z", ".rar"};

    /// Replace an existing output file. Default: refuse with `ZIP_ER_EXISTS`, never
    /// destroy silently.
    bool overwriteOutput = false;
    /// Re-read the finished archive and check every entry (this costs one more
    /// read of the archive). The archive is written to "<output>.partial" and
    /// moved into place only if the check passes; otherwise ZIP_ER_CRC is
    /// thrown and an existing output is left untouched.
    bool verifyAfterWrite = false;
    /// Called during the final write with the completed fraction in [0, 1];
    /// return false to cancel (ZIP_ER_CANCELLED, output left untouched).
    std::function<bool(double)> progress;
};

/// @brief What archiveDirectory() or archiveFiles() did.
/// @ingroup zip_hl_archive
struct ArchiveReport {
    std::size_t files = 0;  ///< Number of files added.
    std::size_t directories = 0;  ///< Number of directory entries added.
    std::size_t encrypted = 0;  ///< Number of files that were encrypted.
    std::uint64_t inputBytes = 0;  ///< Total size of the files added, in bytes.
    std::uint64_t archiveBytes = 0;  ///< Size of the finished archive, in bytes.
    /// "name: reason" for things left out that the caller might not expect
    /// (symlinks, special files). Entries removed by the filter are not listed.
    std::vector<std::string> skipped;
    /// Notices, for example that a requested compression method was unavailable
    /// and Deflate was used.
    std::vector<std::string> warnings;  ///< Notices, for example that a requested compression method was unavailable and Deflate was used.
};

/// @brief Archive a directory tree recursively.
/// @ingroup zip_hl_archive
/// @details
/// Entry names are relative to @p directory. Symbolic links and special files
/// are skipped and listed in ArchiveReport::skipped. The output file is never
/// archived into itself, even when it lives inside @p directory. If the
/// operation fails or is cancelled, an existing @p output is left untouched
/// (libzip writes to a temporary file and renames it at the end).
///
/// The output's parent directory is created if it is missing. Unreadable
/// subdirectories are skipped without a record in ArchiveReport::skipped.
/// @warning Subdirectories that cannot be read are left out silently. Check the
/// result against the source tree if completeness matters.
///
/// @param[in] directory Directory to archive.
/// @param[in] output    Archive file to write.
/// @param[in] options   Filters, compression, protection, progress.
/// @return A report of what was archived.
/// @throws Exception `ZIP_ER_NOENT` / `ZIP_ER_INVAL` for a missing or
/// non-directory @p directory; `ZIP_ER_EXISTS` if @p output exists and
/// ArchiveOptions::overwriteOutput is `false`; `ZIP_ER_ENCRNOTSUPP` or
/// `ZIP_ER_INVAL` for unusable password settings, or `ZIP_ER_INVAL` for a
/// level above 9 (all checked before anything is written);
/// `ZIP_ER_CANCELLED` if the progress callback returned `false`;
/// `ZIP_ER_CRC` if ArchiveOptions::verifyAfterWrite found a problem; or any
/// error from closing the archive.
/// @par Algorithm
/// -# Check that @p directory exists (`ZIP_ER_NOENT`) and is a directory (`ZIP_ER_INVAL`).
/// -# Validate the protection settings (validateProtection()).
/// -# Walk the tree with detail::collectTree(), using @p directory as the base.
/// -# Write the archive with detail::writeArchive(): ordering, output checks,
/// compression fallback, verified or direct write, commit, rename.
/// @par Complexity
/// Time \f$ O(e + B) \f$ for \f$ e \f$ directory entries and \f$ B \f$ input bytes, plus
/// the compression cost. Memory is \f$ O(e) \f$ for the item list.
ZIPWRAPPER_API ArchiveReport archiveDirectory(const std::filesystem::path& directory,
                                      const std::filesystem::path& output,
                                      const ArchiveOptions& options = {});

/// @brief Archive an explicit list of files and/or directories.
/// @ingroup zip_hl_archive
/// @details
/// Directories are archived recursively. Entry names are relative to
/// @p base, so every path must lie below it. Duplicates are added once, by entry name.
/// Mixing absolute and relative forms of @p base and a path can silently drop
/// that path without an error.
/// @warning Use the same form (absolute or relative) for @p base and for every path.
/// When one is absolute and the other relative, the path is left out silently.
/// A path outside @p base throws `ZIP_ER_INVAL` instead.
/// @param[in] paths   Files and directories to archive.
/// @param[in] base    Directory the entry names are relative to.
/// @param[in] output  Archive file to write.
/// @param[in] options Filters, compression, protection, progress.
/// @return A report of what was archived.
/// @throws Exception `ZIP_ER_NOENT` if a path does not exist, `ZIP_ER_INVAL`
/// if a path is outside @p base; otherwise as archiveDirectory().
/// @par Algorithm
/// -# For each path, check it exists, without following a final symbolic link (`ZIP_ER_NOENT`).
/// -# Walk it with detail::collectTree() relative to @p base.
/// -# Validate the protection settings and write the archive, as for archiveDirectory().
ZIPWRAPPER_API ArchiveReport archiveFiles(std::span<const std::filesystem::path> paths,
                                  const std::filesystem::path& base,
                                  const std::filesystem::path& output,
                                  const ArchiveOptions& options = {});

// ---------------------------------------------------------------------------
// Extraction
// ---------------------------------------------------------------------------

/// @brief Settings for extractArchive().
/// @ingroup zip_hl_extract
/// @details
/// Extraction always runs with path-traversal, absolute-path and symlink-escape
/// protection; there is deliberately no option to switch it off.
struct UnpackOptions {
    PathFilter filter;  ///< Which entries to extract.
    bool overwrite = false;  ///< Replace existing files instead of failing with `ZIP_ER_EXISTS`.
    /// Used only for entries that are encrypted.
    std::optional<std::string> password;
    /// false: rethrow the first error. true: record it and go on.
    bool continueOnError = false;
    /// (done, total, current entry); return false to stop (ZIP_ER_CANCELLED).
    std::function<bool(std::size_t, std::size_t, std::string_view)> progress;
};

/// @brief One entry that could not be extracted.
/// @ingroup zip_hl_extract
struct EntryFailure {
    std::string name;  ///< Entry name.
    int zipCode = -1;  ///< libzip code (`ZIP_ER_*`), or -1 for filesystem errors.
    std::string message;  ///< Human-readable reason.
};

/// @brief What extractArchive() did.
/// @ingroup zip_hl_extract
struct UnpackReport {
    std::size_t extracted = 0;  ///< Entries extracted successfully.
    std::size_t filtered = 0;  ///< Entries left out by the filter.
    std::vector<EntryFailure> failures;  ///< Entries that failed (only filled when `continueOnError` is set).

    ///
    /// @brief Whether every selected entry was extracted.
    /// @return `true` if failures is empty.
    /// @note Entries left out by the filter are not failures.
    ///
    [[nodiscard]] bool ok() const noexcept { return failures.empty(); }
};

/// @brief Extract an archive below a destination directory.
/// @ingroup zip_hl_extract
/// @details
/// Encrypted entries are decrypted transparently with UnpackOptions::password.
/// Entry::extract()'s protections always apply: absolute paths, `..`
/// components and symlinks pointing outside the destination are refused.
///
/// Directory entries count as extracted. The destination is created when the
/// first entry is written, so an archive without entries leaves it absent.
/// Existing files are never overwritten unless UnpackOptions::overwrite is set.
/// @param[in] archivePath Archive file.
/// @param[in] destination Directory to extract into (created when first needed).
/// @param[in] options     Filter, overwrite policy, password, error policy, progress.
/// @return A report; with UnpackOptions::continueOnError it lists every failure.
/// @throws Exception the first failure when `continueOnError` is `false`
/// (for example `ZIP_ER_NOPASSWD`, `ZIP_ER_EXISTS`, `ZIP_ER_INVAL`);
/// `ZIP_ER_CANCELLED` if the progress callback returned `false`; any
/// error from opening the archive.
/// @throws std::filesystem::filesystem_error for filesystem failures when
/// `continueOnError` is `false`.
/// @note A cancelled extraction leaves the entries already extracted on disk.
/// @par Algorithm
/// -# Open the archive read-only.
/// -# Select the entries: for each entry, accepted by `filter.accepts()` it is
/// selected, otherwise `filtered` is incremented.
/// -# For each selected entry, in archive order: call the progress callback with
/// (done, total, name). If it returns false, throw `ZIP_ER_CANCELLED`.
/// -# Call Entry::extract() with the overwrite flag and the password. Success increments `extracted`.
/// -# On failure, rethrow if continueOnError is false; otherwise append an EntryFailure
/// (zipCode, or -1 for a filesystem error).
/// -# After the loop, call the progress callback once more with (total, total, empty
/// name). Its return value is ignored.
/// @par Complexity
/// Time \f$ O(n) \f$ for the selection and the extraction cost of the selected entries.
ZIPWRAPPER_API UnpackReport extractArchive(const std::filesystem::path& archivePath,
                                   const std::filesystem::path& destination,
                                   const UnpackOptions& options = {});

// ---------------------------------------------------------------------------
// Changing the protection of an existing archive
// ---------------------------------------------------------------------------

/// @brief Settings for changeProtection().
/// @ingroup zip_hl_protect
/// @details Entries that end up without encryption (no new password, or not matched
/// by encryptOnly) are written in plain form. Changing the protection can therefore
/// remove encryption, which is intentional.
struct ProtectOptions {
    /// Needed to read entries that are currently encrypted. An encrypted entry without
    /// it fails with `ZIP_ER_NOPASSWD`.
    std::optional<std::string> oldPassword;
    /// New password; leave unset to write the archive without encryption.
    std::optional<std::string> newPassword;
    /// AES128, AES192 or AES256 (default). When newPassword is set, any other value is
/// rejected with `ZIP_ER_INVAL`. Without a new password the value is not used.
    Encryption encryption = Encryption::AES256;  ///< AES128, AES192 or AES256 (default); anything else is rejected.
    /// Encrypt only files matching these patterns (empty = every file). Files that do
    /// not match are written without encryption, even if they were encrypted before.
    std::vector<std::string> encryptOnly;
    /// Replace an existing output file (ignored by the in-place overload).
    bool overwriteOutput = false;
};

/// @brief Write a copy of an archive with a different password, or none.
/// @ingroup zip_hl_protect
/// @details
/// Every entry is decrypted with ProtectOptions::oldPassword and re-encrypted
/// with ProtectOptions::newPassword, keeping names, contents, modification
/// times and the compression method. Entries are recompressed in the process.
/// The input is never modified.
///
/// Entries without encryption in the output are written in plain form. Read
/// errors (a wrong old password, a CRC failure) are found while the output is
/// written, so they surface from this call only at the end, and then no output
/// file is created.
///
/// @param[in] input   Archive to read.
/// @param[in] output  Archive to write; must differ from @p input.
/// @param[in] options Old and new password, method, selective encryption.
/// @throws Exception `ZIP_ER_NOPASSWD` if an entry is encrypted and no old
/// password was given; `ZIP_ER_WRONGPASSWD` for a wrong one (reported when
/// the output is closed); `ZIP_ER_INVAL` if @p output is the same file as
/// @p input or the new password settings are unusable; `ZIP_ER_EXISTS` if
/// @p output exists and ProtectOptions::overwriteOutput is `false`;
/// `ZIP_ER_ENCRNOTSUPP` if the requested AES method is not available
/// (checked before anything is written).
/// @par Algorithm
/// -# Validate the new password and method (validateProtection()).
/// -# If @p output exists and is the same file as @p input, throw `ZIP_ER_INVAL`.
/// -# If @p output exists and overwriteOutput is not set, throw `ZIP_ER_EXISTS`.
/// -# Open @p input read-only. With an old password, set it as the default password.
/// -# Create @p output. Nothing is written until close().
/// -# For each entry: directories are added with mkdir(). An encrypted entry without an
/// old password throws `ZIP_ER_NOPASSWD`. Otherwise copyFrom() streams the entry,
/// setCompression() restores its original method, and setEncryption() applies the
/// new password when one is set and the encryptOnly rules match.
/// -# Close the output. This reads from @p input and writes the file, so read errors surface here.
/// @par Complexity
/// Time \f$ O(B) \f$ for \f$ B \f$ uncompressed bytes, plus recompression.
ZIPWRAPPER_API void changeProtection(const std::filesystem::path& input,
                             const std::filesystem::path& output,
                             const ProtectOptions& options);

/// @brief Change the protection of an archive in place.
/// @ingroup zip_hl_protect
/// @details
/// The new archive is written next to the original as `<name>.protect-tmp` and
/// swapped in only after it was completely written; on any failure the original
/// is left byte for byte as it was.
/// @warning An existing file named `<name>.protect-tmp` in the same directory is
/// deleted first, without a prompt.
/// @param[in] archivePath Archive to change.
/// @param[in] options     Old and new password, method, selective encryption
/// (ProtectOptions::overwriteOutput is ignored).
/// @throws Exception as the overload that writes a new file.
/// @par Algorithm
/// -# Build the temporary name in the same directory and delete any file at that name.
/// -# Run the copying overload with overwriteOutput set, from @p archivePath to the temporary.
/// -# Rename the temporary over @p archivePath.
/// -# On any exception, delete the temporary and rethrow. The original is untouched.
ZIPWRAPPER_API void changeProtection(const std::filesystem::path& archivePath,
                             const ProtectOptions& options);

} // namespace Zip

ZIPWRAPPER_DISABLE_DLL_WARNINGS_END
