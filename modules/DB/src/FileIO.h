/**
 * @file FileIO.h
 * @brief Internal file helpers shared by the record documents and RecordIO. Not installed.
 */
#pragma once

#include <filesystem>
#include <string>

#include "TK4CPP/DB/Error.h"

namespace TK4CPP::DB::detail {

/**
 * @brief Reads a whole regular file as bytes.
 * @param path The file to read.
 * @return The contents, or IoError if the path is not a regular file or cannot be opened.
 */
[[nodiscard]] Result<std::string> readWholeFile(const std::filesystem::path& path);

/**
 * @brief Writes text to `<path>.tmp` and renames it over `path`, so a failure keeps the previous file.
 * @param path The destination file.
 * @param text The bytes to write.
 * @return Success, or IoError if the temporary file cannot be written or the rename fails; the
 *         temporary file is removed in both cases.
 */
[[nodiscard]] Result<void> writeFileAtomic(const std::filesystem::path& path, const std::string& text);

} // namespace TK4CPP::DB::detail
