/**
 * @file DynLib.h
 * @brief Loading of shared libraries at run time: open, look up symbols, unload.
 *
 * @details
 * A Library owns one loaded module. It is move-only: the handle is released exactly once, when the
 * last owner is destroyed or when the object is reset by move assignment. The symbol lookup returns
 * a `void*`; `symbolAs<Fn>()` casts it to a function pointer type for the caller.
 *
 * @par Platform notes
 *  - POSIX: `dlopen` / `dlsym` / `dlclose`. The Binding argument selects `RTLD_NOW` or `RTLD_LAZY`;
 *    the library is always opened with `RTLD_LOCAL`, so its symbols do not leak into other modules.
 *  - Windows: `LoadLibraryW` / `GetProcAddress` / `FreeLibrary`. The Binding argument has no effect,
 *    because Windows always resolves the imports when the module is loaded.
 *  - Unloading is done by the destructor. Code that still runs from the library, or pointers obtained
 *    from it, become invalid once the Library is destroyed.
 *  - Errors from `dlerror()` are not thread-safe on every POSIX system: call `open()` from one thread
 *    at a time when the library is also used concurrently elsewhere.
 *
 * @par References
 *  - [dlopen(3)](https://man7.org/linux/man-pages/man3/dlopen.3.html)
 *  - [LoadLibraryW](https://learn.microsoft.com/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibraryw)
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <string_view>
#include <type_traits>

#include "TK4CPP/DynLib/Error.h"
#include "TK4CPP/DynLib/Export.h"

namespace TK4CPP::DynLib {

namespace detail {
struct LibraryAccess; ///< Internal: the only type allowed to build a Library from a platform handle.
} // namespace detail

/**
 * @brief How the POSIX loader resolves the library's undefined symbols.
 * @details Ignored on Windows.
 */
enum class Binding {
    Now,  ///< Resolve every symbol when the library is opened (`RTLD_NOW`). Missing symbols fail the open.
    Lazy  ///< Resolve each function on its first call (`RTLD_LAZY`). Missing symbols fail later, at call time.
};

/**
 * @brief Returns the file suffix of a shared library on this platform.
 * @return `".so"` on Linux and other POSIX systems, `".dylib"` on macOS, `".dll"` on Windows.
 */
[[nodiscard]] TK4CPP_DYNLIB_EXPORT std::string_view suffix() noexcept;

/**
 * @brief A shared library loaded into the process. Unloaded by the destructor.
 *
 * @note A default-constructed or moved-from Library is not open; its lookups return
 *       `ErrorCode::LoadFailed` (see isOpen()).
 */
class TK4CPP_DYNLIB_EXPORT Library {
public:
    /**
     * @brief Creates a Library that is not open.
     */
    Library() noexcept = default;

    /**
     * @brief Takes ownership of the handle of @p other, which becomes not open.
     * @param other The library to move from.
     */
    Library(Library&& other) noexcept;

    /**
     * @brief Unloads the current library, if any, and takes ownership of the handle of @p other.
     * @param other The library to move from.
     * @return `*this`.
     */
    Library& operator=(Library&& other) noexcept;

    Library(const Library&) = delete;            ///< A library handle cannot be copied.
    Library& operator=(const Library&) = delete; ///< A library handle cannot be copied.

    /**
     * @brief Unloads the library, if it is open.
     */
    ~Library();

    /**
     * @brief Tells whether the object owns a loaded library.
     * @return True when a library is loaded.
     */
    [[nodiscard]] bool isOpen() const noexcept;

    /**
     * @brief Returns the path the library was opened from.
     * @return The path as given to open(); empty when the object is not open.
     */
    [[nodiscard]] const std::filesystem::path& path() const noexcept;

    /**
     * @brief Tells whether the library exports a symbol with the given name.
     * @param name Symbol name, without decoration.
     * @return True when the symbol can be found. False when the name is empty or the object is not open.
     */
    [[nodiscard]] bool hasSymbol(std::string_view name) const;

    /**
     * @brief Looks up a symbol.
     * @param name Symbol name, without decoration.
     * @return The address of the symbol, or:
     *         - `ErrorCode::InvalidArgument` when @p name is empty;
     *         - `ErrorCode::LoadFailed` when the object is not open;
     *         - `ErrorCode::SymbolNotFound` when the library does not export the name.
     */
    [[nodiscard]] Result<void*> symbol(std::string_view name) const;

    /**
     * @brief Looks up a symbol and casts it to the function pointer type @p Fn.
     * @tparam Fn Function type, for example `int(int)`. The caller guarantees that the signature matches.
     * @param name Symbol name, without decoration.
     * @return A pointer to the function, or the same errors as symbol().
     * @note A static check rejects types that are not functions.
     */
    template <class Fn>
        requires std::is_function_v<Fn>
    [[nodiscard]] Result<Fn*> symbolAs(std::string_view name) const {
        auto address = symbol(name);
        if (!address)
            return std::unexpected(address.error());
        return reinterpret_cast<Fn*>(*address);
    }

private:
    friend struct detail::LibraryAccess;

    Library(void* handle, std::filesystem::path path) noexcept;
    void reset() noexcept;

    void* m_handle = nullptr;       ///< Platform handle; null when not open.
    std::filesystem::path m_path;   ///< Path the library was opened from.
};

/**
 * @brief Loads a shared library.
 * @param path Path of the library file. A relative path is searched as the platform loader does.
 * @param binding How undefined symbols are resolved on POSIX systems; ignored on Windows.
 * @return The loaded Library, or:
 *         - `ErrorCode::InvalidArgument` when @p path is empty;
 *         - `ErrorCode::LoadFailed` when the loader rejects the file, with the system message in Error::message.
 */
[[nodiscard]] TK4CPP_DYNLIB_EXPORT Result<Library> open(const std::filesystem::path& path,
                                                        Binding binding = Binding::Now);

} // namespace TK4CPP::DynLib
