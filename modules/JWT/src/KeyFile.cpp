/**
 * @file KeyFile.cpp
 * @brief Platform implementation of readKeyFile() for JWT signing keys.
 * @details
 * POSIX: the file is opened with `O_NOFOLLOW` and all checks are made on the open descriptor, so it cannot be
 * swapped between the check and the read. The owner must be the effective user and no permission bit may be
 * set for the group or for others.
 *
 * Windows: the file is opened with `FILE_FLAG_OPEN_REPARSE_POINT`, so a link is seen as a link and rejected.
 * The owner must be the user of the current process. The discretionary access list must not contain an allow
 * entry for any SID other than the owner, LocalSystem or the Administrators group. A NULL DACL (which grants
 * everyone access) is rejected. Allow entries that are not a plain access-allowed entry are rejected too, since
 * their SID cannot be read without parsing the object-specific layout.
 */
#include "KeyFile.h"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "TK4CPP/Crypto/Secure.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <optional>
#elif defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace TK4CPP::JWT {

namespace {

/// Largest key file accepted by the loader, in bytes.
constexpr std::uintmax_t kMaxKeyFileBytes = 4096;

/**
 * @brief Wipes a byte buffer with `TK4CPP::Crypto::secureWipe()`.
 * @param bytes The buffer to wipe.
 */
void wipe(std::vector<unsigned char>& bytes) noexcept {
    TK4CPP::Crypto::secureWipe(std::span<std::byte>(reinterpret_cast<std::byte*>(bytes.data()), bytes.size()));
}

#if defined(__unix__) || defined(__APPLE__)

/// Closes a file descriptor when it goes out of scope.
class FdCloser final {
public:
    explicit FdCloser(int fd) noexcept : m_fd(fd) {}
    FdCloser(const FdCloser&) = delete;
    FdCloser& operator=(const FdCloser&) = delete;
    ~FdCloser() { ::close(m_fd); }
private:
    int m_fd;
};

#elif defined(_WIN32)

/// Closes a handle when it goes out of scope.
class HandleCloser final {
public:
    explicit HandleCloser(HANDLE h) noexcept : m_handle(h) {}
    HandleCloser(const HandleCloser&) = delete;
    HandleCloser& operator=(const HandleCloser&) = delete;
    ~HandleCloser() { CloseHandle(m_handle); }
private:
    HANDLE m_handle;
};

/// Frees a LocalAlloc'd block (a security descriptor) when it goes out of scope.
class LocalFreeGuard final {
public:
    explicit LocalFreeGuard(void* p) noexcept : m_p(p) {}
    LocalFreeGuard(const LocalFreeGuard&) = delete;
    LocalFreeGuard& operator=(const LocalFreeGuard&) = delete;
    ~LocalFreeGuard() { LocalFree(m_p); }
private:
    void* m_p;
};

/**
 * @brief Returns the token user of the current process.
 * @return The TOKEN_USER structure in an aligned buffer, or nothing when the token cannot be read.
 * @details The SID lives inside the returned buffer, so the buffer must outlive every use of the SID.
 */
std::optional<std::vector<std::uintptr_t>> currentTokenUser() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return std::nullopt;
    HandleCloser closer(token);

    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    if (needed == 0)
        return std::nullopt;

    const std::size_t words = (needed + sizeof(std::uintptr_t) - 1) / sizeof(std::uintptr_t);
    std::vector<std::uintptr_t> buffer(words);
    if (!GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed))
        return std::nullopt;
    return buffer;
}

/**
 * @brief Tells whether an access-allowed ACE may name @p sid without making the file insecure.
 * @param sid The SID of the entry.
 * @param owner The SID of the file owner.
 * @return True for the owner, LocalSystem and the Administrators group.
 */
bool isTrustedAllowSid(PSID sid, PSID owner) {
    return EqualSid(sid, owner) != FALSE ||
           IsWellKnownSid(sid, WinLocalSystemSid) != FALSE ||
           IsWellKnownSid(sid, WinBuiltinAdministratorsSid) != FALSE;
}

/**
 * @brief Tells whether an ACE type grants access (allow types, including the object and callback variants).
 * @param type The ACE type from ACE_HEADER::AceType.
 * @return True when the entry is an allow entry of any layout.
 */
bool isAllowAceType(BYTE type) {
    return type == ACCESS_ALLOWED_ACE_TYPE ||
           type == ACCESS_ALLOWED_OBJECT_ACE_TYPE ||
           type == ACCESS_ALLOWED_CALLBACK_ACE_TYPE ||
           type == ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE;
}

#endif

} // namespace

#if defined(__unix__) || defined(__APPLE__)

std::expected<std::vector<unsigned char>, KeyError> readKeyFile(const std::filesystem::path& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return std::unexpected(KeyError::FileError);
    FdCloser closer(fd);

    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
        return std::unexpected(KeyError::FileError);
    if (st.st_uid != ::geteuid() || (st.st_mode & (S_IRWXG | S_IRWXO)) != 0)
        return std::unexpected(KeyError::InsecureFile);
    if (st.st_size < 0 || static_cast<std::uintmax_t>(st.st_size) > kMaxKeyFileBytes)
        return std::unexpected(KeyError::InvalidLength);

    std::vector<unsigned char> bytes(static_cast<std::size_t>(st.st_size));
    std::size_t done = 0;
    while (done < bytes.size()) {
        const ssize_t n = ::read(fd, bytes.data() + done, bytes.size() - done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            wipe(bytes);
            return std::unexpected(KeyError::FileError);
        }
        done += static_cast<std::size_t>(n);
    }
    return bytes;
}

#elif defined(_WIN32)

std::expected<std::vector<unsigned char>, KeyError> readKeyFile(const std::filesystem::path& path) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return std::unexpected(KeyError::FileError);
    HandleCloser closer(handle);

    if (GetFileType(handle) != FILE_TYPE_DISK)
        return std::unexpected(KeyError::FileError);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info))
        return std::unexpected(KeyError::FileError);
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0)
        return std::unexpected(KeyError::FileError);

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle, &size) || size.QuadPart < 0)
        return std::unexpected(KeyError::FileError);
    if (static_cast<std::uintmax_t>(size.QuadPart) > kMaxKeyFileBytes)
        return std::unexpected(KeyError::InvalidLength);

    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD status = GetSecurityInfo(handle, SE_FILE_OBJECT,
                                         OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                         &owner, nullptr, &dacl, nullptr, &descriptor);
    LocalFreeGuard descriptorGuard(descriptor);
    if (status != ERROR_SUCCESS || owner == nullptr)
        return std::unexpected(KeyError::FileError);

    const auto tokenUser = currentTokenUser();
    if (!tokenUser)
        return std::unexpected(KeyError::FileError);
    const PSID self = reinterpret_cast<const TOKEN_USER*>(tokenUser->data())->User.Sid;
    if (EqualSid(owner, self) == FALSE)
        return std::unexpected(KeyError::InsecureFile);

    if (dacl == nullptr)  // a NULL DACL grants every principal full access
        return std::unexpected(KeyError::InsecureFile);

    ACL_SIZE_INFORMATION aclInfo{};
    if (!GetAclInformation(dacl, &aclInfo, sizeof(aclInfo), AclSizeInformation))
        return std::unexpected(KeyError::FileError);
    for (DWORD i = 0; i < aclInfo.AceCount; ++i) {
        LPVOID ace = nullptr;
        if (!GetAce(dacl, i, &ace))
            return std::unexpected(KeyError::FileError);
        const auto* header = static_cast<const ACE_HEADER*>(ace);
        if (!isAllowAceType(header->AceType))
            continue;  // deny and audit entries do not grant access
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE)
            return std::unexpected(KeyError::InsecureFile);  // object and callback layouts are not parsed
        const auto* allow = static_cast<const ACCESS_ALLOWED_ACE*>(ace);
        if (!isTrustedAllowSid(reinterpret_cast<PSID>(const_cast<DWORD*>(&allow->SidStart)), owner))
            return std::unexpected(KeyError::InsecureFile);
    }

    std::vector<unsigned char> bytes(static_cast<std::size_t>(size.QuadPart));
    std::size_t done = 0;
    while (done < bytes.size()) {
        DWORD got = 0;
        const DWORD want = static_cast<DWORD>(bytes.size() - done);
        if (!ReadFile(handle, bytes.data() + done, want, &got, nullptr) || got == 0) {
            wipe(bytes);
            return std::unexpected(KeyError::FileError);
        }
        done += got;
    }
    return bytes;
}

#else

std::expected<std::vector<unsigned char>, KeyError> readKeyFile(const std::filesystem::path&) {
    return std::unexpected(KeyError::Unsupported);
}

#endif

} // namespace TK4CPP::JWT
