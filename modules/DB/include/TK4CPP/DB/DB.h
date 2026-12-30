/**
 * @file DB.h
 * @brief Entry point of TK4CPP::DB: connection settings and the connect() factory.
 *
 * The backend is chosen at build time with `TK4CPP_DB_BACKEND` (currently only `SOCI`). Application
 * code depends only on the interfaces declared here; no backend header is part of the public API.
 */
#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "TK4CPP/DB/Connection.h"
#include "TK4CPP/DB/Error.h"
#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/Expr.h"
#include "TK4CPP/DB/Query.h"
#include "TK4CPP/DB/Record.h"
#include "TK4CPP/DB/Transaction.h"
#include "TK4CPP/DB/Value.h"

namespace TK4CPP::DB {

/**
 * @brief Describes which database to open.
 * @details `driver` names the database engine (for the SOCI backend: `"sqlite3"`, or `"postgresql"` when the
 *          PostgreSQL driver is built, see TK4CPP_DB_POSTGRESQL), and `parameters` is the engine-specific
 *          connection string (for SQLite3: `"db=<file>"`, or `"db=:memory:"`; for PostgreSQL: `"host=... dbname=..."`).
 */
struct TK4CPP_DB_EXPORT ConnectionSettings {
    std::string driver;     ///< Engine name, for example `"sqlite3"` or `"postgresql"`.
    std::string parameters; ///< Engine-specific connection string.
};

/**
 * @brief Opens a connection with the compiled backend.
 * @param settings The driver and connection string to use.
 * @return The open connection, or an Error: InvalidArgument (empty driver), or ConnectionFailed
 *         (unknown driver or the database could not be opened).
 */
TK4CPP_DB_EXPORT Result<std::unique_ptr<IConnection>> connect(const ConnectionSettings& settings);

/**
 * @brief Name of the backend this build uses.
 * @return `"soci"`; a static string, never empty.
 */
TK4CPP_DB_EXPORT std::string_view backend() noexcept;

} // namespace TK4CPP::DB
