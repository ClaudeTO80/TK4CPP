// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Claudio

/**
 * @file HighLevel.cpp
 * @brief Implementation of the high-level layer declared in HighLevel.h.
 * @details
 * Most functions here compose the core classes: a walk produces items, the items
 * are written with one Archive, and reads go through Entry and File. The notes
 * below name the steps so that the documented behaviour can be traced here.
 */

#include <ZipWrapper/HighLevel.h>

#include "HighLevelDetail.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <set>

namespace Zip {

/// @brief Implementation of PathFilter::excludes(): any exclude pattern, via
/// detail::matchesTree().
bool PathFilter::excludes(std::string_view relPath) const {
    return std::ranges::any_of(exclude, [&](const std::string& p) {
        return detail::matchesTree(p, relPath);
    });
}

/// @brief Implementation of PathFilter::includes(): an empty list accepts all;
/// a directory is rejected by a non-empty list; otherwise detail::matchesName().
bool PathFilter::includes(std::string_view relPath, bool isDirectory) const {
    if (include.empty()) return true;
    if (isDirectory) return false;
    return std::ranges::any_of(include, [&](const std::string& p) {
        return detail::matchesName(p, relPath);
    });
}

/// @brief Implementation of PathFilter::accepts(): `!excludes() && includes()`.
bool PathFilter::accepts(std::string_view relPath, bool isDirectory) const {
    return !excludes(relPath) && includes(relPath, isDirectory);
}

/// @brief Implementation of listEntries(archive): one stat() per entry, copied into an EntryInfo.
std::vector<EntryInfo> listEntries(Archive& archive, const ListOptions& options) {
    std::vector<EntryInfo> out;
    for (const auto& entry : archive) {
        const Stat st = entry.stat();
        if (options.filesOnly && st.directory) continue;
        if (!options.filter.accepts(st.name, st.directory)) continue;
        out.push_back(EntryInfo{
            st.name, st.size, st.compressedSize, st.modificationTime, st.crc,
            st.compressionMethod, st.encryptionMethod, st.directory,
            st.encryptionMethod != ZIP_EM_NONE});
    }
    return out;
}

/// @brief Implementation of listEntries(path): opens the archive read-only, then lists it.
std::vector<EntryInfo> listEntries(const std::filesystem::path& path, const ListOptions& options) {
    auto archive = Archive::open(path, OpenFlag::ReadOnly);
    return listEntries(archive, options);
}

/// @brief Implementation of listFiles(): sets filesOnly and, if given, one include pattern.
std::vector<EntryInfo> listFiles(const std::filesystem::path& path, std::string_view includePattern) {
    ListOptions o;
    o.filesOnly = true;
    if (!includePattern.empty()) o.filter.include.emplace_back(includePattern);
    return listEntries(path, o);
}

/// @brief Implementation of summarize(span): one pass that accumulates the counts and sums.
ArchiveSummary summarize(std::span<const EntryInfo> entries) {
    ArchiveSummary s;
    for (const auto& e : entries) {
        ++s.entries;
        (e.directory ? s.directories : s.files) += 1;
        if (e.encrypted) ++s.encryptedEntries;
        s.totalSize += e.size;
        s.packedSize += e.packedSize;
    }
    return s;
}

/// @brief Implementation of summarize(path): listEntries() then summarize(span).
ArchiveSummary summarize(const std::filesystem::path& path) {
    const auto entries = listEntries(path);
    return summarize(entries);
}

/// @brief Implementation of formatListing(), using std::format.
/// @details The modification time is a `sys_seconds` value, so `%H:%M` prints UTC.
/// The header row and each entry use the same column widths. The saved percentage
/// is computed as described in formatListing() in HighLevel.h.
std::string formatListing(std::span<const EntryInfo> entries) {
    const auto method = [](std::uint16_t m) -> std::string_view {
        switch (m) {
            case ZIP_CM_STORE:   return "store";
            case ZIP_CM_DEFLATE: return "deflate";
            case ZIP_CM_BZIP2:   return "bzip2";
            case ZIP_CM_LZMA:    return "lzma";
            case ZIP_CM_ZSTD:    return "zstd";
            default:             return "other";
        }
    };
    std::string out = std::format("{:>10} {:>10} {:>6} {:<8} {:<16} {}\n",
                                  "size", "packed", "saved", "method",
                                  "modified", "name");
    for (const auto& e : entries) {
        const double saved =
            e.size ? 100.0 * (1.0 - static_cast<double>(e.packedSize) /
                                        static_cast<double>(e.size))
                   : 0.0;
        const std::chrono::sys_seconds mtime{std::chrono::seconds{e.modified}};
        out += std::format("{:>10} {:>10} {:>5.0f}% {:<8} {:%Y-%m-%d %H:%M} {}{}\n",
                           e.size, e.packedSize, saved, method(e.method), mtime,
                           e.name, e.encrypted ? " *" : "");
    }
    const auto sum = summarize(entries);
    out += std::format("{:>10} {:>10}  {} entries", sum.totalSize, sum.packedSize,
                       sum.entries);
    if (sum.encryptedEntries)
        out += std::format(", {} encrypted (*)", sum.encryptedEntries);
    out += '\n';
    return out;
}

/// @brief Implementation of readBytes(archive, ...): openTransparent(), readAll(), close().
/// @details close() is called explicitly so that CRC and authentication errors
/// are raised here rather than being lost in the destructor.
std::vector<std::byte> readBytes(Archive& archive, std::string_view name, const std::optional<std::string>& password) {
    File file = detail::openTransparent(archive.entry(name), password);
    auto data = file.readAll();
    file.close();  // reports CRC / authentication failures
    return data;
}

/// @brief Implementation of readBytes(path, ...): opens the archive read-only, then readBytes().
std::vector<std::byte> readBytes(const std::filesystem::path& path, std::string_view name, const std::optional<std::string>& password) {
    auto archive = Archive::open(path, OpenFlag::ReadOnly);
    return readBytes(archive, name, password);
}

/// @brief Implementation of readText(): readBytes() copied byte for byte into a std::string.
std::string readText(const std::filesystem::path& path, std::string_view name, const std::optional<std::string>& password) {
    const auto bytes = readBytes(path, name, password);
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

/// @brief Implementation of verifyArchive(archive), as described in HighLevel.h.
/// @details Only the stat() call of an entry is outside the per-entry try block,
/// so only metadata errors propagate; every read, decryption or CRC error is
/// caught and turned into a problem string.
VerifyReport verifyArchive(Archive& archive, const std::optional<std::string>& password) {
    VerifyReport report;
    for (const auto& entry : archive) {
        const Stat st = entry.stat();
        if (st.directory) continue;
        const bool encrypted = st.encryptionMethod != ZIP_EM_NONE;
        if (encrypted && !password) {
            ++report.skipped;
            continue;
        }
        try {
            File file = encrypted ? entry.openEncrypted(*password) : entry.open();
            detail::Crc32 crc;
            std::uint64_t total = 0;
            std::vector<std::byte> buffer(64 * 1024);
            for (;;) {
                const auto n = file.read(buffer);
                if (!n) break;
                crc.update(std::span<const std::byte>(buffer).first(n));
                total += n;
            }
            file.close();
            if (total != st.size)
                report.problems.push_back(st.name + ": size mismatch");
            else if (!detail::isAes(st.encryptionMethod) && crc.value() != st.crc)
                report.problems.push_back(st.name + ": CRC mismatch");
            else
                ++report.checked;
        } catch (const Exception& e) {
            report.problems.push_back(st.name + ": " + e.what());
        }
    }
    return report;
}

/// @brief Implementation of verifyArchive(path): opens the archive read-only, then verifies it.
VerifyReport verifyArchive(const std::filesystem::path& path, const std::optional<std::string>& password) {
    auto archive = Archive::open(path, OpenFlag::ReadOnly);
    return verifyArchive(archive, password);
}

/// @brief Implementation of archiveDirectory().
/// @details The existence and directory checks run before the protection checks,
/// and both run before the tree is walked. The walk fills the items; the writer
/// does everything after that.
ArchiveReport archiveDirectory(const std::filesystem::path& directory, const std::filesystem::path& output, const ArchiveOptions& options) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(directory, ec))
        throw Exception(ZIP_ER_NOENT, 0, "directory not found: " + directory.string());
    if (!fs::is_directory(directory, ec))
        throw Exception(ZIP_ER_INVAL, 0, "not a directory: " + directory.string());
    detail::validateProtection(options.password, options.encryption);

    ArchiveReport report;
    std::vector<detail::Item> items;
    std::set<std::string> seen;
    detail::collectTree(directory, directory, options, fs::weakly_canonical(output),
                        output.filename(), items, seen, report);
    return detail::writeArchive(items, output, options, std::move(report));
}

/// @brief Implementation of archiveFiles().
/// @details Each path is checked with `symlink_status()` (so a final symbolic link
/// counts as existing), then walked with the same collector used for directories.
/// The output's canonical path is computed once and shared by all walks.
ArchiveReport archiveFiles(std::span<const std::filesystem::path> paths, const std::filesystem::path& base, const std::filesystem::path& output, const ArchiveOptions& options) {
    namespace fs = std::filesystem;
    detail::validateProtection(options.password, options.encryption);

    ArchiveReport report;
    std::vector<detail::Item> items;
    std::set<std::string> seen;
    const fs::path outputResolved = fs::weakly_canonical(output);
    for (const auto& p : paths) {
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(p, ec)))
            throw Exception(ZIP_ER_NOENT, 0, "path not found: " + p.string());
        detail::collectTree(p, base, options, outputResolved, output.filename(),
                            items, seen, report);
    }
    return detail::writeArchive(items, output, options, std::move(report));
}

/// @brief Implementation of extractArchive(): selection pass, then extraction pass.
/// @details The two passes exist so that the progress callback knows the total.
/// Progress is called before each entry. Exceptions from the progress callback are
/// not caught by the extraction catch blocks and propagate unchanged.
UnpackReport extractArchive(const std::filesystem::path& archivePath, const std::filesystem::path& destination, const UnpackOptions& options) {
    auto archive = Archive::open(archivePath, OpenFlag::ReadOnly);

    ExtractOptions extract;
    extract.overwrite = options.overwrite;
    extract.password = options.password;

    // Decide first, so progress can report a meaningful total.
    struct Selected { std::size_t index; std::string name; };
    std::vector<Selected> selected;
    UnpackReport report;
    for (std::size_t i = 0; i < archive.size(); ++i) {
        const Stat st = archive.entry(i).stat();
        if (options.filter.accepts(st.name, st.directory))
            selected.push_back({i, st.name});
        else
            ++report.filtered;
    }

    std::size_t done = 0;
    for (const auto& s : selected) {
        if (options.progress && !options.progress(done, selected.size(), s.name))
            throw Exception(ZIP_ER_CANCELLED, 0, "extraction cancelled");
        try {
            archive.entry(s.index).extract(destination, extract);
            ++report.extracted;
        } catch (const Exception& e) {
            if (!options.continueOnError) throw;
            report.failures.push_back({s.name, e.zipCode(), e.what()});
        } catch (const std::filesystem::filesystem_error& e) {
            if (!options.continueOnError) throw;
            report.failures.push_back({s.name, -1, e.what()});
        }
        ++done;
    }
    if (options.progress) options.progress(done, selected.size(), {});
    return report;
}

/// @brief Implementation of changeProtection(input, output, options).
/// @details The output archive is closed last, after every copyFrom() call, because
/// copyFrom() reads the data lazily at close. The source archive therefore stays open
/// until then.
void changeProtection(const std::filesystem::path& input, const std::filesystem::path& output, const ProtectOptions& options) {
    namespace fs = std::filesystem;
    detail::validateProtection(options.newPassword, options.encryption);

    std::error_code ec;
    if (fs::exists(output, ec) && fs::equivalent(input, output, ec))
        throw Exception(ZIP_ER_INVAL, 0,
                        "output must differ from input (use the in-place overload)");
    if (!options.overwriteOutput && fs::exists(fs::symlink_status(output)))
        throw Exception(ZIP_ER_EXISTS, 0, "output already exists: " + output.string());

    auto src = Archive::open(input, OpenFlag::ReadOnly);
    if (options.oldPassword) src.setDefaultPassword(*options.oldPassword);

    auto dst = Archive::create(output);
    const PathFilter encryptFilter{options.encryptOnly, {}};

    for (const auto& entry : src) {
        const Stat st = entry.stat();
        if (st.directory) {
            dst.mkdir(st.name);
            continue;
        }
        if (st.encryptionMethod != ZIP_EM_NONE && !options.oldPassword)
            throw Exception(ZIP_ER_NOPASSWD, 0,
                            "entry is encrypted and no old password was given: " + st.name);

        const auto index = dst.copyFrom(src, entry.index(), st.name);
        dst.setCompression(index, static_cast<Compression>(st.compressionMethod));
        if (options.newPassword && encryptFilter.includes(st.name, false))
            dst.setEncryption(index, options.encryption, *options.newPassword);
    }
    dst.close();  // reads from src, which is still open here
}

/// @brief Implementation of the in-place changeProtection(): a temporary file next to
/// the archive, renamed over it on success.
/// @details fs::remove() on the temporary runs first and ignores errors. The rename
/// replaces the original, which is atomic on POSIX systems and may not be on other
/// platforms. The catch block removes the temporary and rethrows.
void changeProtection(const std::filesystem::path& archivePath, const ProtectOptions& options) {
    namespace fs = std::filesystem;
    const fs::path temp = archivePath.parent_path() /
                          (archivePath.filename().string() + ".protect-tmp");
    std::error_code ec;
    fs::remove(temp, ec);

    ProtectOptions o = options;
    o.overwriteOutput = true;
    try {
        changeProtection(archivePath, temp, o);
        fs::rename(temp, archivePath);
    } catch (...) {
        fs::remove(temp, ec);
        throw;
    }
}

} // namespace Zip
