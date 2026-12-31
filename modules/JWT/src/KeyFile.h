/**
 * @file KeyFile.h
 * @brief Internal loader for JWT signing key files (not part of the public API).
 * @details Declares readKeyFile(), the one function that reads key material from disk. The POSIX and the
 *          Windows implementations live in KeyFile.cpp and apply the same rules: a regular file, no symbolic
 *          link or reparse point, owned by the current user, and no access granted to anyone else.
 */
#pragma once

#include <expected>
#include <filesystem>
#include <vector>

#include "TK4CPP/JWT/JWTHandler.h"

namespace TK4CPP::JWT {

/**
 * @brief Reads a key file into a new buffer after checking its owner, type, size and access rules.
 * @details The caller owns the returned buffer and must wipe it with `TK4CPP::Crypto::secureWipe()`.
 * @param path The key file.
 * @return The file bytes, or a `KeyError`:
 *         - `FileError` when the file cannot be opened or read, is not a regular file, or is a link;
 *         - `InsecureFile` when the owner or the access rules are not satisfied;
 *         - `InvalidLength` when the file is larger than 4096 bytes.
 * @note On a read failure the partial buffer is wiped before the error is returned.
 */
std::expected<std::vector<unsigned char>, KeyError> readKeyFile(const std::filesystem::path& path);

} // namespace TK4CPP::JWT
