/**
 * @file FolderHandler.hpp
 * @brief Folder operations: creation, removal, copy and merge, listing, search, statistics, tree and diff.
 * @details FolderHandler wraps std::filesystem. Every public operation is one of:
 *          - a status-returning call (bool): it returns false on error, or throws (see below);
 *          - a query: it returns data (paths, statistics, a tree) and an empty or default result on error;
 *          - a visitor walk: it calls a callback for each matching entry.
 *
 *          The class is a plain value. Its only state is the root folder, the log callback, the minimum log level and
 *          the error mode, so a handler can be copied freely and used for several folders.
 * @since 0.1.0
 */

#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <system_error>
#include <vector>

#include "TK4CPP/Utility/Export.h"
#include "FolderEntry.hpp"

namespace TK4CPP::Utility {

namespace fs = std::filesystem;

/**
 * @brief Utility class for manipulating and analysing folders.
 *
 * Can be used either:
 *  - as a context object bound to a root folder via at() or the constructor, or
 *  - as a plain utility by passing explicit paths.
 *
 * Error handling:
 *  - throwOnError == false: the error is reported and the method returns false (default).
 *  - throwOnError == true : std::filesystem::filesystem_error is thrown.
 *
 * Logging: the class has no dependency on any logging library. Every operation is
 * reported through an optional callback (see setLogCallback()); with no callback set
 * nothing is formatted or emitted.
 *
 * @par Error model in detail
 *      - reportError() is the single point where an error code becomes a `false` return or an exception. It logs
 *        at Error level first, then either throws fs::filesystem_error (with the context as what()) or returns false.
 *      - The contextual overloads (those that take no path and use the root) throw std::logic_error when no root is
 *        set. That exception is independent of throwOnError.
 *      - Several queries use a range-based for loop over a directory iterator. For these, a failure to open the
 *        folder is silent: the loop body never runs. A failure while advancing the iterator throws
 *        fs::filesystem_error regardless of throwOnError, because range-for calls the throwing increment.
 *        These cases are listed on the method pages (clear(), copy(), walk(), walkParallel(), stats(), tree(),
 *        findDuplicates(), diff()).
 *      - Errors on single entries inside a recursive operation (copy(), merge()) stop the operation at the first
 *        failure. Entries copied before the failure are not rolled back.
 *
 * @par Bridging to another logger
 * @code
 * folder.setLogCallback([](FolderHandler::LogLevel lvl, std::string const& msg) {
 *     switch (lvl) {
 *         case FolderHandler::LogLevel::Debug: LL_DEBUG("folder", "{}", msg); break;
 *         case FolderHandler::LogLevel::Info:  LL_INFO ("folder", "{}", msg); break;
 *         case FolderHandler::LogLevel::Warn:  LL_WARN ("folder", "{}", msg); break;
 *         case FolderHandler::LogLevel::Error: LL_ERROR("folder", "{}", msg); break;
 *     }
 * });
 * @endcode
 *
 * @par Copy flow
 * The diagram shows the decision sequence applied to each entry by copy() in recursive mode (copyRecursive()).
 * merge() follows the same sequence, with the differences noted on merge().
 * @dot
 * digraph copyFlow {
 *     rankdir=TB;
 *     node [shape=box, fontname="Helvetica", fontsize=10];
 *     edge [fontname="Helvetica", fontsize=9];
 *     next  [label="next entry of recursive_directory_iterator", shape=ellipse];
 *     rel   [label="rel = entry relative to src\ndepth = number of components in rel"];
 *     hid   [label="excludeHidden and a hidden\ncomponent in rel?", shape=diamond];
 *     flt   [label="filter set and\nmatchFilter(depth) fails?", shape=diamond];
 *     skipH [label="skip entry and its subtree"];
 *     skipF [label="skip entry only\n(children are still examined)"];
 *     sym   [label="symlink and not followSymlinks?", shape=diamond];
 *     lnk   [label="copyOne: recreate the link\n(remove target first if overwriting)"];
 *     dir   [label="directory?", shape=diamond];
 *     mkd   [label="create_directories(target)"];
 *     fil   [label="create parent directories,\ncopyOne: copy file content"];
 *     err   [label="ec set?", shape=diamond];
 *     rep   [label="reportError: log, then return false or throw", shape=octagon];
 *     tsq   [label="preserveTimestamps and\nfile copied?", shape=diamond];
 *     tsc   [label="set last_write_time(target)\nto the source time"];
 *     ok    [label="continue with next entry", shape=ellipse];
 *     next -> rel;
 *     rel -> hid;
 *     hid -> skipH [label="yes"];
 *     hid -> flt   [label="no"];
 *     flt -> skipF [label="yes"];
 *     flt -> sym   [label="no"];
 *     sym -> lnk   [label="yes"];
 *     sym -> dir   [label="no"];
 *     dir -> mkd   [label="yes"];
 *     dir -> fil   [label="no"];
 *     lnk -> err;
 *     mkd -> err;
 *     fil -> err;
 *     err -> rep   [label="yes"];
 *     err -> tsq   [label="no"];
 *     tsq -> tsc   [label="yes"];
 *     tsq -> ok    [label="no"];
 *     tsc -> ok;
 *     skipH -> ok;
 *     skipF -> ok;
 * }
 * @enddot
 *
 * @par Thread safety
 * walkParallel() may report errors from several worker threads at once, so the
 * log callback must be thread-safe if that method is used. Const member functions only read the
 * object, so they may run concurrently with each other as long as no non-const member (setLogCallback(),
 * setRoot(), setThrowOnError()) runs at the same time. Callbacks passed to walk() and walkParallel() are
 * the caller's responsibility; walkParallel() serialises its own visitor calls.
 */
class TK4CPP_UTILITY_EXPORT FolderHandler {
public:
    /// Severity of a message reported through the log callback.
    enum class LogLevel {
        Debug,  ///< Operation trace (one line per public call).
        Info,   ///< Reserved for notable events.
        Warn,   ///< Recoverable anomaly.
        Error   ///< An operation failed (always followed by return false or a throw).
    };

    /**
     * @brief Callback receiving the messages of this class.
     * @details Called with the severity and the fully formatted message. The callback is copied into the handler, so it
     *          may capture by value. It must not call setLogCallback() on the same handler.
     */
    using LogCallback = std::function<void(LogLevel, std::string const&)>;

    /**
     * @brief Visitor invoked for every entry during walk().
     * @details The FolderEntry passed is valid only for the duration of the call. Its children member is always empty.
     */
    using Visitor = std::function<void(FolderEntry const&)>;

    /// @name Construction
    /// @{
    /**
     * @brief Default constructor: no root, no callback, errors are returned rather than thrown.
     * @details The root is empty, so only the path-taking overloads can be used until setRoot() is called.
     */
    FolderHandler() = default;

    /**
     * @brief Construct a handler bound to a root folder.
     * @param root          Root folder used by the contextual overloads.
     * @param throwOnError  Throw instead of returning false on errors.
     * @post root() returns @p root unchanged. The path is not checked for existence.
     */
    explicit FolderHandler(fs::path root, bool throwOnError = false);

    /**
     * @brief Named constructor, fluent style: `auto fh = FolderHandler::at("/var/data");`
     * @param root Root folder.
     * @return A handler bound to @p root with throwOnError false.
     */
    [[nodiscard]] static FolderHandler at(fs::path root);
    /// @}

    /// @name Configuration
    /// @{
    /**
     * @brief Install the log callback (an empty function disables logging).
     * @details Messages below @p minLevel are neither formatted nor delivered: the formatting is skipped entirely, so
     *          logging at Debug with no callback costs one branch per call.
     * @param callback  Receives every message at or above @p minLevel.
     * @param minLevel  Messages below this level are neither formatted nor delivered.
     * @note Not thread-safe with respect to concurrent operations on the same handler.
     */
    void setLogCallback (LogCallback callback, LogLevel minLevel = LogLevel::Debug);

    /**
     * @brief Choose between returning false (value false) and throwing (value true) on errors.
     * @param value True to throw fs::filesystem_error from reportError(). Affects only status and query errors, not
     *              the std::logic_error thrown by the contextual overloads.
     */
    void setThrowOnError(bool value);

    /**
     * @brief Replace the root folder used by the contextual overloads.
     * @param root New root folder; an empty path disables the contextual overloads again.
     */
    void setRoot        (fs::path root);

    /**
     * @brief The root folder used by the contextual overloads.
     * @return The root path, empty if none is set.
     */
    [[nodiscard]] fs::path root() const;
    /// @}

    /// @name Creation / deletion
    /// @{

    /**
     * @brief Create the folder (optionally with all missing parents). Succeeds if the folder already exists.
     * @details With @p createParents, std::filesystem::create_directories() is used; otherwise create_directory(),
     *          which requires the parent to exist.
     * @par Algorithm
     *      1. If createParents, call create_directories(path); else call create_directory(path).
     *      2. Report any error with the context "create(path)" and return the result.
     * @param path          Folder to create.
     * @param createParents Create missing ancestors as well (default true).
     * @return True if the folder exists afterwards.
     * @note An existing folder is success. If a non-directory exists at @p path, the std error is reported.
     */
    bool create(fs::path const& path, bool createParents = true);
    /// Overload for string literals, so that a literal selects this path version rather than the bool overload.
    bool create(char const* path, bool createParents = true) { return create(fs::path{path}, createParents); }

    /**
     * @brief Remove the folder.
     * @details A missing path is success. An existing path that is not a directory is an error, and files are never
     *          removed by this method. A symbolic link to a directory is removed as a link: the target is not touched,
     *          because std::filesystem::remove and remove_all act on the link itself.
     * @par Algorithm
     *      1. If the path does not exist, return true. Any error while checking existence is treated the same way.
     *      2. If the path is not a directory (links to directories count as directories), report not_a_directory.
     *      3. If @p recursive, call remove_all(path); otherwise call remove(path), which fails for a non-empty folder.
     *      4. Report any error with the context "remove(path)".
     * @param path       Folder to remove. Succeeds if it does not exist.
     * @param recursive  If false (safe default) the call fails when the folder is not empty.
     * @return True if the path no longer exists.
     * @warning An error while checking whether the path exists is treated as "already absent" and returns true.
     * @note Fails with std::errc::not_a_directory if @p path exists but is not a folder
     *       (files are never removed by this method).
     */
    bool remove(fs::path const& path, bool recursive = false);
    /// Overload for string literals; see create(char const*, bool).
    bool remove(char const* path, bool recursive = false)    { return remove(fs::path{path}, recursive); }

    /**
     * @brief Delete the folder content without removing the folder itself.
     * @details Each direct entry is removed with remove_all(), so subfolders are deleted recursively and symbolic
     *          links are removed as links. The folder itself is kept. Iteration stops at the first failed entry, and
     *          the remaining entries are kept.
     * @param path Folder to empty.
     * @return True if every direct entry was removed.
     * @throws fs::filesystem_error if advancing the directory iterator fails, whatever throwOnError is set to
     *         (range-based iteration uses the throwing increment).
     * @note A path that is not a directory (or does not exist) is reported as std::errc::not_a_directory.
     */
    bool clear(fs::path const& path);

    /**
     * @brief Create the folder if missing, do nothing otherwise (idempotent).
     * @details Returns true at once if the path exists and is a directory. Otherwise it calls create(path, true).
     * @param path Folder that must exist afterwards.
     * @return True if the folder exists afterwards.
     */
    bool ensureExists(fs::path const& path);
    /// @}

    /// @name Copy / move
    /// @{

    /**
     * @brief Copy src to dst using the given options.
     * @details Behaviour depends on CopyOptions::recursive. The destination is created if it is missing. The
     *          destination must not lie inside the source: this is not checked, and a copy into the source tree can
     *          visit the entries it has just created.
     *
     *          @par Recursive mode (default)
     *          Every entry under src is copied by copyRecursive(), following the flow in the class diagram.
     *          Existing files are an error unless CopyOptions::overwrite is set. Timestamps of copied files are
     *          preserved when CopyOptions::preserveTimestamps is set. The filter is tested for each entry, with its depth
     *          relative to src.
     *
     *          @par Non-recursive mode
     *          Only the direct children of src are considered. Each child that passes the filter (at depth 1) is
     *          copied with std::filesystem::copy. A subdirectory is created empty.
     * @par Algorithm (non-recursive)
     *      1. If src does not exist, fail with std::errc::no_such_file_or_directory.
     *      2. Create dst with its parents.
     *      3. For each direct child: skip it if the filter rejects it at depth 1; otherwise copy it with
     *         copy_options::overwrite_existing when overwrite is set, and copy_options::copy_symlinks unless
     *         followSymlinks is set. Stop at the first error.
     * @par Complexity
     *      O(N) in the number of entries copied, plus one metadata call per entry.
     * @warning In non-recursive mode CopyOptions::preserveTimestamps is ignored, so copied files get the current time.
     *          This is a known gap; the recursive mode is the only one that preserves times.
     * @warning Non-recursive mode returns true for a src that is a regular file (or an unreadable folder), copying
     *          nothing, because the failure to open the folder is never checked. Recursive mode reports it as an error.
     * @throws fs::filesystem_error if advancing the directory iterator fails, whatever throwOnError is set to.
     * @param src  Source folder (or file in recursive mode, which is an error; see the warnings).
     * @param dst  Destination folder, created if missing.
     * @param opts Options; see CopyOptions.
     * @return True if every selected entry was copied.
     */
    bool copy(fs::path const& src, fs::path const& dst, CopyOptions const& opts = {});

    /**
     * @brief Move/rename src to dst.
     * @details If dst exists and @p overwrite is false, the call fails. If it exists and @p overwrite is true, dst is
     *          removed recursively first. The parent of dst is created, and then std::filesystem::rename is called.
     * @par Algorithm
     *      1. If dst exists: fail with std::errc::file_exists when overwrite is false; otherwise remove_all(dst).
     *      2. Create the parent directory of dst.
     *      3. rename(src, dst). A rename across filesystems fails with the std error; there is no copy fallback.
     * @param src       Source path.
     * @param dst       Destination path.
     * @param overwrite Replace an existing dst (recursively).
     * @return True if the move succeeded.
     * @warning With overwrite set, dst is deleted recursively before the rename. If src and dst are the same path,
     *          the source is deleted and the call then fails. This is data loss, so check the paths before calling.
     * @warning There is no fallback to copy-and-delete across devices. The call fails on a different filesystem.
     */
    bool move(fs::path const& src, fs::path const& dst, bool overwrite = false);

    /**
     * @brief Merge the content of src into dst. Conflicting files are governed by opts.overwrite.
     * @details Unlike copy(), dst may already hold part of the tree. Existing destination folders are reused, and
     *          existing destination files are kept unless opts.overwrite is set. The directory must exist, and dst is
     *          created if needed. The walk is always recursive: CopyOptions::recursive is ignored.
     * @par Algorithm
     *      1. If src is not a directory, fail with std::errc::not_a_directory. Create dst.
     *      2. Iterate src recursively. For each entry, compute its relative path and depth, and apply the filter as in copy().
     *      3. Symbolic link (not followed): recreate the link, keeping an existing target unless overwrite is set.
     *      4. Directory: create the target directory if missing.
     *      5. File: copy the content, keeping an existing target unless overwrite is set.
     *      6. Stop at the first error and report it.
     * @note Timestamps are not preserved by merge(), whatever CopyOptions::preserveTimestamps says. This is a known gap.
     * @param src  Source folder.
     * @param dst  Destination folder, created if missing.
     * @param opts Options. Only overwrite, followSymlinks and filter are used.
     * @return True if every selected entry is present in dst afterwards.
     */
    bool merge(fs::path const& src, fs::path const& dst, CopyOptions const& opts = {});
    /// @}

    /// @name Analysis / query
    /// @{

    /**
     * @brief True if the path exists, following symbolic links.
     * @details A dangling symbolic link does not exist. Any error during the check returns false.
     * @param path Path to check.
     * @return True if the path refers to an existing entry.
     */
    [[nodiscard]] bool exists (fs::path const& path) const;

    /**
     * @brief True if the path is an empty folder or a zero-byte file.
     * @details Implements std::filesystem::is_empty(): for a directory, no entries; for a regular file, a size of 0.
     *          A missing path or an error returns false, so "empty" is never claimed for something unknown.
     * @param path Path to check.
     * @return True if the entry exists and is empty.
     */
    [[nodiscard]] bool isEmpty(fs::path const& path) const;

    /**
     * @brief List the direct subfolders of a folder.
     * @details A symbolic link to a folder is included, because the test follows links. The result contains names, not
     *          full paths. The result is partial if the iteration fails, and that error is reported.
     * @par Complexity
     *      O(k) in the number of direct entries, with one is_directory() call each.
     * @param path  Folder to inspect.
     * @return Names of the subfolders (file name only, not full paths), in directory order.
     *         Empty if @p path does not exist or is not a folder.
     */
    [[nodiscard]] std::vector<fs::path> listFolders(fs::path const& path) const;

    /**
     * @brief Compute aggregate statistics for the folder.
     * @details A single scan collects the counts. Each child directory is recursed into only when @p recursive is set.
     *          Symbolic links are followed (is_directory and is_regular_file test the target), so a link to a folder
     *          counts as a folder and is scanned.
     *
     *          Depth convention: the direct subfolders of @p path have depth 1; maxDepth is the depth of the deepest
     *          folder found.
     * @par Algorithm
     *      1. Start with zeroed FolderStats.
     *      2. For each direct entry of the folder: if it is a directory, count it, update maxDepth and recurse with
     *         depth + 1 (when recursive); if it is a regular file, add its size, count it, and track the latest
     *         last-write time.
     *      3. If the folder had no entries at all, count it as empty.
     * @par Complexity
     *      O(N) for N entries under the folder, with one or more system calls per entry.
     * @warning A folder that cannot be opened is counted as an empty folder (emptyFolders is incremented) and no error is
     *          reported. The same applies to a missing path.
     * @throws fs::filesystem_error if advancing the directory iterator fails, whatever throwOnError is set to.
     * @warning Symbolic links are followed without cycle detection. A link that points back into an ancestor makes the
     *          recursion unbounded. Use walk() or find() if links may form cycles.
     * @param path      Folder to inspect.
     * @param recursive Descend into subfolders (default true).
     * @return The statistics; all fields are zero or default if the folder is empty or cannot be opened.
     */
    [[nodiscard]] FolderStats stats(fs::path const& path, bool recursive = true) const;
    /// Overload for string literals; see stats(fs::path const&, bool).
    [[nodiscard]] FolderStats stats(char const* path, bool recursive = true) const { return stats(fs::path{path}, recursive); }

    /**
     * @brief Build the whole tree as a nested FolderEntry structure.
     * @details The root node is always present and is not tested against the filter. Every child is built recursively
     *          and kept if it matches the filter or if it is a directory with at least one kept descendant. Hidden
     *          entries are pruned when excludeHidden is set. Symbolic links are never descended into, so a link to a
     *          folder is a leaf.
     *
     *          The size of a directory is the sum of the sizes of its kept children, so the figures describe the
     *          filtered tree, not the folder on disk.
     * @par Algorithm
     *      1. Create the root node with path, name, depth 0, symlink flag, last-write time and size (regular files only).
     *      2. If the node is not a real directory, or the depth limit is reached, return it.
     *      3. For each direct child: skip it if hidden and excludeHidden is set; otherwise build its subtree at depth + 1.
     *      4. Keep the child if the filter matches it at depth + 1, or if its subtree kept something. Add its size to the
     *         parent's size and append it to children.
     * @par Complexity
     *      O(N) over all entries below the root, because every child is built before the filter is applied, even when
     *      the filter rejects it.
     * @warning A directory that cannot be opened yields a leaf node. No error is reported, and the directory
     *          is not marked in any way.
     * @throws fs::filesystem_error if advancing the directory iterator fails, whatever throwOnError is set to.
     * @param path   Root folder.
     * @param filter Selection criteria applied to the children; the default keeps everything.
     * @return The root node with its filtered children.
     */
    [[nodiscard]] FolderEntry tree(fs::path const& path, FolderFilter const& filter = {}) const;

    /**
     * @brief List direct (or recursive) entries with an optional filter.
     * @details Implemented on top of walk(): the returned paths are the entries that the filter selects, in walk order
     *          (pre-order, directory order). Symbolic links are listed, but not descended into.
     * @param path      Folder to list.
     * @param recursive Include entries below the direct children (default false).
     * @param filter    Selection criteria.
     * @return The matching paths.
     */
    [[nodiscard]] std::vector<fs::path> list(fs::path const& path,
                                             bool recursive = false,
                                             FolderFilter const& filter = {}) const;
    /// Overload for string literals; see list(fs::path const&, bool, FolderFilter const&).
    [[nodiscard]] std::vector<fs::path> list(char const* path, bool recursive = false,
                                             FolderFilter const& filter = {}) const
    { return list(fs::path{path}, recursive, filter); }

    /**
     * @brief Advanced recursive search (name patterns, size and date ranges, kind, predicate, depth).
     * @details Equivalent to list(path, true, filter). No result cap and no cancellation: use the four-argument
     *          overload for those.
     * @param path   Folder to search.
     * @param filter Selection criteria.
     * @return The matching paths.
     */
    [[nodiscard]] std::vector<fs::path> find(fs::path const& path, FolderFilter const& filter) const;

    /**
     * @brief Cancellable recursive search with a result cap.
     * @details Traversal is depth-first and pre-order: a matching folder is reported before its contents. Symbolic
     *          links are never followed. Errors are reported through reportError() (logged, and thrown if throwOnError is
     *          set), and the partial result is returned when the traversal stops.
     * @par Algorithm
     *      1. Open the folder. On failure report it and return the empty result.
     *      2. For each entry: if stop is requested or the result has reached maxResults, return at once.
     *      3. Skip the entry if hidden and excludeHidden is set. Otherwise, if the filter matches at this depth, append it.
     *      4. If the entry is a real directory and the depth limit allows it, search it recursively with depth + 1.
     *      5. Advance the iterator with the non-throwing increment. An error is reported and the search returns.
     * @par Complexity
     *      O(N) in the number of entries visited, stopping early when the cap or the stop request is reached.
     * @param path       Folder to search (symbolic links are never followed).
     * @param filter     Selection criteria, see FolderFilter.
     * @param stop       Checked for every entry; when stop is requested the matches found so far are returned.
     * @param maxResults Stop after this many matches (0 = unlimited).
     * @return Matching paths in directory order.
     */
    [[nodiscard]] std::vector<fs::path> find(fs::path const& path, FolderFilter const& filter,
                                             std::stop_token stop, std::size_t maxResults = 0) const;

    /**
     * @brief Find duplicate files by name and size.
     * @details Only the file name and the size are compared. The content is never read, so two different files with the
     *          same name and size are reported as duplicates, and so are two hard links to one file. Symbolic
     *          links to files are included because the test follows links. The recursive iteration does not descend
     *          into symbolic links to directories.
     * @par Algorithm
     *      1. Iterate @p path recursively. For each regular file, build the key "name:size" and append the path to the
     *         group for that key.
     *      2. Erase every group with fewer than two paths.
     *      3. Return the map, sorted by key.
     * @par Complexity
     *      O(N log N) in the number of regular files (map insertions).
     * @warning A failure to open @p path returns an empty map and no error is reported. A failure while advancing the
     *          iterator throws fs::filesystem_error whatever throwOnError is set to.
     * @return Map with key `"<name>:<size>"` and value the list of paths sharing that fingerprint.
     */
    [[nodiscard]] std::map<std::string, std::vector<fs::path>>
        findDuplicates(fs::path const& path) const;

    /**
     * @brief Structural difference between two folder trees.
     * @details Both trees are scanned recursively for regular files, and the relative paths are compared. A file is
     *          modified when the same relative path exists in both trees with a different size. Content, time and
     *          permissions are not compared, and empty folders are ignored. Each result vector is sorted.
     * @par Algorithm
     *      1. Build the map of relative path to size for regular files under A, then for B.
     *      2. For each entry of A: if missing from B it is onlyInA; if the sizes differ it is modified.
     *      3. For each entry of B missing from A, add it to onlyInB.
     * @warning A missing or unreadable root behaves as an empty tree and no error is reported.
     * @throws fs::filesystem_error if advancing a directory iterator fails, whatever throwOnError is set to.
     * @param pathA First folder.
     * @param pathB Second folder.
     * @return The three lists of relative paths.
     */
    [[nodiscard]] FolderDiff diff(fs::path const& pathA, fs::path const& pathB) const;
    /// @}

    /// @name Walk / visitor
    /// @{

    /**
     * @brief Visit every node of the tree depth-first, applying @p visitor.
     * @details The visitor is called for every entry that passes the filter, in pre-order. The filter selects which
     *          entries are reported, but it does not stop the descent, except for excludeHidden (which prunes hidden
     *          subtrees) and the depth limit. Symbolic links to folders are reported but not descended into. The
     *          FolderEntry passed to the visitor has size set for regular files (following links to their target) and
     *          0 otherwise, and children empty.
     * @par Algorithm
     *      1. For each direct entry of @p path: skip it if hidden and excludeHidden is set.
     *      2. If the filter matches at this depth (depth 1 for direct children), call @p visitor.
     *      3. If @p recursive, the entry is a real directory, and the depth limit allows it, recurse with depth + 1.
     * @par Complexity
     *      O(N) for N entries visited, with a constant number of system calls per entry.
     * @warning If @p path cannot be opened, the visitor is never called and no error is reported or thrown. If the
     *          iterator fails while advancing, fs::filesystem_error is thrown whatever throwOnError is set to.
     * @param path      Folder to visit.
     * @param visitor   Callback called for each reported entry.
     * @param recursive Descend into subfolders (default true).
     * @param filter    Selection criteria; the default reports every entry.
     */
    void walk(fs::path const& path,
              Visitor visitor,
              bool recursive = true,
              FolderFilter const& filter = {}) const;

    /**
     * @brief Parallel variant: visits first-level subtrees on several threads.
     * @details The direct entries of @p path are visited first, on the calling thread, in directory order. Then each
     *          direct subfolder that the depth limit allows is walked on its own asynchronous task (std::async), with at
     *          most @p nThreads tasks running at the same time. Calls from the worker tasks to @p visitor are serialised
     *          by an internal mutex, so the visitor does not need its own lock. Calls for the direct entries never
     *          overlap with worker calls, because the workers start only after those calls return.
     * @par Algorithm
     *      1. nThreads = 0 selects std::thread::hardware_concurrency(), with at least 1.
     *      2. Iterate the direct entries. Visit each matching entry on the calling thread, and queue the real
     *         directories that the depth limit allows.
     *      3. For each queued folder, start walkImpl() at depth 2 as a std::async task. Before starting one, wait for
     *         the oldest task whenever nThreads tasks are already running.
     *      4. Wait for all remaining tasks.
     * @par Complexity
     *      O(N / nThreads) elapsed time in the ideal case; the work is the same as walk().
     * @warning An exception thrown in a worker (for example fs::filesystem_error when throwOnError is set) is stored in
     *          the task's future and is never retrieved, so it is lost and the call returns normally. The visitor's own
     *          exceptions are lost the same way when they are thrown from a worker. Only exceptions on the calling thread
     *          propagate.
     * @note The log callback is called from worker threads as well, so it must be thread-safe if this method is used.
     * @note The visitor calls are serialised by an internal mutex (workers only; see above).
     * @param path      Folder to visit.
     * @param visitor   Callback; called serially, but not necessarily on the calling thread.
     * @param nThreads  0 means std::thread::hardware_concurrency() (or 1 if that is unknown).
     * @param filter    Selection criteria.
     */
    void walkParallel(fs::path const& path,
                      Visitor visitor,
                      unsigned int nThreads = 0,
                      FolderFilter const& filter = {}) const;
    /// @}

    /// @name Contextual overloads (operate on the root folder)
    /// @note The `char const*` overloads of create(), remove(), stats() and list() exist so that
    ///       a string literal selects the path version instead of these `bool` ones.
    /// @note Every contextual overload throws std::logic_error when the root is empty, whatever throwOnError is set to.
    ///       Each one forwards to the path version with root() as the path, so the same error rules apply.
    /// @{
    /// Create the root folder. See create(fs::path const&, bool).
    bool create      (bool createParents = true);
    /// Remove the root folder. See remove(fs::path const&, bool).
    bool remove      (bool recursive = false);
    /// Empty the root folder. See clear(fs::path const&).
    bool clear       ();
    /// Create the root folder if it is missing. See ensureExists(fs::path const&).
    bool ensureExists();

    /// Statistics of the root folder. See stats(fs::path const&, bool).
    [[nodiscard]] FolderStats           stats(bool recursive = true) const;
    /// Tree of the root folder. See tree(fs::path const&, FolderFilter const&).
    [[nodiscard]] FolderEntry           tree (FolderFilter const& filter = {}) const;
    /// List the entries of the root folder. See list(fs::path const&, bool, FolderFilter const&).
    [[nodiscard]] std::vector<fs::path> list (bool recursive = false,
                                              FolderFilter const& filter = {}) const;
    /// Search the root folder recursively. See find(fs::path const&, FolderFilter const&).
    [[nodiscard]] std::vector<fs::path> find (FolderFilter const& filter) const;
    /// Compare the root folder with @p other. See diff(fs::path const&, fs::path const&).
    [[nodiscard]] FolderDiff            diff (fs::path const& other) const;
    /// List the direct subfolders of the root folder. See listFolders(fs::path const&).
    [[nodiscard]] std::vector<fs::path> listFolders() const;

    /// Walk the root folder. See walk(fs::path const&, Visitor, bool, FolderFilter const&).
    void walk        (Visitor visitor, bool recursive = true,
                      FolderFilter const& filter = {}) const;
    /// Parallel walk of the root folder. See walkParallel(fs::path const&, Visitor, unsigned int, FolderFilter const&).
    void walkParallel(Visitor visitor, unsigned int nThreads = 0,
                      FolderFilter const& filter = {}) const;
    /// @}

    /// @name Static utilities
    /// @{

    /**
     * @brief True if @p path exists and is a folder (symlinks are followed); false on any error.
     * @param path Path to test.
     * @return True if the path is, or points to, a directory.
     */
    [[nodiscard]] static bool isFolder(fs::path const& path);

    /**
     * @brief Resolve "..", "." and symlinks into a canonical/normalised path.
     * @details Uses std::filesystem::weakly_canonical(): the existing part of the path is resolved through the file
     *          system (symlinks included), and the non-existing tail is normalised lexically. The path does not have to
     *          exist. If weakly_canonical fails, the lexically normal form is returned instead.
     * @par Example
     *      @code
     *      FolderHandler::normalize("/no/such/../dir/x");   // "/no/dir/x": only "/" exists, the rest is normalised lexically
     *      @endcode
     * @param path Path to normalise.
     * @return The normalised path.
     */
    [[nodiscard]] static fs::path normalize(fs::path const& path);

    /**
     * @brief Relative path from @p from to @p to.
     * @details Uses std::filesystem::relative() with an error code. Both paths are normalised by the library, so the
     *          result depends on the file system for the existing parts.
     * @param from Base folder.
     * @param to   Target path.
     * @return The relative path, or an empty path if it cannot be computed (no exception is thrown).
     */
    [[nodiscard]] static fs::path relative(fs::path const& from, fs::path const& to);

    /**
     * @brief Common ancestor of a set of paths.
     * @details Every path is normalised with normalize(). Then the algorithm starts from the first path and removes
     *          trailing components until it is an ancestor of all the others, as decided by isSubPath(). The result
     *          may be one of the inputs when that input is an ancestor of the others.
     *
     *          With one path the result is that path's parent directory, even if the path is itself a folder.
     * @par Algorithm
     *      1. If the list is empty, return an empty path. If it has one element, return its parent_path().
     *      2. Normalise every path.
     *      3. Set the candidate to the first normalised path, or to its parent if it has no parent path.
     *      4. For each other path: while the candidate is not an ancestor of it, replace the candidate by its parent.
     *         If the candidate has no parent (or is a root), return its root_path().
     *      5. Return the candidate.
     * @par Complexity
     *      O(k * d) for k paths of depth d, plus the cost of normalising each path.
     * @param paths Paths to compare.
     * @return The common ancestor, or an empty path if @p paths is empty.
     */
    [[nodiscard]] static fs::path commonAncestor(std::vector<fs::path> const& paths);

    /**
     * @brief Check that @p child lies structurally inside @p parent.
     * @details Both paths are normalised and compared component by component, so "/a/b" is not a sub-path of "/a/bc", and
     *          a path is a sub-path of itself. The check is structural: it does not test that the child exists.
     * @par Algorithm
     *      1. Normalise both paths.
     *      2. Walk the components of parent and child together. Return true if every component of parent is matched.
     * @param parent Candidate ancestor.
     * @param child  Candidate descendant.
     * @return True if @p parent is a prefix of @p child by path components.
     */
    [[nodiscard]] static bool isSubPath(fs::path const& parent, fs::path const& child);

    /**
     * @brief Format a byte count as a human readable string ("1.23 MB", powers of 1024; see formatSize() in SizeFormat.hpp for other units).
     * @details Equivalent to TK4CPP::Utility::formatSize(bytes, SizeUnits::Binary) with the default precision of 2.
     * @param bytes Byte count.
     * @return The formatted text.
     */
    [[nodiscard]] static std::string formatSize(std::uintmax_t bytes);
    /// @}

private:
    /// Root folder used by the contextual overloads; empty if none is set.
    fs::path m_root;
    /// Log callback; empty means logging is disabled.
    LogCallback m_log;
    /// Messages below this level are not formatted or delivered.
    LogLevel    m_logMinLevel{LogLevel::Debug};
    /// True if reportError() throws instead of returning false.
    bool     m_throwOnError{false};

    /**
     * @brief Log and, if requested, throw the error; returns true if @p ec is clear, false otherwise (when not throwing).
     * @details The message at Error level is "<context>: <ec.message()>". With throwOnError the exception carries the
     *          context and the error code.
     * @param ec      Error code to examine.
     * @param context Operation name used in the log line and in the exception.
     * @return True if there was no error.
     * @throws fs::filesystem_error if @p ec is set and throwOnError is true.
     */
    bool reportError(std::error_code const& ec, std::string const& context) const;

    /**
     * @brief Check whether @p path satisfies @p filter at the given depth.
     * @details Implements the test order described on FolderFilter. The metadata test calls probeFile() only when
     *          needsMetadata() is true.
     * @param path   Path to test; its file name is used for the name tests.
     * @param filter Criteria.
     * @param depth  Depth of the entry below the query root (1 for direct children).
     * @return True if the entry is selected.
     */
    static bool matchFilter(fs::path const& path, FolderFilter const& filter, int depth);

    /**
     * @brief Recursive implementation of the cancellable find().
     * @details Appends matches to @p out in pre-order. See find(fs::path const&, FolderFilter const&, std::stop_token, std::size_t) for the steps.
     * @param path       Folder to search.
     * @param filter     Criteria.
     * @param depth      Depth of the entries in @p path.
     * @param stop       Cancellation token.
     * @param maxResults Result cap (0 = none).
     * @param[out] out   Matches are appended here.
     */
    void findImpl(fs::path const& path, FolderFilter const& filter, int depth, std::stop_token const& stop,
                  std::size_t maxResults, std::vector<fs::path>& out) const;

    /**
     * @brief Recursive implementation of walk().
     * @details Visits the direct entries of @p path at @p depth, and descends as the flags allow. Errors on the folder
     *          are not reported (see walk()).
     * @param path      Folder to visit.
     * @param visitor   Callback.
     * @param recursive Descend into subfolders.
     * @param filter    Criteria.
     * @param depth     Depth of the direct entries of @p path.
     */
    void walkImpl(fs::path const& path, Visitor const& visitor, bool recursive,
                  FolderFilter const& filter, int depth) const;

    /**
     * @brief Recursive implementation of tree().
     * @details Builds the node for @p path and, if it is a real directory within the depth limit, its kept children.
     * @param path   Path of the node.
     * @param filter Criteria applied to the children.
     * @param depth  Depth of the node (0 for the root of tree()).
     * @return The node.
     */
    FolderEntry buildTree(fs::path const& path, FolderFilter const& filter, int depth) const;

    /**
     * @brief Recursive implementation of stats().
     * @details Adds the counts of the direct entries of @p path into @p out.
     * @param path      Folder to scan.
     * @param out       Accumulator.
     * @param recursive Descend into subfolders.
     * @param depth     Depth of the direct entries of @p path (1 for the inspected folder's children).
     */
    void collectStats(fs::path const& path, FolderStats& out, bool recursive, int depth) const;

    /**
     * @brief Filtered recursive copy.
     * @details Applies the per-entry flow shown in the class diagram. Stops at the first error.
     * @param src  Source folder.
     * @param dst  Destination folder.
     * @param opts Options (overwrite, followSymlinks, preserveTimestamps, filter).
     * @return True if every selected entry was copied.
     */
    bool copyRecursive(fs::path const& src, fs::path const& dst, CopyOptions const& opts) const;
};

} // namespace TK4CPP::Utility
