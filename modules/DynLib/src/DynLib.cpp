/**
 * @file DynLib.cpp
 * @brief Platform implementation of TK4CPP::DynLib (dlopen family on POSIX, LoadLibraryW on Windows).
 */
#include "TK4CPP/DynLib/DynLib.h"

#include <string>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace TK4CPP::DynLib {

namespace detail {

/**
 * @brief Internal factory that gives open() access to the private Library constructor.
 */
struct LibraryAccess {
    /**
     * @brief Wraps an open platform handle in a Library.
     * @param handle A handle returned by the platform loader; the Library takes ownership.
     * @param path The path the handle was opened from.
     * @return The owning Library.
     */
    static Library make(void* handle, std::filesystem::path path) noexcept {
        return Library(handle, std::move(path));
    }
};

} // namespace detail

namespace {

/**
 * @brief Returns the last error reported by the platform loader, as text.
 * @param fallback Text used when the loader reports nothing.
 * @return The message, never empty.
 */
std::string lastLoaderError(const char* fallback) {
#if defined(_WIN32)
    const DWORD code = GetLastError();
    if (code == 0)
        return fallback;
    return std::system_category().message(static_cast<int>(code));
#else
    const char* message = dlerror();
    return message ? std::string(message) : std::string(fallback);
#endif
}

} // namespace

std::string_view toString(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::InvalidArgument: return "invalid argument";
        case ErrorCode::LoadFailed:      return "load failed";
        case ErrorCode::SymbolNotFound:  return "symbol not found";
    }
    return "unknown error";
}

std::string_view suffix() noexcept {
#if defined(_WIN32)
    return ".dll";
#elif defined(__APPLE__)
    return ".dylib";
#else
    return ".so";
#endif
}

Library::Library(void* handle, std::filesystem::path path) noexcept
    : m_handle(handle), m_path(std::move(path)) {}

Library::Library(Library&& other) noexcept
    : m_handle(std::exchange(other.m_handle, nullptr)), m_path(std::exchange(other.m_path, {})) {}

Library& Library::operator=(Library&& other) noexcept {
    if (this != &other) {
        reset();
        m_handle = std::exchange(other.m_handle, nullptr);
        m_path = std::exchange(other.m_path, {});
    }
    return *this;
}

Library::~Library() {
    reset();
}

void Library::reset() noexcept {
    if (!m_handle)
        return;
#if defined(_WIN32)
    FreeLibrary(static_cast<HMODULE>(m_handle));
#else
    dlclose(m_handle);
#endif
    m_handle = nullptr;
    m_path.clear();
}

bool Library::isOpen() const noexcept {
    return m_handle != nullptr;
}

const std::filesystem::path& Library::path() const noexcept {
    return m_path;
}

bool Library::hasSymbol(std::string_view name) const {
    return symbol(name).has_value();
}

Result<void*> Library::symbol(std::string_view name) const {
    if (name.empty())
        return std::unexpected(Error{ErrorCode::InvalidArgument, "symbol name is empty"});
    if (!m_handle)
        return std::unexpected(Error{ErrorCode::LoadFailed, "library is not open"});

    const std::string nameText(name);
#if defined(_WIN32)
    SetLastError(0);
    FARPROC found = GetProcAddress(static_cast<HMODULE>(m_handle), nameText.c_str());
    void* address = reinterpret_cast<void*>(found);
#else
    dlerror();  // clear a stale error before the lookup
    void* address = dlsym(m_handle, nameText.c_str());
#endif
    if (!address) {
        return std::unexpected(Error{ErrorCode::SymbolNotFound,
                                     "symbol " + nameText + " not found in " + m_path.string() + ": " +
                                         lastLoaderError("no such symbol")});
    }
    return address;
}

Result<Library> open(const std::filesystem::path& path, Binding binding) {
    if (path.empty())
        return std::unexpected(Error{ErrorCode::InvalidArgument, "library path is empty"});

#if defined(_WIN32)
    (void)binding;  // Windows resolves the imports when the module is loaded.
    SetLastError(0);
    HMODULE handle = LoadLibraryW(path.c_str());
    if (!handle) {
        return std::unexpected(Error{ErrorCode::LoadFailed,
                                     "cannot load " + path.string() + ": " + lastLoaderError("unknown error")});
    }
    return detail::LibraryAccess::make(static_cast<void*>(handle), path);
#else
    const int mode = (binding == Binding::Now ? RTLD_NOW : RTLD_LAZY) | RTLD_LOCAL;
    dlerror();  // clear a stale error before the load
    void* handle = dlopen(path.c_str(), mode);
    if (!handle) {
        return std::unexpected(Error{ErrorCode::LoadFailed,
                                     "cannot load " + path.string() + ": " + lastLoaderError("unknown error")});
    }
    return detail::LibraryAccess::make(handle, path);
#endif
}

} // namespace TK4CPP::DynLib
