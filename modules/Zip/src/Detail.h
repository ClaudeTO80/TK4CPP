// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Claudio

/**
 * @file Detail.h
 * @brief Private helpers shared by the core layer's translation units.
 * @details
 * This header is **not installed**: it is an implementation detail and may
 * change without notice. It holds the error translation, the UTF-8 path
 * conversions, the containment test used by path sanitisation, and the state
 * and trampolines that connect libzip's progress and cancel callbacks to C++
 * exceptions.
 */

#pragma once

#include <ZipWrapper/Zip.h>

#include <exception>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

/// @brief Private helpers of the core layer. Not part of the public API.
namespace Zip::detail {


/// @brief Throw an Exception from a zip_error_t and release it.
/// @param[in,out] ze        libzip error record; it is finalised (`zip_error_fini()`)
/// before the throw, so it must not be used afterwards.
/// @param[in]     operation Name of the failed libzip call, prefixed to the message.
/// @throws Exception Always, with the libzip code and system error from @p ze.
[[noreturn]] inline void throwZipError(zip_error_t& ze,
                                       std::string_view operation) {
    const int z = zip_error_code_zip(&ze);
    const int sy = zip_error_code_system(&ze);
    std::string msg(operation);
    msg += ": ";
    const char* s = zip_error_strerror(&ze);
    msg += s ? s : "unknown error";
    zip_error_fini(&ze);
    throw Exception(z, sy, std::move(msg));
}

/// @brief Convert a path to a UTF-8 std::string.
/// @param[in] p The path; its native encoding is converted by `u8string()`.
/// @return The UTF-8 bytes.
[[nodiscard]] inline std::string toUtf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

/// @brief Convert a UTF-8 archive name to a path.
/// @param[in] s UTF-8 bytes, usually an entry name.
/// @return A path holding the same characters, without any separator translation.
/// @note Replaces the C++20 `std::filesystem::u8path()`, which is deprecated in C++23.
[[nodiscard]] inline std::filesystem::path fromUtf8(std::string_view s) {
    return std::filesystem::path(std::u8string(
        reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

/// @brief True if @p candidate equals @p root or lies below it (lexically).
/// @param[in] root      The directory the path must stay inside.
/// @param[in] candidate The path to test.
/// @return `true` when `candidate.lexically_relative(root)` is non-empty and its
///         first component is not "..".
/// @pre Both paths should already be canonical (see weakly_canonical()); the test
///      itself does not resolve symbolic links.
/// @note Returns `false` when the paths have different roots or differ in being
///       absolute, because `lexically_relative()` then yields an empty path.
[[nodiscard]] inline bool isInside(const std::filesystem::path& root,
                                   const std::filesystem::path& candidate) {
    const auto rel = candidate.lexically_relative(root);
    if (rel.empty()) return false;
    return *rel.begin() != "..";
}

/// @brief State shared with libzip's progress and cancel callbacks.
///
/// libzip is a C library: an exception must never unwind through its stack
/// frames. The trampolines below catch everything, remember the exception and
/// ask libzip to cancel; Archive::close() rethrows it afterwards.
struct CallbackState {
    /// User callback: receives the completed fraction and returns false to cancel.
    std::function<bool(double)> progress;
    /// First exception thrown by the user callback, rethrown by Archive::close().
    std::exception_ptr error;
    /// Set once cancellation was requested; later progress calls are ignored.
    bool cancel = false;
};

/// @brief C-compatible progress callback that forwards to CallbackState::progress.
/// @param[in] fraction Completed fraction in [0, 1], from libzip.
/// @param[in] userData Pointer to the CallbackState; must not be null.
/// @details Never throws. An exception from the user callback is stored in
/// CallbackState::error and cancellation is requested through
/// CallbackState::cancel.
inline void progressTrampoline(zip_t*, double fraction, void* userData) noexcept {
    auto* state = static_cast<CallbackState*>(userData);
    if (state->cancel) return;
    try {
        if (!state->progress(fraction)) state->cancel = true;
    } catch (...) {
        state->error = std::current_exception();
        state->cancel = true;
    }
}

/// @brief C-compatible cancel callback: returns 1 once cancellation was requested.
/// @param[in] userData Pointer to the CallbackState; must not be null.
/// @return 1 to ask libzip to cancel, 0 to continue.
inline int cancelTrampoline(zip_t*, void* userData) noexcept {
    return static_cast<CallbackState*>(userData)->cancel ? 1 : 0;
}

} // namespace Zip::detail
