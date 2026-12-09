/**
 * @file FileIO.cpp
 * @brief Implementation of the internal file helpers in FileIO.h.
 */
#include "FileIO.h"

#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace TK4CPP::DB::detail {

Result<std::string> readWholeFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return std::unexpected(Error{ErrorCode::IoError, "not a readable file: " + path.string()});
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::unexpected(Error{ErrorCode::IoError, "cannot open " + path.string()});
    }
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

Result<void> writeFileAtomic(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::path temp = path;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return std::unexpected(Error{ErrorCode::IoError, "cannot open " + temp.string()});
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            std::error_code ignored;
            std::filesystem::remove(temp, ignored);
            return std::unexpected(Error{ErrorCode::IoError, "cannot write " + temp.string()});
        }
    }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::error_code ignored;
        std::filesystem::remove(temp, ignored);
        return std::unexpected(Error{ErrorCode::IoError, "cannot replace " + path.string() + ": " + ec.message()});
    }
    return {};
}

} // namespace TK4CPP::DB::detail
