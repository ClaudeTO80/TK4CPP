/**
 * @file Backend.h
 * @brief Private interface between TK4CPP::DB and the backend chosen at build time.
 * @details Exactly one implementation of `backendConnect()` and `backendName()` is compiled into the
 *          module (`backend/SociBackend.cpp` for `TK4CPP_DB_BACKEND=SOCI`). This header is not installed.
 */
#pragma once

#include <memory>
#include <string_view>

#include "TK4CPP/DB/Connection.h"
#include "TK4CPP/DB/DB.h"
#include "TK4CPP/DB/Error.h"

namespace TK4CPP::DB::detail {

/**
 * @brief Opens a connection with the backend's database library.
 * @param settings Driver name and connection string, already checked to be non-empty.
 * @return The open connection, or an Error (ConnectionFailed).
 */
Result<std::unique_ptr<IConnection>> backendConnect(const ConnectionSettings& settings);

/**
 * @brief Name of the backend.
 * @return `"soci"`; a static string.
 */
std::string_view backendName() noexcept;

} // namespace TK4CPP::DB::detail
