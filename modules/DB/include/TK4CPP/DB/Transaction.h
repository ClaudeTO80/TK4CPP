/**
 * @file Transaction.h
 * @brief RAII guard for a database transaction, and a helper that runs a unit of work inside one.
 */
#pragma once

#include "TK4CPP/DB/Connection.h"
#include "TK4CPP/DB/Error.h"
#include "TK4CPP/DB/Export.h"

namespace TK4CPP::DB {

/**
 * @class Transaction
 * @brief Owns an open transaction on a connection: it is rolled back on destruction unless committed.
 * @details Obtain one with begin(). Commit explicitly with commit(); if the guard is destroyed while
 *          still active (early return, error path, or exception), the transaction is rolled back, and
 *          errors from that rollback are ignored. A failed commit leaves the transaction active, so the
 *          guard still rolls it back when destroyed.
 *
 *          The guard is move-only and refers to the connection it was started on: the connection must
 *          outlive it. Transactions do not nest: begin() fails while another transaction is active on
 *          the same connection.
 *
 * @par Example
 * @code
 * auto tx = TK4CPP::DB::Transaction::begin(**conn);   // Result<Transaction>
 * if (!tx) { return; }
 * for (const auto& row : rows) {
 *     if (auto r = TK4CPP::DB::execute(**conn, ins.set("v", row)); !r) { return; } // tx rolls back here
 * }
 * (void)tx->commit();
 * @endcode
 */
class TK4CPP_DB_EXPORT Transaction {
public:
    /**
     * @brief Starts a transaction on a connection.
     * @param conn The open connection; it must outlive the returned guard.
     * @return The active guard, or an Error: NotConnected (closed connection) or TransactionFailed
     *         (a transaction is already active on the connection).
     */
    [[nodiscard]] static Result<Transaction> begin(IConnection& conn);

    /** @brief Moves the ownership of the transaction; the moved-from guard becomes inactive. */
    Transaction(Transaction&& other) noexcept;

    /**
     * @brief Rolls back the transaction this guard currently owns (if any), then takes over @p other.
     * @param other The guard to take over; it becomes inactive.
     * @return This guard.
     */
    Transaction& operator=(Transaction&& other) noexcept;

    /** @brief Copying is not allowed: a transaction has exactly one owner. */
    Transaction(const Transaction&) = delete;

    /** @brief Copying is not allowed: a transaction has exactly one owner. */
    Transaction& operator=(const Transaction&) = delete;

    /** @brief Rolls the transaction back if it is still active. Never throws. */
    ~Transaction();

    /**
     * @brief Commits the transaction. On success the guard becomes inactive.
     * @return Success, or an Error: TransactionFailed (no active transaction, or the commit failed).
     *         After a failed commit the guard stays active and destroying it rolls back.
     */
    [[nodiscard]] Result<void> commit();

    /**
     * @brief Rolls the transaction back explicitly. On success the guard becomes inactive.
     * @return Success, or an Error: TransactionFailed (no active transaction, or the rollback failed).
     */
    [[nodiscard]] Result<void> rollback();

    /**
     * @brief Tells whether the guard still owns an open transaction.
     * @return `true` after begin() and before a successful commit() or rollback().
     */
    [[nodiscard]] bool active() const noexcept { return conn_ != nullptr; }

private:
    /** @brief Wraps a transaction that the connection has just started. */
    explicit Transaction(IConnection& conn) noexcept;

    /** @brief Rolls back if active, ignoring any error. */
    void rollbackIfActive() noexcept;

    /** @brief The connection the transaction runs on; null when the guard is inactive. */
    IConnection* conn_ = nullptr;
};

/**
 * @brief Runs a unit of work inside a transaction: commits when it succeeds, rolls back when it fails.
 * @details If @p work returns an error, the transaction is rolled back and that error is returned. If
 *          @p work throws, the transaction is rolled back and the exception propagates.
 * @tparam F A callable taking no arguments and returning Result<void>.
 * @param conn The open connection.
 * @param work The work to run inside the transaction.
 * @return Success when the work succeeded and the commit succeeded; otherwise the first Error.
 */
template <class F>
Result<void> transaction(IConnection& conn, F&& work) {
    auto tx = Transaction::begin(conn);
    if (!tx) {
        return std::unexpected(tx.error());
    }
    if (auto done = work(); !done) {
        return std::unexpected(done.error());  // tx is rolled back when it goes out of scope
    }
    return tx->commit();
}

} // namespace TK4CPP::DB
