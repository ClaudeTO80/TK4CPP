/**
 * @file Connection.h
 * @brief Abstract database connection, the interface every backend implements.
 */
#pragma once

#include <cstdint>
#include <string_view>

#include "TK4CPP/DB/Error.h"
#include "TK4CPP/DB/Export.h"
#include "TK4CPP/DB/Value.h"

namespace TK4CPP::DB {

/**
 * @class IConnection
 * @brief An open (or closable) connection to one database.
 * @details A connection is not thread-safe: use one connection per thread, or serialise access
 *          yourself. Obtain instances with TK4CPP::DB::connect(). Destroying an open connection
 *          closes it.
 *
 * @par Example
 * @code
 * auto conn = TK4CPP::DB::connect({"sqlite3", "db=app.db"});
 * if (!conn) { return; }
 * (*conn)->execute("CREATE TABLE IF NOT EXISTS t (id INTEGER, name TEXT)");
 * (*conn)->execute("INSERT INTO t VALUES (:id, :name)",
 *                  {{"id", std::int64_t{1}}, {"name", std::string{"alpha"}}});
 * auto rs = (*conn)->query("SELECT * FROM t WHERE id = :id", {{"id", std::int64_t{1}}});
 * @endcode
 */
class TK4CPP_DB_EXPORT IConnection {
public:
    /** @brief Virtual destructor; closes the connection. */
    virtual ~IConnection() = default;

    /**
     * @brief Tells whether the connection is open.
     * @return `true` between a successful connect() and close().
     */
    [[nodiscard]] virtual bool isOpen() const noexcept = 0;

    /**
     * @brief Closes the connection. Any open transaction is rolled back. Calling it twice is harmless.
     */
    virtual void close() noexcept = 0;

    /**
     * @brief Executes a statement that does not return rows (DDL, INSERT, UPDATE, DELETE, ...).
     * @param sql The SQL text; parameters are written as `:name`.
     * @param params Values for the named parameters; empty when the statement has none.
     * @return The number of rows affected, or an Error (NotConnected, QueryFailed).
     */
    [[nodiscard]] virtual Result<std::int64_t> execute(std::string_view sql, const Params& params = {}) = 0;

    /**
     * @brief Runs a query and materialises all of its rows.
     * @param sql The SELECT statement; parameters are written as `:name`.
     * @param params Values for the named parameters; empty when the statement has none.
     * @return The ResultSet, or an Error (NotConnected, QueryFailed).
     */
    [[nodiscard]] virtual Result<ResultSet> query(std::string_view sql, const Params& params = {}) = 0;

    /**
     * @brief Starts a transaction. Transactions do not nest.
     * @details Prefer the Transaction guard, which rolls back automatically when it goes out of scope.
     * @return Success, or an Error (NotConnected, TransactionFailed).
     */
    [[nodiscard]] virtual Result<void> beginTransaction() = 0;

    /**
     * @brief Commits the current transaction.
     * @return Success, or an Error (NotConnected, TransactionFailed).
     */
    [[nodiscard]] virtual Result<void> commit() = 0;

    /**
     * @brief Rolls back the current transaction.
     * @return Success, or an Error (NotConnected, TransactionFailed).
     */
    [[nodiscard]] virtual Result<void> rollback() = 0;
};

} // namespace TK4CPP::DB
