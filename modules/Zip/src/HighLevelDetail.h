// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Claudio

/**
 * @file HighLevelDetail.h
 * @brief Private helpers of the high-level layer: pattern matching, passwords,
 * CRC-32, tree collection and archive writing.
 * @details
 * This header is **not installed**: it is an implementation detail and may
 * change without notice. Most of the logic that the public functions of
 * HighLevel.h describe lives here; HighLevel.cpp is mostly glue.
 */

#pragma once

#include <ZipWrapper/HighLevel.h>

#include "Detail.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace Zip {

/// @brief Private helpers of the high-level layer. Not part of the public API.
namespace detail {

/// @brief Split a '/'-separated path into its non-empty components.
/// @param[in] s Path text, for example `"a//b/c/"`.
/// @return Views into @p s for each non-empty component; `"a//b/c/"` gives
///         `a`, `b`, `c`. The views are valid only while @p s is.
inline std::vector<std::string_view> splitPath(std::string_view s) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    while (start <= s.size()) {
        const auto end = s.find('/', start);
        const auto stop = end == std::string_view::npos ? s.size() : end;
        if (stop > start) out.push_back(s.substr(start, stop - start));
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return out;
}

/// @brief Glob within one path component: '*' matches any run, '?' one character.
/// @param[in] pat  Pattern for a single component (no '/').
/// @param[in] text The component to test.
/// @return `true` if the whole @p text matches @p pat.
/// @details There are no character classes and no escaping. Matching is
/// case-sensitive.
/// @par Algorithm
/// -# Walk both strings with two indices. On '*', remember the star position and
///    the text position, and first try to match the star with nothing.
/// -# On a literal or '?' match, advance both.
/// -# On a mismatch, if a star was seen, move the text position of that star one
///    character further and retry from just after it; otherwise fail.
/// -# When the text is exhausted, accept if the rest of the pattern is only '*'.
/// @par Complexity
/// \f$ O(|p| \cdot |t|) \f$ in the worst case, with \f$ |p| \f$ and \f$ |t| \f$
/// the pattern and component lengths. Only one backtracking point is kept.
inline bool globComponent(std::string_view pat, std::string_view text) {
    constexpr auto npos = std::string_view::npos;
    std::size_t p = 0, t = 0, starP = npos, starT = 0;
    while (t < text.size()) {
        if (p < pat.size() && pat[p] == '*') {
            starP = p++;
            starT = t;
        } else if (p < pat.size() && (pat[p] == '?' || pat[p] == text[t])) {
            ++p;
            ++t;
        } else if (starP != npos) {
            p = starP + 1;
            t = ++starT;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}

/// @brief Match pattern components against the first @p n path components.
/// @param[in] pat  Pattern components, from splitPath().
/// @param[in] pi   Index of the next pattern component to match.
/// @param[in] path Path components, from splitPath().
/// @param[in] ti   Index of the next path component to match.
/// @param[in] n    Number of path components that must be consumed.
/// @return `true` if pattern components `pi..` match path components `ti..n-1`.
/// @details A component equal to "**" matches any number of whole components,
/// including none. Every other component uses globComponent().
/// @par Algorithm
/// -# If the pattern is exhausted, succeed exactly when the path is exhausted too.
/// -# For "**", try each possible number of consumed components, recursively.
/// -# Otherwise require a path component and globComponent() on it, then recurse.
/// @par Complexity
/// Exponential in the number of "**" components in the worst case (each one
/// tries every split); linear-ish for ordinary patterns. Do not generate patterns
/// from untrusted input.
inline bool globPath(const std::vector<std::string_view>& pat, std::size_t pi,
                     const std::vector<std::string_view>& path,
                     std::size_t ti, std::size_t n) {
    if (pi == pat.size()) return ti == n;
    if (pat[pi] == "**") {
        for (std::size_t k = ti; k <= n; ++k)
            if (globPath(pat, pi + 1, path, k, n)) return true;
        return false;
    }
    if (ti == n) return false;
    return globComponent(pat[pi], path[ti]) &&
           globPath(pat, pi + 1, path, ti + 1, n);
}

/// @brief Strip leading "./" and "/" and trailing "/" from a pattern.
/// @param[in] p The pattern as the user wrote it.
/// @return The normalised pattern (a view into @p p).
inline std::string_view normalizePattern(std::string_view p) {
    while (p.starts_with("./")) p.remove_prefix(2);
    while (p.starts_with('/')) p.remove_prefix(1);
    while (p.ends_with('/')) p.remove_suffix(1);
    return p;
}

/// @brief include semantics: file-name match, or whole-path match when the pattern has '/'.
/// @param[in] pattern Pattern from PathFilter::include or encryptOnly.
/// @param[in] relPath Relative '/'-separated path of a file.
/// @return `true` if the pattern selects the path.
/// @details A pattern without '/' (and not "**") matches the last component only.
/// A pattern with '/' is matched against the whole path by globPath().
inline bool matchesName(std::string_view pattern, std::string_view relPath) {
    pattern = normalizePattern(pattern);
    const auto path = splitPath(relPath);
    if (path.empty() || pattern.empty()) return false;
    const auto pat = splitPath(pattern);
    if (pattern.find('/') == std::string_view::npos && pattern != "**")
        return globComponent(pattern, path.back());
    return globPath(pat, 0, path, 0, path.size());
}

/// @brief exclude semantics: any component, or any directory prefix.
/// @param[in] pattern Pattern from PathFilter::exclude.
/// @param[in] relPath Relative '/'-separated path, file or directory.
/// @return `true` if the path, or one of its parent directories, is excluded.
/// @details A pattern without '/' (and not "**") matches any component, so that
/// directory removes its whole subtree. A pattern with '/' is tried against every
/// prefix of the path, so "build/cache" excludes everything below it.
inline bool matchesTree(std::string_view pattern, std::string_view relPath) {
    pattern = normalizePattern(pattern);
    const auto path = splitPath(relPath);
    if (path.empty() || pattern.empty()) return false;
    if (pattern.find('/') == std::string_view::npos && pattern != "**") {
        return std::ranges::any_of(path, [&](std::string_view c) {
            return globComponent(pattern, c);
        });
    }
    const auto pat = splitPath(pattern);
    for (std::size_t n = 1; n <= path.size(); ++n)
        if (globPath(pat, 0, path, 0, n)) return true;
    return false;
}

} // namespace detail

namespace detail {

/// @brief Open an entry, using the password only if the entry is encrypted.
/// @param[in] entry    The entry to open.
/// @param[in] password Password, or nothing.
/// @return The opened file.
/// @throws Exception `ZIP_ER_NOPASSWD` if the entry is encrypted and @p password is
///         empty; otherwise as Entry::open() or Entry::openEncrypted().
/// @details The password is never passed to an unencrypted entry.
inline File openTransparent(const Entry& entry,
                            const std::optional<std::string>& password) {
    const Stat st = entry.stat();
    if (st.encryptionMethod == ZIP_EM_NONE) return entry.open();
    if (!password)
        throw Exception(ZIP_ER_NOPASSWD, 0,
                        "entry is encrypted and no password was given: " + st.name);
    return entry.openEncrypted(*password);
}

} // namespace detail

namespace detail {

/// @brief Table-driven CRC-32 (IEEE 802.3, reflected), the checksum ZIP stores.
///
/// The running register starts at \f$ \mathtt{0xFFFFFFFF} \f$ and is updated one
/// byte at a time:
/// \f[ c_{i+1} = T\big[(c_i \oplus b_i) \land \mathtt{0xFF}\big] \oplus (c_i \gg 8) \f]
/// The final value is the complement of the register:
/// \f[ \mathrm{CRC} = c_n \oplus \mathtt{0xFFFFFFFF} \f]
/// The table entries come from the reflected polynomial \f$ \mathtt{0xEDB88320} \f$:
/// Eight times, starting from \f$ c = i \f$, the table step is
/// \f[ c \leftarrow (c \land 1) = 1 \;?\; \mathtt{0xEDB88320} \oplus (c \gg 1) \;:\; c \gg 1 \f]
/// and \f$ T[i] \f$ is the final \f$ c \f$.
/// @par Complexity
/// \f$ O(n) \f$ time for \f$ n \f$ bytes, constant memory (the 256-entry table is
/// computed at compile time).
class Crc32 {
public:
    /// @brief Feed bytes into the running checksum.
    /// @param[in] data Bytes to add; may be empty.
    void update(std::span<const std::byte> data) {
        for (const std::byte b : data)
            crc_ = kTable[(crc_ ^ std::to_integer<std::uint32_t>(b)) & 0xffu] ^
                   (crc_ >> 8);
    }
    /// @brief The CRC of all bytes fed so far.
    /// @return The complemented register, as in the formula in the class description.
    [[nodiscard]] std::uint32_t value() const { return ~crc_; }

private:
    /// Lookup table \f$ T[0..255] \f$ for the reflected polynomial, built at compile time.
    static constexpr std::array<std::uint32_t, 256> kTable = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1u) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    /// Running register \f$ c_i \f$, initialised to all ones.
    std::uint32_t crc_ = 0xffffffffu;
};

/// @brief Whether a `ZIP_EM_*` value is one of the WinZip AES methods.
/// @param[in] m The encryption method from Stat::encryptionMethod.
/// @return `true` for AES-128, AES-192 and AES-256.
/// @details WinZip AE-2 entries store no CRC-32, so their integrity check differs.
inline bool isAes(std::uint16_t m) {
    return m == ZIP_EM_AES_128 || m == ZIP_EM_AES_192 || m == ZIP_EM_AES_256;
}

} // namespace detail

namespace detail {

/// @brief One entry the archive writer is going to add.
///
/// Items are collected first (collectTree()), then sorted and written
/// (writeArchive()). Keeping the two phases apart is what makes the output
/// deterministic.
struct Item {
    /// File or directory on disk; for directories, the path that was walked.
    std::filesystem::path source;
    std::string name;   // relative, '/' separated, no trailing slash
    /// `true` for a directory entry, which is written with mkdir().
    bool directory{};
};

/// @brief Entry name for a relative path: UTF-8 with '/' separators on every platform.
/// @param[in] rel A path relative to the archive root.
/// @return The name, from `generic_u8string()`.
inline std::string utf8Name(const std::filesystem::path& rel) {
    const auto u = rel.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

/// @brief The extension of @p p with ASCII letters converted to lower case.
/// @param[in] p A file path; only its extension is used.
/// @return The extension including the dot, or an empty string.
/// @note Compared with ArchiveOptions::storeExtensions, which must therefore hold
///       lower-case entries with the leading dot.
inline std::string lowerExtension(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext;
}

/// @brief Reject unusable protection settings before touching any file.
/// @param[in] password   The password, or nothing (no encryption, nothing to check).
/// @param[in] encryption The requested method.
/// @throws Exception `ZIP_ER_INVAL` for an empty password or a non-AES method;
///         `ZIP_ER_ENCRNOTSUPP` if this libzip cannot write the AES method.
/// @par Algorithm
/// -# No password: return.
/// -# Empty password: throw `ZIP_ER_INVAL`.
/// -# Method not AES-128, AES-192 or AES-256: throw `ZIP_ER_INVAL`.
/// -# Method not writable in this libzip (`Archive::encryptionSupported()`): throw
///    `ZIP_ER_ENCRNOTSUPP`. There is no fallback to a weaker method.
inline void validateProtection(const std::optional<std::string>& password,
                               Encryption encryption) {
    if (!password) return;
    if (password->empty())
        throw Exception(ZIP_ER_INVAL, 0, "the password must not be empty");
    if (encryption != Encryption::AES128 && encryption != Encryption::AES192 &&
        encryption != Encryption::AES256)
        throw Exception(ZIP_ER_INVAL, 0,
                        "only AES encryption is offered (traditional PKWARE is weak)");
    if (!Archive::encryptionSupported(encryption))
        throw Exception(ZIP_ER_ENCRNOTSUPP, 0,
                        "this libzip build cannot write the requested AES "
                        "encryption; refusing to fall back to a weaker method");
}

/// @brief Walk @p start and append the entries that pass the options.
/// @param[in]     start            File or directory to walk.
/// @param[in]     base             Directory that entry names are relative to.
/// @param[in]     options          Archive options: filters and the include rules.
/// @param[in]     outputResolved   Canonical path of the output archive; that file is never archived.
/// @param[in]     outputName       File name of the output, a cheap pre-check before the canonical comparison.
/// @param[in,out] items            Collected entries, appended in walk order.
/// @param[in,out] seen             Names already collected; duplicates are skipped.
/// @param[in,out] report           Receives "name: reason" lines for symbolic links and special files.
/// @throws Exception `ZIP_ER_INVAL` if a path lies outside @p base.
/// @par Algorithm
/// -# For each path, the name is `utf8Name(lexically_relative(path, base))`.
/// -# An empty name or "." is the base itself: descend, record nothing.
/// -# A name that is ".." or starts with "../" throws `ZIP_ER_INVAL`.
/// -# A name excluded by `filter.excludes()` is skipped and not descended into.
/// -# A symbolic link is recorded in @p report as "symbolic link" and not followed.
/// -# A directory is recorded as a directory item only when there is no include
///    list; it is then descended into.
/// -# A special file (device, FIFO, socket) is recorded as "not a regular file".
/// -# A regular file with the output's name and canonical path is skipped, so the
///    output is never archived into itself.
/// -# A regular file accepted by `filter.includes()` and not yet seen is recorded.
/// -# A walk over a directory uses recursive_directory_iterator with
///    `skip_permission_denied`; directories that were not descended into get
///    disable_recursion_pending().
/// @par Complexity
/// \f$ O(e) \f$ directory entries visited, times the pattern cost per entry; the
/// `seen` set adds \f$ O(\log e) \f$ per insertion.
/// @warning Only archiveFiles() can mix absolute and relative forms. Then
///          lexically_relative() returns an empty path, and the entry is
///          dropped without an error (see @todo).
/// @todo Mixed absolute and relative forms of @p base and a path silently drop
///       the file (the empty name is treated as the base). This should throw
///       `ZIP_ER_INVAL`. Not changed here.
/// @todo Directories that cannot be read are skipped silently
///       (`skip_permission_denied`) and are not listed in ArchiveReport::skipped.
/// @todo A top-level path that is a symbolic link to a directory is recorded as
///       "symbolic link" in @p report, yet the walk still descends into it, so its
///       contents are archived. The record and the behaviour disagree.
/// @todo The output-exclusion check does not cover a leftover `<output>.partial`
///       from an earlier interrupted run inside the walked tree; it would be archived.
inline void collectTree(const std::filesystem::path& start,
                        const std::filesystem::path& base,
                        const ArchiveOptions& options,
                        const std::filesystem::path& outputResolved,
                        const std::filesystem::path& outputName,
                        std::vector<Item>& items, std::set<std::string>& seen,
                        ArchiveReport& report) {
    namespace fs = std::filesystem;

    // Returns true if the walk should descend into @p entry.
    const auto consider = [&](const fs::directory_entry& entry) -> bool {
        const fs::path& path = entry.path();
        const std::string name = utf8Name(path.lexically_relative(base));
        if (name.empty() || name == ".") return true;  // the base itself
        if (name == ".." || name.starts_with("../"))
            throw Exception(ZIP_ER_INVAL, 0,
                            "path is outside the base directory: " + path.string());
        if (options.filter.excludes(name)) return false;
        if (entry.is_symlink()) {
            report.skipped.push_back(name + ": symbolic link");
            return false;
        }
        std::error_code ec;
        if (entry.is_directory(ec)) {
            if (options.filter.include.empty() && seen.insert(name).second)
                items.push_back({path, name, true});
            return true;
        }
        if (!entry.is_regular_file(ec)) {
            report.skipped.push_back(name + ": not a regular file");
            return false;
        }
        // Never archive the output file into itself.
        if (path.filename() == outputName && fs::weakly_canonical(path) == outputResolved)
            return false;
        if (options.filter.includes(name, false) && seen.insert(name).second)
            items.push_back({path, name, false});
        return true;
    };

    std::error_code ec;
    if (!fs::is_directory(start, ec)) {
        consider(fs::directory_entry(start));
        return;
    }
    consider(fs::directory_entry(start));
    for (auto it = fs::recursive_directory_iterator(
             start, fs::directory_options::skip_permission_denied);
         it != fs::recursive_directory_iterator(); ++it) {
        if (!consider(*it) && it->is_directory()) it.disable_recursion_pending();
    }
}

/// @brief Prepare ArchiveOptions::prefix for use in entry names.
/// @param[in] prefix The prefix as given by the user.
/// @return The prefix without leading '/' characters, with a trailing '/' added when
///         it is not empty.
/// @note The prefix is not checked for ".." components; see ArchiveOptions::prefix.
inline std::string normalizePrefix(std::string prefix) {
    while (prefix.starts_with('/')) prefix.erase(prefix.begin());
    if (!prefix.empty() && !prefix.ends_with('/')) prefix.push_back('/');
    return prefix;
}

/// @brief Turn the collected items into the output archive.
/// @param[in,out] items   Items from collectTree(); sorted by name on return.
/// @param[in]     output  Archive file to write.
/// @param[in]     options Archive options: compression, encryption, verification, progress.
/// @param[in]     report  Report to extend; returned with the counts filled in.
/// @return The completed report.
/// @throws Exception as archiveDirectory() documents.
/// @par Algorithm
/// -# Validate the protection settings and the level, and refuse an existing
///    output unless overwriteOutput is set.
/// -# If the requested compression method is missing, add a warning and use Deflate.
/// -# Sort the items by name, so the output does not depend on directory order.
/// -# Create the output's parent directory if it is missing. This is a side effect.
/// -# Choose the target: the output itself, or `<output>.partial` with verifyAfterWrite.
/// -# Create the archive at the target. For each item: directories are added with
///    mkdir(); files are added with addFile(), given the Store method if their
///    lower-case extension is in storeExtensions and the requested method otherwise,
///    and encrypted when a password is set and the encryptOnly rules match.
/// -# Add the progress callback if one is set, then close(), which commits.
/// -# Record the target's size.
/// -# With verifyAfterWrite: run verifyArchive() on the target. Any problem throws
///    `ZIP_ER_CRC`. Otherwise rename the target over the output.
/// -# On any exception, remove the `.partial` target if verifyAfterWrite is set,
///    and rethrow.
/// @warning `ZIP_ER_CRC` is also used for size mismatches and read errors found by
///          the post-write check, not only for CRC mismatches.
/// @warning The existence check for the output and the final rename are not atomic.
///          Another process may create the output in between, and on POSIX the
///          rename then replaces it.
/// @todo `report.inputBytes` adds `fs::file_size(item.source, ec)` even when that
///       call fails. Then it adds `static_cast<std::uintmax_t>(-1)`, which wraps.
///       The error should be handled (skip or throw). Not changed here.
inline ArchiveReport writeArchive(std::vector<Item>& items,
                                  const std::filesystem::path& output,
                                  const ArchiveOptions& options,
                                  ArchiveReport report) {
    namespace fs = std::filesystem;

    validateProtection(options.password, options.encryption);
    if (options.level > 9)
        throw Exception(ZIP_ER_INVAL, 0, "compression level must be 0..9");
    if (!options.overwriteOutput && fs::exists(fs::symlink_status(output)))
        throw Exception(ZIP_ER_EXISTS, 0, "output already exists: " + output.string());

    Compression method = options.compression;
    if (!Archive::compressionSupported(method)) {
        report.warnings.push_back(
            "requested compression method is not available in this libzip; using Deflate");
        method = Compression::Deflate;
    }

    // Deterministic archives: directory order is unspecified, names are not.
    std::ranges::sort(items, {}, &Item::name);

    if (output.has_parent_path()) fs::create_directories(output.parent_path());

    const std::string prefix = normalizePrefix(options.prefix);
    const PathFilter encryptFilter{options.encryptOnly, {}};

    // With verification the archive is first written next to the output and
    // only moved into place once it checked out, so a failed check can never
    // replace a good existing archive with a bad one.
    const fs::path target =
        options.verifyAfterWrite ? fs::path(output.string() + ".partial") : output;
    try {
    {
        auto archive = Archive::create(target);
        for (const auto& item : items) {
            const std::string name = prefix + item.name;
            if (item.directory) {
                archive.mkdir(name);
                ++report.directories;
                continue;
            }
            const auto index = archive.addFile(name, item.source);
            const bool store =
                std::ranges::find(options.storeExtensions, lowerExtension(item.source)) !=
                options.storeExtensions.end();
            archive.setCompression(index, store ? Compression::Store : method,
                                   options.level);
            if (options.password &&
                encryptFilter.includes(item.name, false)) {
                archive.setEncryption(index, options.encryption, *options.password);
                ++report.encrypted;
            }
            std::error_code ec;
            report.inputBytes += fs::file_size(item.source, ec);
            ++report.files;
        }
        if (options.progress) archive.setProgressCallback(options.progress);
        archive.close();
    }
    report.archiveBytes = fs::file_size(target);

    if (options.verifyAfterWrite) {
        const auto check = verifyArchive(target, options.password);
        if (!check.ok())
            throw Exception(ZIP_ER_CRC, 0,
                            "post-write verification failed: " + check.problems.front());
        fs::rename(target, output);
    }
    } catch (...) {
        if (options.verifyAfterWrite) {
            std::error_code ec;
            fs::remove(target, ec);
        }
        throw;
    }
    return report;
}

} // namespace detail

} // namespace Zip
