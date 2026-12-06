/**
 * @file FolderHandler.cpp
 * @brief Implementation of FolderHandler (folder operations, queries, walks and statistics).
 * @details The class contract, the error model and the per-method algorithms are documented in FolderHandler.hpp
 *          and FolderEntry.hpp. This file adds the implementation notes: which iteration style each routine uses
 *          (range-for, or iterator with an error code), and where errors are reported or lost.
 *
 *          Iteration styles, which decide the error behaviour:
 *          - Range-based for over fs::directory_iterator(path, ec): the error code given at construction is never
 *            checked, so an unopenable folder yields an empty loop. Increment errors throw.
 *          - Explicit iterator with ec and it.increment(ec): errors are reported through reportError().
 * @since 0.1.0
 */

#include <TK4CPP/Utility/FolderHandler.hpp>

#include <TK4CPP/Utility/FileStat.hpp>
#include <TK4CPP/Utility/Glob.hpp>
#include <TK4CPP/Utility/SizeFormat.hpp>

#include <algorithm>
#include <format>
#include <future>
#include <iomanip>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

/// Report a message through the log callback; arguments are evaluated only if it will be delivered.
#define FH_LOG(level, ...)                                                        \
    do {                                                                          \
        if (m_log && (level) >= m_logMinLevel)                                    \
            m_log((level), std::format(__VA_ARGS__));                             \
    } while (0)

namespace TK4CPP::Utility {

namespace fs = std::filesystem;

namespace {

/// True if the file name of @p p starts with '.'.
bool isHidden(fs::path const& p)
{
    auto const n = p.filename().string();
    return !n.empty() && n[0] == '.';
}

/// True if any component of the relative path @p rel is a hidden name.
bool hasHiddenComponent(fs::path const& rel)
{
    for (auto const& comp : rel) {
        auto const s = comp.string();
        if (s.size() > 1 && s[0] == '.' && s != "..")
            return true;
    }
    return false;
}

/// True if the traversal may go below @p depth given the filter's maxDepth.
bool canDescend(FolderFilter const& f, int depth)
{
    return f.maxDepth < 0 || depth < f.maxDepth;
}

/**
 * @brief Copy a single non-directory entry.
 * @param skipExisting If true an existing target is silently kept when @p overwrite is false;
 *                     otherwise it is reported as std::errc::file_exists.
 * @param followSymlinks If false a symlink is recreated as a symlink, otherwise its target is copied.
 */
void copyOne(fs::directory_entry const& entry, fs::path const& target,
             bool overwrite, bool followSymlinks, bool skipExisting, std::error_code& ec)
{
    ec.clear();
    bool const targetExists = fs::exists(fs::symlink_status(target, ec));
    ec.clear();

    if (targetExists && !overwrite) {
        if (!skipExisting)
            ec = std::make_error_code(std::errc::file_exists);
        return;
    }

    if (!followSymlinks && entry.is_symlink(ec)) {
        if (targetExists) {
            fs::remove(target, ec);
            if (ec) return;
        }
        fs::copy_symlink(entry.path(), target, ec);
    } else {
        fs::copy_file(entry.path(), target, fs::copy_options::overwrite_existing, ec);
    }
}

/// Throw std::logic_error if the root has not been set.
void requireRoot(fs::path const& root)
{
    if (root.empty())
        throw std::logic_error("FolderHandler: m_root not set. "
                               "Use setRoot() or FolderHandler::at().");
}

} // namespace

// ===========================================================================
// Construction / configuration
// ===========================================================================

/**
 * @brief Construct a handler with the given root and error mode; see the header for the contract.
 * @param root         Root folder, stored unchanged.
 * @param throwOnError Error mode.
 */
FolderHandler::FolderHandler(fs::path root, bool throwOnError)
    : m_root(std::move(root))
    , m_throwOnError(throwOnError)
{
}

/**
 * @brief Named constructor; returns a handler bound to @p root with throwOnError false.
 * @param root Root folder.
 * @return The handler.
 */
FolderHandler FolderHandler::at(fs::path root)
{
    return FolderHandler(std::move(root));
}

/**
 * @brief Install the log callback and its minimum level; see the header.
 * @param cb       Callback, moved into the handler.
 * @param minLevel Lowest level delivered.
 */
void     FolderHandler::setLogCallback (LogCallback cb, LogLevel minLevel)
{ m_log = std::move(cb); m_logMinLevel = minLevel; }
/** @brief Set the error mode; see setThrowOnError() in the header. */
void     FolderHandler::setThrowOnError(bool value)   { m_throwOnError = value; }
/** @brief Replace the root folder; see setRoot() in the header. */
void     FolderHandler::setRoot        (fs::path root){ m_root         = std::move(root); }
/** @brief The root folder; see root() in the header. */
fs::path FolderHandler::root() const                  { return m_root; }

// ===========================================================================
// Internal helpers
// ===========================================================================

/**
 * @brief Single error sink for the class; see reportError() in the header.
 * @details Logs "<context>: <message>" at Error level when a callback is set and the level passes, then throws or
 *          returns according to m_throwOnError.
 * @param ec      Error code; a clear code returns true without logging.
 * @param context Operation name.
 * @return True if @p ec is clear.
 * @throws fs::filesystem_error when @p ec is set and m_throwOnError is true.
 */
bool FolderHandler::reportError(std::error_code const& ec, std::string const& context) const
{
    if (!ec) return true;

    FH_LOG(LogLevel::Error, "{}: {}", context, ec.message());

    if (m_throwOnError)
        throw fs::filesystem_error(context, ec);

    return false;
}

/**
 * @brief Apply a FolderFilter to one entry; see the test order on FolderFilter.
 * @details Depth and hidden tests run first. Name tests use the file name and are free. The metadata tests call
 *          probeFile() once, with the creation time only when a creation bound is set. The predicate runs last.
 * @par Algorithm
 *      1. Reject if depth is below minDepth or above maxDepth.
 *      2. Reject if excludeHidden and the name starts with '.'.
 *      3. Apply namePattern, nameContains, namePatterns (any) and excludePatterns (none), all with caseSensitive.
 *      4. If needsMetadata(): probe the entry; reject if the probe fails, the kind differs, a size bound fails
 *         (regular files only), or a time bound fails (an unknown time never passes a bound).
 *      5. Call the predicate, if set; reject if it returns false.
 * @param path   Entry path.
 * @param filter Criteria.
 * @param depth  Depth of the entry below the query root.
 * @return True if the entry is selected.
 */
bool FolderHandler::matchFilter(fs::path const& path, FolderFilter const& filter, int depth)
{
    if (depth < filter.minDepth)
        return false;
    if (filter.maxDepth >= 0 && depth > filter.maxDepth)
        return false;

    std::string const filename = path.filename().string();

    if (filter.excludeHidden && !filename.empty() && filename[0] == '.')
        return false;

    if (!filter.namePattern.empty() && !globMatch(filter.namePattern, filename, filter.caseSensitive))
        return false;

    if (!containsText(filename, filter.nameContains, filter.caseSensitive))
        return false;

    if (!filter.namePatterns.empty()) {
        bool const any = std::any_of(filter.namePatterns.begin(), filter.namePatterns.end(),
            [&](std::string const& p) { return globMatch(p, filename, filter.caseSensitive); });
        if (!any) return false;
    }
    if (std::any_of(filter.excludePatterns.begin(), filter.excludePatterns.end(),
            [&](std::string const& p) { return globMatch(p, filename, filter.caseSensitive); }))
        return false;

    // Metadata conditions come last: they cost a system call, the name tests above are free.
    if (filter.needsMetadata()) {
        FileStat const st = probeFile(path, filter.usesCreation());
        if (!st.ok) return false;
        bool const isFile = st.type == FileType::Regular;
        bool const isDir  = st.type == FileType::Directory;
        if (filter.kind == FolderFilter::Kind::Files && !isFile)       return false;
        if (filter.kind == FolderFilter::Kind::Directories && !isDir)  return false;
        if (filter.minSize || filter.maxSize) {
            if (!isFile) return false;
            if (filter.minSize && st.size < *filter.minSize) return false;
            if (filter.maxSize && st.size > *filter.maxSize) return false;
        }
        auto const inRange = [](std::int64_t v, std::optional<std::int64_t> const& lo, std::optional<std::int64_t> const& hi) {
            if (!lo && !hi) return true;
            if (v == kNoTimestamp) return false;
            return (!lo || v >= *lo) && (!hi || v <= *hi);
        };
        if (!inRange(st.modified, filter.modifiedAfter, filter.modifiedBefore)) return false;
        if (!inRange(st.created, filter.createdAfter, filter.createdBefore))    return false;
    }

    if (filter.predicate && !filter.predicate(path))
        return false;

    return true;
}

// ===========================================================================
// Creation / deletion
// ===========================================================================

/**
 * @brief Create a folder; see create() in the header.
 * @param path          Folder to create.
 * @param createParents Use create_directories() when true, create_directory() otherwise.
 * @return True on success or if the folder already exists.
 */
bool FolderHandler::create(fs::path const& path, bool createParents)
{
    std::error_code ec;
    FH_LOG(LogLevel::Debug, "create: {}", path.string());

    if (createParents)
        fs::create_directories(path, ec);
    else
        fs::create_directory(path, ec);

    return reportError(ec, "create(" + path.string() + ")");
}

/**
 * @brief Remove a folder; see remove() in the header.
 * @details A failed existence probe (the error code of fs::exists) is treated as "absent" and returns true.
 * @param path      Folder to remove.
 * @param recursive Use remove_all() when true, remove() otherwise.
 * @return True if the path no longer exists.
 */
bool FolderHandler::remove(fs::path const& path, bool recursive)
{
    std::error_code ec;
    FH_LOG(LogLevel::Debug, "remove: {}{}", path.string(), recursive ? " [recursive]" : "");

    if (!fs::exists(path, ec))
        return true;   // already absent: success

    if (!fs::is_directory(path, ec)) {
        ec = std::make_error_code(std::errc::not_a_directory);
        return reportError(ec, "remove(" + path.string() + ")");
    }

    if (recursive)
        fs::remove_all(path, ec);
    else
        fs::remove(path, ec);

    return reportError(ec, "remove(" + path.string() + ")");
}

/**
 * @brief Empty a folder; see clear() in the header.
 * @details Each direct entry is removed with remove_all(). The loop stops at the first failed entry. The
 *          range-for over directory_iterator means that an iteration error throws, while a construction error is
 *          reported after the loop through the error code.
 * @param path Folder to empty.
 * @return True if all direct entries were removed.
 */
bool FolderHandler::clear(fs::path const& path)
{
    std::error_code ec;
    FH_LOG(LogLevel::Debug, "clear: {}", path.string());

    if (!fs::is_directory(path, ec)) {
        ec = std::make_error_code(std::errc::not_a_directory);
        return reportError(ec, "clear(" + path.string() + ")");
    }

    for (auto const& entry : fs::directory_iterator(path, ec)) {
        fs::remove_all(entry.path(), ec);
        if (ec)
            return reportError(ec, "clear/remove_all(" + entry.path().string() + ")");
    }
    return reportError(ec, "clear/iterate(" + path.string() + ")");
}

/**
 * @brief Create the folder unless it already exists as a directory; see ensureExists() in the header.
 * @param path Folder that must exist afterwards.
 * @return True if the folder exists afterwards.
 */
bool FolderHandler::ensureExists(fs::path const& path)
{
    std::error_code ec;
    if (fs::exists(path, ec) && fs::is_directory(path, ec))
        return true;
    return create(path, /*createParents=*/true);
}

// ===========================================================================
// Copy / move
// ===========================================================================

/**
 * @brief Recursive copy used by copy(); see copyRecursive() in the header for the per-entry flow.
 * @details Uses an iterator with an error code, so the first failure is reported through reportError() and the
 *          loop stops. Timestamps are copied for files only, and only when preserveTimestamps is set.
 * @par Algorithm
 *      1. Open the source with recursive_directory_iterator(src, options) where options follow directory links only if
 *         followSymlinks is set.
 *      2. For each entry: compute rel and depth; skip hidden subtrees and filter-rejected entries.
 *      3. Symbolic link (not followed): create the parent and recreate the link.
 *      4. Directory: create the target directory.
 *      5. Other entries: create the parent and copy the file, then copy the timestamp when requested.
 *      6. Report the first error and return false, otherwise report any iteration error at the end.
 * @par Complexity
 *      O(N) entries, with one or two system calls for each.
 * @param src  Source folder.
 * @param dst  Destination folder.
 * @param opts Options.
 * @return True if every selected entry was copied.
 */
bool FolderHandler::copyRecursive(fs::path const& src,
                                  fs::path const& dst,
                                  CopyOptions const& opts) const
{
    std::error_code ec;

    auto const dirOpts = opts.followSymlinks ? fs::directory_options::follow_directory_symlink
                                             : fs::directory_options::none;
    fs::recursive_directory_iterator const end;

    for (fs::recursive_directory_iterator it(src, dirOpts, ec); !ec && it != end; it.increment(ec)) {
        auto const& entry = *it;

        // Depth 1 = direct children of src (same convention as walk())
        auto rel   = entry.path().lexically_relative(src);
        int  depth = static_cast<int>(std::distance(rel.begin(), rel.end()));

        if (opts.filter) {
            if (opts.filter->excludeHidden && hasHiddenComponent(rel)) continue;
            if (!matchFilter(entry.path(), *opts.filter, depth))       continue;
        }

        fs::path target     = dst / rel;
        bool     copiedFile = false;

        if (!opts.followSymlinks && entry.is_symlink(ec)) {
            fs::create_directories(target.parent_path(), ec);
            if (!ec) copyOne(entry, target, opts.overwrite, false, /*skipExisting=*/false, ec);
        } else if (entry.is_directory(ec)) {
            fs::create_directories(target, ec);
        } else {
            fs::create_directories(target.parent_path(), ec);
            if (!ec) copyOne(entry, target, opts.overwrite, true, /*skipExisting=*/false, ec);
            copiedFile = !ec;
        }

        if (ec) return reportError(ec, "copyRecursive/copy(" + target.string() + ")");

        if (opts.preserveTimestamps && copiedFile) {
            auto t = fs::last_write_time(entry.path(), ec);
            if (!ec) fs::last_write_time(target, t, ec);
        }
    }
    return reportError(ec, "copyRecursive/iterate(" + src.string() + ")");
}

/**
 * @brief Copy a folder tree or the direct children of a folder; see copy() in the header.
 * @details The source must exist. The destination is created first. Non-recursive copies use the iterator with
 *          the error code, but the iterator is used in a range-for, so a failure to open the source is not checked
 *          (see the warning in the header). The non-recursive path ignores preserveTimestamps.
 * @param src  Source path.
 * @param dst  Destination path.
 * @param opts Options.
 * @return True on success.
 */
bool FolderHandler::copy(fs::path const& src, fs::path const& dst, CopyOptions const& opts)
{
    std::error_code ec;
    FH_LOG(LogLevel::Debug, "copy: {} -> {}", src.string(), dst.string());

    if (!fs::exists(src, ec)) {
        ec = std::make_error_code(std::errc::no_such_file_or_directory);
        return reportError(ec, "copy: source not found");
    }

    fs::create_directories(dst, ec);
    if (ec) return reportError(ec, "copy: cannot create dst");

    if (!opts.recursive) {
        // Direct children only
        for (auto const& entry : fs::directory_iterator(src, ec)) {
            if (opts.filter && !matchFilter(entry.path(), *opts.filter, 1))
                continue;
            fs::copy_options fsCopyOpts = opts.overwrite
                ? fs::copy_options::overwrite_existing
                : fs::copy_options::none;
            if (!opts.followSymlinks)
                fsCopyOpts |= fs::copy_options::copy_symlinks;
            fs::copy(entry.path(), dst / entry.path().filename(), fsCopyOpts, ec);
            if (ec) return reportError(ec, "copy/file(" + entry.path().string() + ")");
        }
        return true;
    }

    return copyRecursive(src, dst, opts);
}

/**
 * @brief Move or rename a path; see move() in the header.
 * @details An existing destination is removed recursively when @p overwrite is set, before the rename. The rename
 *          is the only data-moving step, so there is no copy fallback.
 * @param src       Source path.
 * @param dst       Destination path.
 * @param overwrite Replace an existing destination.
 * @return True on success.
 */
bool FolderHandler::move(fs::path const& src, fs::path const& dst, bool overwrite)
{
    std::error_code ec;
    FH_LOG(LogLevel::Debug, "move: {} -> {}", src.string(), dst.string());

    if (fs::exists(dst, ec)) {
        if (!overwrite) {
            ec = std::make_error_code(std::errc::file_exists);
            return reportError(ec, "move: destination exists");
        }
        fs::remove_all(dst, ec);
        if (ec) return reportError(ec, "move: cannot remove dst");
    }

    fs::create_directories(dst.parent_path(), ec);
    fs::rename(src, dst, ec);
    return reportError(ec, "move(" + src.string() + " -> " + dst.string() + ")");
}

/**
 * @brief Merge a folder tree into another; see merge() in the header.
 * @details Always recursive. Existing destination directories are reused. Existing destination files are kept
 *          unless opts.overwrite is set (copyOne() with skipExisting). Timestamps are not preserved.
 * @param src  Source directory.
 * @param dst  Destination directory.
 * @param opts Options.
 * @return True if every selected entry is present afterwards.
 */
bool FolderHandler::merge(fs::path const& src, fs::path const& dst, CopyOptions const& opts)
{
    std::error_code ec;
    FH_LOG(LogLevel::Debug, "merge: {} -> {}", src.string(), dst.string());

    if (!fs::is_directory(src, ec)) {
        ec = std::make_error_code(std::errc::not_a_directory);
        return reportError(ec, "merge: src is not a directory");
    }

    fs::create_directories(dst, ec);
    if (ec) return reportError(ec, "merge: cannot create dst");

    auto const dirOpts = opts.followSymlinks ? fs::directory_options::follow_directory_symlink
                                             : fs::directory_options::none;
    fs::recursive_directory_iterator const end;

    for (fs::recursive_directory_iterator it(src, dirOpts, ec); !ec && it != end; it.increment(ec)) {
        auto const& entry = *it;

        auto     rel    = entry.path().lexically_relative(src);
        int      depth  = static_cast<int>(std::distance(rel.begin(), rel.end()));
        fs::path target = dst / rel;

        if (opts.filter) {
            if (opts.filter->excludeHidden && hasHiddenComponent(rel)) continue;
            if (!matchFilter(entry.path(), *opts.filter, depth))       continue;
        }

        if (!opts.followSymlinks && entry.is_symlink(ec)) {
            fs::create_directories(target.parent_path(), ec);
            if (!ec) copyOne(entry, target, opts.overwrite, false, /*skipExisting=*/true, ec);
        } else if (entry.is_directory(ec)) {
            fs::create_directories(target, ec);
        } else {
            fs::create_directories(target.parent_path(), ec);
            if (!ec) copyOne(entry, target, opts.overwrite, true, /*skipExisting=*/true, ec);
        }
        if (ec) return reportError(ec, "merge/copy(" + target.string() + ")");
    }
    return reportError(ec, "merge/iterate(" + src.string() + ")");
}

// ===========================================================================
// Analysis / query
// ===========================================================================

/**
 * @brief Existence test that follows links; see exists() in the header.
 * @param path Path to test.
 * @return True if the entry exists and no error occurred.
 */
bool FolderHandler::exists(fs::path const& path) const
{
    std::error_code ec;
    return fs::exists(path, ec) && !ec;
}

/**
 * @brief Emptiness test; see isEmpty() in the header.
 * @param path Path to test.
 * @return True only if the entry exists, is empty and no error occurred.
 */
bool FolderHandler::isEmpty(fs::path const& path) const
{
    std::error_code ec;
    return fs::is_empty(path, ec) && !ec;
}

/**
 * @brief List direct subfolder names; see listFolders() in the header.
 * @details Uses an iterator with an error code, so an iteration error is reported and the partial result is returned.
 *          A symbolic link to a folder is included, because directory_entry::is_directory() follows links.
 * @param path Folder to inspect.
 * @return File names of the subfolders.
 */
std::vector<fs::path> FolderHandler::listFolders(fs::path const& path) const
{
    FH_LOG(LogLevel::Debug, "listFolders: {}", path.string());

    std::vector<fs::path> result;
    std::error_code ec;

    if (!fs::is_directory(path, ec))
        return result;

    fs::directory_iterator const end;
    for (fs::directory_iterator it(path, ec); !ec && it != end; it.increment(ec)) {
        std::error_code entryEc;
        if (it->is_directory(entryEc))
            result.push_back(it->path().filename());
    }

    reportError(ec, "listFolders/iterate(" + path.string() + ")");
    return result;
}

/**
 * @brief Accumulate the counts of one folder into @p out; see stats() in the header.
 * @details Range-for over directory_iterator: an unopenable folder counts as empty, and iteration errors throw.
 *          Entries are classified with is_directory() and is_regular_file(), both of which follow links, and the
 *          recursion does not check for cycles.
 * @param path      Folder to scan.
 * @param out       Accumulator.
 * @param recursive Recurse into subfolders.
 * @param depth     Depth of the direct entries of @p path.
 */
void FolderHandler::collectStats(fs::path const& path, FolderStats& out,
                                 bool recursive, int depth) const
{
    std::error_code ec;
    bool hasChildren = false;

    for (auto const& entry : fs::directory_iterator(path, ec)) {
        if (ec) { reportError(ec, "stats/iterate"); break; }

        hasChildren = true;

        if (entry.is_directory(ec)) {
            ++out.folderCount;
            if (depth > out.maxDepth) out.maxDepth = depth;

            if (recursive)
                collectStats(entry.path(), out, recursive, depth + 1);
        } else if (entry.is_regular_file(ec)) {
            ++out.fileCount;
            auto sz = entry.file_size(ec);
            if (!ec) out.totalSize += sz;

            auto t = entry.last_write_time(ec);
            if (!ec && t > out.lastModified) out.lastModified = t;
        }
    }

    if (!hasChildren) ++out.emptyFolders;
}

/**
 * @brief Statistics of a folder; see stats() in the header.
 * @param path      Folder to inspect.
 * @param recursive Recurse into subfolders.
 * @return The statistics.
 */
FolderStats FolderHandler::stats(fs::path const& path, bool recursive) const
{
    FolderStats out;
    FH_LOG(LogLevel::Debug, "stats: {}", path.string());
    collectStats(path, out, recursive, 1);
    return out;
}

/**
 * @brief Build one tree node and its kept children; see tree() in the header.
 * @details Every child is built before the filter is applied, so the traversal cost does not depend on the filter.
 *          The node size is the file size for a regular file (following links), and the sum of the kept children for a
 *          directory.
 * @param path   Node path.
 * @param filter Criteria applied to the children.
 * @param depth  Depth of the node.
 * @return The node.
 */
FolderEntry FolderHandler::buildTree(fs::path const& path, FolderFilter const& filter,
                                     int depth) const
{
    FolderEntry node;
    node.path  = path;
    node.name  = path.filename().string();
    node.depth = depth;

    std::error_code ec;
    node.isSymlink    = fs::is_symlink(path, ec);
    node.lastModified = fs::last_write_time(path, ec);
    node.size         = fs::is_regular_file(path, ec) ? fs::file_size(path, ec) : 0;

    if (!fs::is_directory(path, ec) || node.isSymlink || !canDescend(filter, depth))
        return node;

    for (auto const& entry : fs::directory_iterator(path, ec)) {
        if (ec) { reportError(ec, "tree/iterate"); break; }

        if (filter.excludeHidden && isHidden(entry.path()))
            continue;

        auto child = buildTree(entry.path(), filter, depth + 1);

        // Keep an entry if it matches, or if it is a directory that contains matches
        if (!matchFilter(entry.path(), filter, depth + 1) && child.children.empty())
            continue;

        node.size += child.size;   // directories aggregate the size of their kept content
        node.children.push_back(std::move(child));
    }

    return node;
}

/**
 * @brief Build the filtered tree of a folder; see tree() in the header.
 * @param path   Root folder.
 * @param filter Criteria for the children.
 * @return The root node.
 */
FolderEntry FolderHandler::tree(fs::path const& path, FolderFilter const& filter) const
{
    FH_LOG(LogLevel::Debug, "tree: {}", path.string());
    return buildTree(path, filter, 0);
}

/**
 * @brief Recursive visitor walk; see walkImpl() in the header.
 * @details Range-for over directory_iterator: an unopenable folder yields no calls and no error. Hidden entries
 *          are pruned before any test. The filter is evaluated for each entry before the descent decision.
 * @param path      Folder to visit.
 * @param visitor   Callback.
 * @param recursive Descend into subfolders.
 * @param filter    Criteria.
 * @param depth     Depth of the direct entries of @p path.
 */
void FolderHandler::walkImpl(fs::path const& path, Visitor const& visitor, bool recursive,
                             FolderFilter const& filter, int depth) const
{
    std::error_code ec;

    for (auto const& entry : fs::directory_iterator(path, ec)) {
        if (ec) { reportError(ec, "walk/iterate"); break; }

        // Hidden entries (and their subtrees) are pruned entirely
        if (filter.excludeHidden && isHidden(entry.path()))
            continue;

        bool const isDir = entry.is_directory(ec) && !entry.is_symlink(ec);

        // The filter selects what is reported; it does not stop the descent
        if (matchFilter(entry.path(), filter, depth)) {
            FolderEntry fe;
            fe.path         = entry.path();
            fe.name         = entry.path().filename().string();
            fe.depth        = depth;
            fe.isSymlink    = entry.is_symlink(ec);
            fe.lastModified = entry.last_write_time(ec);
            fe.size         = entry.is_regular_file(ec) ? entry.file_size(ec) : 0;
            visitor(fe);
        }

        if (recursive && isDir && canDescend(filter, depth))
            walkImpl(entry.path(), visitor, recursive, filter, depth + 1);
    }
}

/**
 * @brief Visit a folder tree depth-first; see walk() in the header.
 * @param path      Folder to visit.
 * @param visitor   Callback.
 * @param recursive Descend into subfolders.
 * @param filter    Criteria.
 */
void FolderHandler::walk(fs::path const& path, Visitor visitor, bool recursive,
                         FolderFilter const& filter) const
{
    FH_LOG(LogLevel::Debug, "walk: {}", path.string());
    walkImpl(path, visitor, recursive, filter, 1);
}

/**
 * @brief Parallel visitor walk; see walkParallel() in the header for the contract.
 * @details The first level is visited on the calling thread. Each direct subfolder that is within the depth limit is
 *          walked by a std::async task (launch::async), and at most @p nThreads tasks are kept in flight. The
 *          futures are waited on but never get()-ed, so worker exceptions are discarded.
 * @par Algorithm
 *      1. Resolve nThreads (0 means hardware concurrency, at least 1).
 *      2. Iterate the first level: visit matches immediately, queue the real directories allowed by the depth limit.
 *      3. Wrap the visitor in a mutex-protected lambda (safeVisitor).
 *      4. For each queued folder, start a task running walkImpl() at depth 2; before starting one, wait for the oldest
 *         task if nThreads tasks are already in flight.
 *      5. Wait for all tasks.
 * @param path     Folder to visit.
 * @param visitor  Callback, serialised across workers.
 * @param nThreads Concurrency bound (0 = hardware concurrency).
 * @param filter   Criteria.
 */
void FolderHandler::walkParallel(fs::path const& path, Visitor visitor, unsigned int nThreads,
                                 FolderFilter const& filter) const
{
    if (nThreads == 0)
        nThreads = std::max(1u, std::thread::hardware_concurrency());

    FH_LOG(LogLevel::Debug, "walkParallel: {} nThreads={}", path.string(), nThreads);

    // Visit matching first-level entries immediately; collect directories to descend into
    std::vector<fs::path> roots;
    std::error_code ec;
    for (auto const& entry : fs::directory_iterator(path, ec)) {
        if (filter.excludeHidden && isHidden(entry.path()))
            continue;

        bool const isDir = entry.is_directory(ec) && !entry.is_symlink(ec);

        if (matchFilter(entry.path(), filter, 1)) {
            FolderEntry fe;
            fe.path         = entry.path();
            fe.name         = entry.path().filename().string();
            fe.depth        = 1;
            fe.isSymlink    = entry.is_symlink(ec);
            fe.lastModified = entry.last_write_time(ec);
            fe.size         = entry.is_regular_file(ec) ? entry.file_size(ec) : 0;
            visitor(fe);
        }

        if (isDir && canDescend(filter, 1))
            roots.push_back(entry.path());
    }

    // Serialise visitor calls across threads
    std::mutex visitorMtx;
    auto safeVisitor = [&](FolderEntry const& fe) {
        std::lock_guard<std::mutex> lk(visitorMtx);
        visitor(fe);
    };

    std::vector<std::future<void>> futures;
    futures.reserve(roots.size());

    for (auto const& r : roots) {
        futures.push_back(std::async(std::launch::async, [&, r]() {
            walkImpl(r, safeVisitor, /*recursive=*/true, filter, 2);
        }));

        // Bound the number of tasks in flight
        if (futures.size() >= nThreads) {
            futures.front().wait();
            futures.erase(futures.begin());
        }
    }

    for (auto& f : futures) f.wait();
}

/**
 * @brief Collect the paths selected by walk(); see list() in the header.
 * @param path      Folder to list.
 * @param recursive Include nested entries.
 * @param filter    Criteria.
 * @return The matching paths in walk order.
 */
std::vector<fs::path> FolderHandler::list(fs::path const& path, bool recursive,
                                          FolderFilter const& filter) const
{
    std::vector<fs::path> result;
    walk(path, [&](FolderEntry const& fe) { result.push_back(fe.path); }, recursive, filter);
    return result;
}

/**
 * @brief Recursive search without cancellation; see find() in the header.
 * @param path   Folder to search.
 * @param filter Criteria.
 * @return Matching paths.
 */
std::vector<fs::path> FolderHandler::find(fs::path const& path, FolderFilter const& filter) const
{
    FH_LOG(LogLevel::Debug, "find: {} pattern={}", path.string(), filter.namePattern);
    return list(path, /*recursive=*/true, filter);
}

/**
 * @brief Recursive search with cancellation and a result cap; see findImpl() in the header.
 * @details Uses the iterator with an error code, so each failure is reported through reportError() and the search of
 *          that folder returns. The increment uses the error code, so no exception is thrown from here unless
 *          reportError() throws.
 * @param path       Folder to search.
 * @param filter     Criteria.
 * @param depth      Depth of the entries in @p path.
 * @param stop       Cancellation token.
 * @param maxResults Cap (0 = none).
 * @param out        Matches are appended.
 */
void FolderHandler::findImpl(fs::path const& path, FolderFilter const& filter, int depth,
                             std::stop_token const& stop, std::size_t maxResults, std::vector<fs::path>& out) const
{
    std::error_code ec;
    fs::directory_iterator it(path, ec);
    if (ec) { reportError(ec, "find/iterate"); return; }

    for (fs::directory_iterator const end; it != end; ) {
        if (stop.stop_requested() || (maxResults != 0 && out.size() >= maxResults)) return;
        fs::directory_entry const& entry = *it;

        if (!(filter.excludeHidden && isHidden(entry.path()))) {
            // Symbolic links are never followed (an entry that is a link to a folder is not a folder here).
            bool const isDir = entry.is_directory(ec) && !entry.is_symlink(ec);
            if (matchFilter(entry.path(), filter, depth))
                out.push_back(entry.path());
            if (isDir && canDescend(filter, depth))
                findImpl(entry.path(), filter, depth + 1, stop, maxResults, out);
        }

        ec.clear();
        it.increment(ec);
        if (ec) { reportError(ec, "find/iterate"); return; }
    }
}

/**
 * @brief Cancellable search with a result cap; see the header for the contract.
 * @param path       Folder to search.
 * @param filter     Criteria.
 * @param stop       Cancellation token.
 * @param maxResults Cap (0 = none).
 * @return Matches found before the search ended.
 */
std::vector<fs::path> FolderHandler::find(fs::path const& path, FolderFilter const& filter,
                                          std::stop_token stop, std::size_t maxResults) const
{
    FH_LOG(LogLevel::Debug, "find: {} pattern={} maxResults={}", path.string(), filter.namePattern, maxResults);
    std::vector<fs::path> result;
    findImpl(path, filter, 1, stop, maxResults, result);
    return result;
}

std::map<std::string, std::vector<fs::path>>
/**
 * @brief Group regular files by "name:size"; see findDuplicates() in the header.
 * @details Uses range-for over recursive_directory_iterator: an unopenable root gives an empty map without an error,
 *          and iteration errors throw.
 * @param path Root folder.
 * @return The groups with at least two paths.
 */
FolderHandler::findDuplicates(fs::path const& path) const
{
    FH_LOG(LogLevel::Debug, "findDuplicates: {}", path.string());

    std::map<std::string, std::vector<fs::path>> index;
    std::error_code ec;

    for (auto const& entry : fs::recursive_directory_iterator(path, ec)) {
        if (!entry.is_regular_file(ec)) continue;

        auto sz  = entry.file_size(ec);
        auto key = entry.path().filename().string() + ":" + std::to_string(sz);
        index[key].push_back(entry.path());
    }

    // Drop unique entries (not duplicates)
    for (auto it = index.begin(); it != index.end(); ) {
        if (it->second.size() < 2)
            it = index.erase(it);
        else
            ++it;
    }

    return index;
}

/**
 * @brief Compare two folder trees by relative path and size; see diff() in the header.
 * @details Two maps are built from the regular files of each tree, then compared. A failing root contributes no entries
 *          and no error is reported.
 * @param pathA First folder.
 * @param pathB Second folder.
 * @return The three lists.
 */
FolderDiff FolderHandler::diff(fs::path const& pathA, fs::path const& pathB) const
{
    FH_LOG(LogLevel::Debug, "diff: {} vs {}", pathA.string(), pathB.string());

    FolderDiff result;
    std::error_code ec;

    std::map<fs::path, std::uintmax_t> setA, setB;

    for (auto const& e : fs::recursive_directory_iterator(pathA, ec))
        if (e.is_regular_file(ec))
            setA[e.path().lexically_relative(pathA)] = e.file_size(ec);

    for (auto const& e : fs::recursive_directory_iterator(pathB, ec))
        if (e.is_regular_file(ec))
            setB[e.path().lexically_relative(pathB)] = e.file_size(ec);

    for (auto const& [rel, szA] : setA) {
        auto it = setB.find(rel);
        if (it == setB.end())
            result.onlyInA.push_back(rel);
        else if (it->second != szA)
            result.modified.push_back(rel);
    }

    for (auto const& [rel, szB] : setB)
        if (setA.find(rel) == setA.end())
            result.onlyInB.push_back(rel);

    return result;
}

// ===========================================================================
// Contextual overloads (use m_root)
// Each function below calls requireRoot(), which throws std::logic_error when the root is empty, and then forwards
// to the path overload with m_root. Their contracts are those of the path overloads; see FolderHandler.hpp.
// ===========================================================================

bool FolderHandler::create      (bool createParents) { requireRoot(m_root); return create(m_root, createParents); }
bool FolderHandler::remove      (bool recursive)     { requireRoot(m_root); return remove(m_root, recursive); }
bool FolderHandler::clear       ()                   { requireRoot(m_root); return clear(m_root); }
bool FolderHandler::ensureExists()                   { requireRoot(m_root); return ensureExists(m_root); }

FolderStats FolderHandler::stats(bool recursive) const        { requireRoot(m_root); return stats(m_root, recursive); }
FolderEntry FolderHandler::tree (FolderFilter const& f) const { requireRoot(m_root); return tree(m_root, f); }

std::vector<fs::path> FolderHandler::list(bool recursive, FolderFilter const& f) const
{ requireRoot(m_root); return list(m_root, recursive, f); }

std::vector<fs::path> FolderHandler::find(FolderFilter const& f) const
{ requireRoot(m_root); return find(m_root, f); }

FolderDiff FolderHandler::diff(fs::path const& other) const
{ requireRoot(m_root); return diff(m_root, other); }

std::vector<fs::path> FolderHandler::listFolders() const
{ requireRoot(m_root); return listFolders(m_root); }

void FolderHandler::walk(Visitor v, bool recursive, FolderFilter const& f) const
{ requireRoot(m_root); walk(m_root, std::move(v), recursive, f); }

void FolderHandler::walkParallel(Visitor v, unsigned int n, FolderFilter const& f) const
{ requireRoot(m_root); walkParallel(m_root, std::move(v), n, f); }

// ===========================================================================
// Static utilities
// ===========================================================================

/**
 * @brief Directory test that follows links; see isFolder() in the header.
 * @param path Path to test.
 * @return True if the path is, or points to, a directory.
 */
bool FolderHandler::isFolder(fs::path const& path)
{
    std::error_code ec;
    return fs::is_directory(path, ec);
}

/**
 * @brief Canonicalise a path where possible; see normalize() in the header.
 * @details Tries weakly_canonical() and falls back to lexically_normal() on error.
 * @param path Path to normalise.
 * @return The normalised path.
 */
fs::path FolderHandler::normalize(fs::path const& path)
{
    std::error_code ec;
    auto canonical = fs::weakly_canonical(path, ec);
    return ec ? path.lexically_normal() : canonical;
}

/**
 * @brief Relative path from one path to another; see relative() in the header.
 * @param from Base path.
 * @param to   Target path.
 * @return The relative path, or an empty path on error.
 */
fs::path FolderHandler::relative(fs::path const& from, fs::path const& to)
{
    std::error_code ec;
    return fs::relative(to, from, ec);
}

/**
 * @brief Common ancestor of several paths; see commonAncestor() in the header.
 * @details Starts from the first normalised path and lifts it one component at a time until isSubPath() accepts every
 *          other path. If the lift reaches a root, the root is returned.
 * @par Complexity
 *      O(k * d) comparisons for k paths of depth d, plus the normalisation of each path.
 * @param paths Paths to compare.
 * @return The common ancestor, or an empty path for an empty list.
 */
fs::path FolderHandler::commonAncestor(std::vector<fs::path> const& paths)
{
    if (paths.empty()) return {};
    if (paths.size() == 1) return paths[0].parent_path();

    std::vector<fs::path> norm;
    norm.reserve(paths.size());
    for (auto const& p : paths)
        norm.push_back(normalize(p));

    // Start from the first path and erode until it is a prefix of all the others
    fs::path ancestor = norm[0].has_parent_path() ? norm[0] : norm[0].parent_path();

    for (std::size_t i = 1; i < norm.size(); ++i) {
        while (!isSubPath(ancestor, norm[i])) {
            if (!ancestor.has_parent_path() || ancestor == ancestor.parent_path())
                return ancestor.root_path();
            ancestor = ancestor.parent_path();
        }
    }
    return ancestor;
}

/**
 * @brief Component-wise prefix test on normalised paths; see isSubPath() in the header.
 * @details std::mismatch() walks both component sequences. The result is true when the parent sequence is exhausted
 *          without a mismatch.
 * @param parent Candidate ancestor.
 * @param child  Candidate descendant.
 * @return True if @p parent is a component prefix of @p child.
 */
bool FolderHandler::isSubPath(fs::path const& parent, fs::path const& child)
{
    auto normParent = normalize(parent);
    auto normChild  = normalize(child);

    auto [it, end] = std::mismatch(normParent.begin(), normParent.end(),
                                   normChild.begin(),  normChild.end());
    return it == normParent.end();
}

/**
 * @brief Binary-unit byte count with two decimals; see formatSize() in the header.
 * @param bytes Byte count.
 * @return The formatted text.
 */
std::string FolderHandler::formatSize(std::uintmax_t bytes)
{
    return TK4CPP::Utility::formatSize(bytes, SizeUnits::Binary);
}

} // namespace TK4CPP::Utility

#undef FH_LOG
