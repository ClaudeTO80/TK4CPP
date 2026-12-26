/**
 * @file TempDirectory.hpp
 * @brief RAII owner of a uniquely named temporary directory.
 * @details TempDirectory creates a new, empty directory under std::filesystem::temp_directory_path() when it is
 *          constructed, and removes it, with everything below it, when it is destroyed. Creation is atomic
 *          (create_directory fails when the name exists), so concurrent owners never share a folder.
 *          Removal never follows symbolic links: a link inside the folder is removed, its target is kept.
 *          keep() disables removal, for instance to preserve the folder of a failed run.
 *          Errors during removal are ignored, because a destructor cannot report them.
 * @since Unreleased (after 1.7.0)
 */

#pragma once

#include <filesystem>
#include <random>
#include <string>
#include <system_error>

#include "TK4CPP/Utility/Export.h"

namespace TK4CPP::Utility {

namespace fs = std::filesystem;

/**
 * @brief Move-only owner of a temporary directory that is removed on destruction unless kept.
 */
class TempDirectory
{
public:
    /**
     * @brief Creates a new empty directory named @p prefix followed by a random suffix.
     * @param prefix Leading part of the directory name. Must not contain path separators.
     * @throws fs::filesystem_error if no unique directory can be created after many attempts.
     */
    explicit TempDirectory(const std::string& prefix = "tk4cpp-");

    /// Removes the directory with its contents, unless keep() was called or the object was moved from.
    ~TempDirectory();

    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    /// Transfers ownership; the moved-from object owns nothing.
    TempDirectory(TempDirectory&& other) noexcept;

    /// Transfers ownership. The directory currently owned by this object is removed first.
    TempDirectory& operator=(TempDirectory&& other) noexcept;

    /// Path of the owned directory; empty after move-from.
    const fs::path& path() const noexcept { return path_; }

    /// Stops the removal on destruction, so the directory and its contents remain on disk.
    void keep() noexcept { keep_ = true; }

    /// True when the directory is removed on destruction (not kept, and still owned).
    bool removesOnDestroy() const noexcept { return !path_.empty() && !keep_; }

private:
    void removeNow() noexcept;

    fs::path path_;
    bool keep_ = false;
};

inline TempDirectory::TempDirectory(const std::string& prefix)
{
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    std::error_code ec;
    const fs::path base = fs::temp_directory_path(ec);
    if (ec) throw fs::filesystem_error("temp_directory_path", ec);
    for (int attempt = 0; attempt < 100; ++attempt) {
        fs::path candidate = base / (prefix + std::to_string(rng()));
        if (fs::create_directory(candidate, ec)) {
            path_ = std::move(candidate);
            return;
        }
        if (ec && ec != std::errc::file_exists) throw fs::filesystem_error("create_directory", candidate, ec);
    }
    throw fs::filesystem_error("create_directory: no unique name found", base,
                               std::make_error_code(std::errc::file_exists));
}

inline TempDirectory::~TempDirectory() { removeNow(); }

inline TempDirectory::TempDirectory(TempDirectory&& other) noexcept
    : path_(std::move(other.path_)), keep_(other.keep_)
{
    other.path_.clear();
    other.keep_ = false;
}

inline TempDirectory& TempDirectory::operator=(TempDirectory&& other) noexcept
{
    if (this != &other) {
        removeNow();
        path_ = std::move(other.path_);
        keep_ = other.keep_;
        other.path_.clear();
        other.keep_ = false;
    }
    return *this;
}

inline void TempDirectory::removeNow() noexcept
{
    if (removesOnDestroy()) {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    path_.clear();
    keep_ = false;
}

} // namespace TK4CPP::Utility
