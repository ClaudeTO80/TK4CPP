/**
 * @file FolderEntry.hpp
 * @brief Plain data types of the folder API: tree node, selection filter, copy options, statistics and diff result.
 * @details These types are passed to and returned from FolderHandler. They carry data and only two small
 *          predicates (FolderFilter::needsMetadata() and FolderFilter::usesCreation()). Depth numbering is the same
 *          throughout the folder API: the root of tree() has depth 0, and the direct children of a folder have depth 1
 *          in walk(), list(), find(), copy() and tree().
 * @since 0.1.0
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace TK4CPP::Utility {

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// FolderEntry — folder tree node
// ---------------------------------------------------------------------------

/**
 * @brief One node of a folder listing or of a folder tree.
 * @details Entries are produced by FolderHandler::walk(), list(), find(), tree() and walkParallel(). Only tree()
 *          fills FolderEntry::children. The size rules differ by producer:
 *          - walk(), list(), find(), walkParallel(): size is the byte size of a regular file (following a symbolic
 *            link to its target) and 0 for every other entry.
 *          - tree(): a directory's size is the sum of the sizes of the children kept by the filter, so it reflects
 *            the filtered view, not the directory on disk.
 * @invariant children is empty unless the node was produced by tree().
 * @invariant depth equals the number of path components below the root of the query.
 */
struct FolderEntry {
    /// Full path of the entry, built from the path passed to the query.
    fs::path                path;
    /// File name of the entry (path.filename().string()). Empty for a root such as "/".
    std::string             name;
    /// Byte size, with the rules described on the struct. 0 for directories in walk/find results.
    std::uintmax_t          size{0};
    /// Depth below the query root: 0 for the root of tree(), 1 for its children.
    int                     depth{0};
    /// True if the entry itself is a symbolic link (its target is not examined for this flag).
    bool                    isSymlink{false};
    /// Last write time of the entry as reported by std::filesystem; default-constructed if the lookup failed.
    fs::file_time_type      lastModified{};
    std::vector<FolderEntry> children;  // popolato da tree()
};

// ---------------------------------------------------------------------------
// FolderFilter — unified selection criteria
// ---------------------------------------------------------------------------

/**
 * @brief Criteria that select entries in walk(), list(), find(), tree(), copy() and merge().
 * @details A default-constructed filter selects every entry. All set conditions must hold (logical AND), and the
 *          name conditions are tested before any metadata condition, because they cost no system call.
 *          The order of the tests in FolderHandler's matching routine is:
 *          1. depth bounds (minDepth, maxDepth);
 *          2. excludeHidden;
 *          3. namePattern, then nameContains, then namePatterns (any one must match), then excludePatterns (none may match);
 *          4. metadata: kind, minSize/maxSize, modifiedAfter/Before, createdAfter/Before (one probeFile() call);
 *          5. predicate, called last with the full path.
 *          The first failing test rejects the entry.
 *
 *          Name matching uses the file name only. Glob syntax is described in Glob.hpp. Case folding is ASCII only, and
 *          caseSensitive applies to all four name conditions.
 * @par Example
 *      @code
 *      FolderFilter f;
 *      f.namePattern = "*.log";
 *      f.kind = FolderFilter::Kind::Files;
 *      f.minSize = 1024 * 1024;               // at least 1 MiB
 *      f.modifiedAfter = cutoffUnixSeconds;   // see TK4CPP::Utility::parseTimestamp()
 *      @endcode
 */
struct FolderFilter {
    /// Glob applied to the file name (see Glob.hpp), for example "*.log", "build_*", "img[0-9].png". Empty = no test.
    std::string namePattern;                              // glob-style (see Glob.hpp): "*.log", "build_*", "img[0-9].png"
    /// Smallest depth reported. Shallower entries are not reported, but the traversal still descends through them.
    int  minDepth{0};
    /// Largest depth accepted; -1 means no limit. Directories at the limit are listed but not descended into.
    int  maxDepth{-1};                                    // -1 = illimitato
    /// If true, entries whose name starts with '.' are skipped and, in walk/find/tree/copy/merge, so is everything below them.
    bool excludeHidden{false};                            // ignora "." prefisso
    /// Arbitrary test on the full path, called last and only for entries that passed all other tests.
    std::function<bool(fs::path const&)> predicate;       // filtro custom arbitrario

    // --- Added in 0.1.0 (all optional, every default keeps the previous behaviour) -----------------------
    /// If true, the name tests are case sensitive; if false, ASCII letters are folded on both sides.
    bool caseSensitive{true};                             // applies to every name condition below (ASCII folding)
    /// The file name must contain this text. Empty = no test.
    std::string nameContains;                             // the name contains this text
    /// The file name must match at least one of these globs. Empty = no test.
    std::vector<std::string> namePatterns;                // the name matches at least one of these globs (AND with namePattern)
    /// The file name must match none of these globs.
    std::vector<std::string> excludePatterns;             // the name matches none of these globs

    /**
     * @brief Kind of entries selected.
     * @details The enumerators have the following meaning:
     *          - Any: no restriction on the kind.
     *          - Files: only regular files (symbolic links to files are not regular files here, because the
     *            metadata is taken from lstat()).
     *          - Directories: only real directories; a symbolic link to a directory is rejected.
     */
    /// Kind of entries selected.
    enum class Kind { Any, Files, Directories };
    /// Kind of entries selected; see the enum for the meaning of each value. Default Any.
    Kind kind{Kind::Any};

    /// Minimum size in bytes, inclusive. Regular files only: directories and other non-regular entries never pass.
    std::optional<std::uintmax_t> minSize;                // bytes, inclusive; regular files only (directories never pass)
    /// Maximum size in bytes, inclusive. Regular files only.
    std::optional<std::uintmax_t> maxSize;                // bytes, inclusive; regular files only
    /// Lower bound of the modification time in Unix seconds, inclusive. Entries with an unknown time never pass.
    std::optional<std::int64_t> modifiedAfter;            // Unix seconds, inclusive
    /// Upper bound of the modification time in Unix seconds, inclusive. Entries with an unknown time never pass.
    std::optional<std::int64_t> modifiedBefore;           // Unix seconds, inclusive
    /// Lower bound of the creation time in Unix seconds, inclusive; entries with unknown creation time never pass.
    std::optional<std::int64_t> createdAfter;             // Unix seconds, inclusive; entries with unknown creation time never pass
    /// Upper bound of the creation time in Unix seconds, inclusive. Entries with an unknown creation time never pass.
    std::optional<std::int64_t> createdBefore;            // Unix seconds, inclusive

    /**
     * @brief True if matching needs file metadata (one lstat, plus statx for creation times) beyond the name.
     * @details Returns true when kind is not Any, or any size, modification-time or creation-time bound is set.
     *          It is a pure function of the fields, so it can be used to decide whether to call probeFile().
     * @return True if at least one metadata test is active.
     */
    /// True if matching needs file metadata (one lstat, plus statx for creation times) beyond the name.
    [[nodiscard]] bool needsMetadata() const noexcept {
        return kind != Kind::Any || minSize || maxSize || modifiedAfter || modifiedBefore || createdAfter || createdBefore;
    }
    /**
     * @brief True if a creation-time bound is set.
     * @details When true, probeFile() must be called with withCreation set, because the creation time is otherwise unknown.
     * @return True if createdAfter or createdBefore is set.
     */
    /// True if a creation-time bound is set.
    [[nodiscard]] bool usesCreation() const noexcept { return createdAfter || createdBefore; }
};

// ---------------------------------------------------------------------------
// CopyOptions — parameters for copy() / merge()
// ---------------------------------------------------------------------------

/**
 * @brief Options for FolderHandler::copy() and FolderHandler::merge().
 * @details Defaults: overwrite false, recursive true, followSymlinks false, preserveTimestamps true, no filter.
 *          The meaning of each option differs slightly between copy() and merge(); see the individual fields.
 */
struct CopyOptions {
    /// Replace existing files. copy(): without it an existing target is an error (std::errc::file_exists).
    /// merge(): without it an existing target is kept silently and the rest of the tree is still merged.
    bool overwrite{false};
    /// Copy whole subtrees. If false, copy() handles the direct children of the source only and creates
    /// subdirectories empty; merge() ignores this flag and always descends.
    bool recursive{true};
    /// If false, symbolic links are recreated as links; if true, the link target is copied instead.
    bool followSymlinks{false};
    /// Copy the last-write time of each copied regular file.
    /// @warning Honoured only by copy() in recursive mode. copy() without recursion and merge() ignore it, so the copied
    ///          files get the current time. See FolderHandler::copy().
    bool preserveTimestamps{true};
    /// Selection applied to each source entry before it is copied. Empty = copy everything.
    std::optional<FolderFilter> filter;
};

// ---------------------------------------------------------------------------
// FolderStats — result of stats()
// ---------------------------------------------------------------------------

/**
 * @brief Aggregate figures of a folder, returned by FolderHandler::stats().
 * @details Depth convention: the direct subfolders of the inspected folder have depth 1, so maxDepth is the depth of
 *          the deepest subfolder found (0 if there are none). Counts come from a single recursive scan; symbolic
 *          links are followed by the scan (see the warnings in FolderHandler::stats()).
 */
struct FolderStats {
    /// Sum of the sizes of all regular files found.
    std::uintmax_t     totalSize{0};
    /// Number of regular files found.
    std::size_t        fileCount{0};
    /// Number of directories found (below the inspected folder, not counting it).
    std::size_t        folderCount{0};
    /// Depth of the deepest subfolder, 0 if there is none. See the depth convention on the struct.
    int                maxDepth{0};
    /// Number of directories (including the inspected folder when it has no entries) that contain nothing.
    std::size_t        emptyFolders{0};
    /// Latest last-write time among the regular files found; default-constructed if there are none.
    fs::file_time_type lastModified{};
};

// ---------------------------------------------------------------------------
// FolderDiff — result of diff()
// ---------------------------------------------------------------------------

/**
 * @brief Difference between two folder trees, returned by FolderHandler::diff().
 * @details Each path is relative to the root of the folder it belongs to, so that the same file in both trees has the
 *          same key. Only regular files are compared, and a file counts as modified when its size differs.
 *          Content, time and permissions are not compared, and empty directories are ignored. Each vector is sorted
 *          in the order of std::filesystem::path comparison.
 */
struct FolderDiff {
    /// Relative paths of regular files that exist only in the first folder.
    std::vector<fs::path> onlyInA;
    /// Relative paths of regular files that exist only in the second folder.
    std::vector<fs::path> onlyInB;
    /// Relative paths present in both folders whose sizes differ.
    std::vector<fs::path> modified;   // stesso path relativo, diverso in A e B
};

} // namespace TK4CPP::Utility
